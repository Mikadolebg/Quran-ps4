#include "player.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ambience.h"
#include "clock.h"
#include "output.h"
#include "source.h"
#include "trace.h"

#define QUEUE_LEN 16
/* "Previous" restarts the current track once it has played this long. */
#define RESTART_ON_PREVIOUS_MS 3000
/* Tracks in a row that cannot be played before the player stops: a queue
   whose mirrors are all down is not run through at a track per wait. */
#define MAX_UNPLAYABLE 3
/* Stack of the audio thread. */
#define AUDIO_STACK (256 * 1024)
/* The scrub sound against the recitation at the same volume
   (daemon/ambience.c gives it a third of a recitation's loudness). */
#define SCRUB_LEVEL 0.6f
/* After a held jump, the recitation fades in over this many frames. */
#define FADE_IN_FRAMES (OUTPUT_RATE / 5)

struct request
{
    uint32_t command;
    int32_t arg;
};

struct player
{
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    player_notify_fn notify;
    void* ctx;
    struct player_tracks tracks;

    /* Written under lock. The audio thread writes st and set, except volume
       and repeat, which player_request() sets directly; the audio thread
       may read its own fields without the lock. */
    struct request queue[QUEUE_LEN];
    unsigned q_head;
    unsigned q_count;
    int quit;
    struct player_settings set;
    struct qr_status st;

    /* Audio thread only. */
    struct source src;
    int track_open;  /* tracks.open() was called and close() not yet */
    struct output* out;
    float* grains;   /* two grains used in turn (see output_write) */
    int grain_idx;
    int64_t base_ms;         /* position of the first frame queued */
    uint64_t frames_played;  /* output frames queued since base_ms */
    int64_t notified_second; /* last whole second announced */
    int unplayable;          /* tracks in a row that gave none */
    int resync;              /* a read gave up for a command: read again from the position */
    int bus_playing;         /* the port was told the player plays */
    int track_played;        /* the track open started playing: its place is noted (tracks.left_at) */
    int scrubbing;           /* a jump is held: the scrub sound plays and the track is not read */
    long long scrub_until;   /* when the held jump counts as let go (clock_now_ms) */
    struct ambience amb;
    uint32_t fade_in;        /* frames of the recitation still fading in */
};

static void lock(struct player* p)
{
    pthread_mutex_lock(&p->lock);
}

static void unlock(struct player* p)
{
    pthread_mutex_unlock(&p->lock);
}

static void notify(struct player* p)
{
    if(p->notify)
        p->notify(p->ctx);
}

static int commands_waiting(struct player* p)
{
    lock(p);
    int n = (int)p->q_count;
    unlock(p);
    return n;
}

static void set_error(struct player* p, uint32_t site, int32_t code)
{
    lock(p);
    p->st.error_site = site;
    p->st.error = code;
    unlock(p);
    trace("player: error site=%u code=0x%x", site, (unsigned)code);
}

static void set_state(struct player* p, uint32_t state)
{
    lock(p);
    p->st.state = state;
    unlock(p);
}

static void output_drop(struct player* p)
{
    if(!p->out)
        return;
    output_close(p->out);
    p->out = NULL;
}

static int ensure_output(struct player* p)
{
    if(p->out)
        return 0;
    int rc = output_open(&p->out);
    if(rc < 0)
    {
        set_error(p, QR_ERR_AUDIO_OUT, rc);
        return rc;
    }
    trace("player: port open");
    output_trace_state(p->out);
    return 0;
}

static void set_position(struct player* p, int64_t ms)
{
    p->base_ms = ms;
    p->frames_played = 0;
    p->notified_second = ms / 1000;
    lock(p);
    p->st.position_ms = ms;
    unlock(p);
}

/* The place of the track open, for it to start there next time. */
static void note_place(struct player* p, int urgent)
{
    if(!p->track_played || !p->tracks.left_at)
        return;
    p->tracks.left_at(p->tracks.ctx, p->st.position_ms, (int64_t)p->src.info.duration_ms, urgent);
}

static void close_track(struct player* p)
{
    note_place(p, 1);
    p->track_played = 0;
    p->scrubbing = 0;
    p->fade_in = 0;
    source_close(&p->src);
    if(p->track_open)
        p->tracks.close(p->tracks.ctx);
    p->track_open = 0;
}

/* Closes everything and reports the stop. The queue's index stays, for a
   play to start again from it. */
static void stop(struct player* p)
{
    close_track(p);
    output_drop(p);
    lock(p);
    p->st.state = QR_STATE_STOPPED;
    p->st.position_ms = 0;
    unlock(p);
}

/* Lets the grains already queued play out before the port closes, at the
   natural end of the playback (a stop asked for cuts at once). */
static void drain(struct player* p)
{
    if(!p->out)
        return;
    for(int i = 0; i < 2; i++)
    {
        float* grain = p->grains + (size_t)2 * OUTPUT_GRAIN * p->grain_idx;
        memset(grain, 0, sizeof(float) * 2 * OUTPUT_GRAIN);
        p->grain_idx ^= 1;
        if(output_write(p->out, grain) != 0)
            return;
    }
}

/* Opens track i of the queue and starts playing it from start_ms. The
   port, if open, stays open: one track follows the other without a gap.
   0, or -1 with the player stopped and the error in its status. */
static int start_track(struct player* p, int i, int64_t start_ms)
{
    close_track(p);
    lock(p);
    p->st.queue_index = i;
    p->st.duration_ms = 0;
    p->st.position_ms = 0;
    p->st.sample_rate = p->st.bitrate_kbps = p->st.channels = 0;
    p->st.error = 0;
    p->st.error_site = QR_ERR_NONE;
    /* Its title shows at once, and that it opens: a stream takes a few
       seconds, and a press meanwhile must not read as one on the track
       before (seen on the console: "pause" landed on the new surah). */
    p->st.state = QR_STATE_OPENING;
    unlock(p);
    notify(p);
    int fd;
    uint32_t site = QR_ERR_OPEN;
    if(p->tracks.open(p->tracks.ctx, i, &fd, &site) != 0)
    {
        set_error(p, site, 0);
        stop(p);
        return -1;
    }
    p->track_open = 1;
    /* Where it was left, when it starts again there. */
    lock(p);
    int resume = p->set.resume != 0;
    unlock(p);
    if(start_ms == 0 && resume && p->tracks.resume_at)
        start_ms = p->tracks.resume_at(p->tracks.ctx);
    struct source* s = &p->src;
    if(source_open(s, fd, start_ms) != 0)
    {
        /* A read that gave up for a command is no error: the command
           decides what plays. One that waited in vain is the network's. */
        if(s->error_site != QR_ERR_READ)
            set_error(p, s->error_site, s->error);
        else if(!commands_waiting(p))
            set_error(p, QR_ERR_NETWORK, EIO);
        stop(p);
        return -1;
    }
    /* Where the reader is, not where it was asked to be. */
    start_ms = (int64_t)s->reader->start_ms;
    int64_t dur = (int64_t)s->info.duration_ms;
    lock(p);
    p->st.duration_ms = dur;
    p->st.sample_rate = s->info.sample_rate;
    p->st.bitrate_kbps = s->info.bitrate_kbps;
    p->st.channels = s->info.channels;
    unlock(p);
    set_position(p, start_ms);
    if(ensure_output(p) != 0)
    {
        stop(p);
        return -1;
    }
    set_state(p, QR_STATE_PLAYING);
    p->track_played = 1;
    trace("player: track %d from %lld ms (%u Hz, %u kbit/s, %lld ms)", i, (long long)start_ms, s->info.sample_rate,
          s->info.bitrate_kbps, (long long)dur);
    return 0;
}

static void seek_track(struct player* p, int64_t ms)
{
    p->scrubbing = 0;
    source_seek(&p->src, ms);
    set_position(p, (int64_t)p->src.reader->start_ms);
}

/* A jump of a held key: the place moves, the scrub sound plays, and the
   track is read again from the place only once the key is let go, so
   that no piece of the recitation is heard cut up, and a stream is not
   fetched at every place passed. */
static void scrub(struct player* p, int32_t by)
{
    int64_t dur = (int64_t)p->src.info.duration_ms;
    int64_t to = p->st.position_ms + by;
    if(to < 0)
        to = 0;
    if(dur > 0 && to > dur)
        to = dur;
    lock(p);
    p->st.position_ms = to;
    uint32_t sound = p->set.scrub_sound;
    unlock(p);
    long long now = clock_now_ms();
    if(!p->scrubbing)
    {
        p->scrubbing = 1;
        ambience_start(&p->amb, (int)sound, (uint32_t)now | 1u);
    }
    p->scrub_until = now + PLAYER_SCRUB_HOLD_MS;
}

/* While a jump is held: a grain of the scrub sound; once it was let go,
   the track again from the place reached, fading in. 1 when the status
   changed. */
static int scrub_grain(struct player* p)
{
    if(clock_now_ms() >= p->scrub_until)
    {
        seek_track(p, p->st.position_ms);
        p->resync = 0;
        p->fade_in = FADE_IN_FRAMES;
        return 1;
    }
    lock(p);
    float g = output_gain(p->set.volume) * SCRUB_LEVEL;
    unlock(p);
    float* grain = p->grains + (size_t)2 * OUTPUT_GRAIN * p->grain_idx;
    ambience_fill(&p->amb, grain, OUTPUT_GRAIN, g);
    p->grain_idx ^= 1;
    int rc = output_write(p->out, grain);
    if(rc < 0)
    {
        set_error(p, QR_ERR_AUDIO_OUT, rc);
        stop(p);
        return 1;
    }
    return 0;
}

/* Starts the track after (dir > 0) or before `from` in the queue, passing
   over those that cannot be played (MAX_UNPLAYABLE at most). wrap goes
   around the ends. 0 when a track plays; -1 at an end, or when every
   candidate failed (the last error stays in the status). */
static int advance(struct player* p, int from, int dir, int wrap)
{
    int count = p->tracks.count(p->tracks.ctx);
    int i = from;
    for(int tries = 0; tries < MAX_UNPLAYABLE && tries < count; tries++)
    {
        i += dir;
        if(i < 0 || i >= count)
        {
            if(!wrap)
                return -1;
            i = i < 0 ? count - 1 : 0;
        }
        if(i == from && tries)
            return -1;
        if(start_track(p, i, 0) == 0)
            return 0;
        /* A command came while the track opened: it decides. */
        if(commands_waiting(p))
            return -1;
    }
    return -1;
}

/* What follows the end of a track, after the repeat setting. A track
   that gave no audio is not repeated, and after MAX_UNPLAYABLE such
   tracks in a row the player stops. */
static void end_of_track(struct player* p)
{
    lock(p);
    int i = p->st.queue_index;
    uint32_t repeat = p->set.repeat;
    unlock(p);
    int played = p->src.played;
    p->unplayable = played ? 0 : p->unplayable + 1;
    if(p->unplayable >= MAX_UNPLAYABLE)
    {
        trace("player: %d tracks in a row without audio, stopping", p->unplayable);
        p->unplayable = 0;
        stop(p);
        return;
    }
    if(repeat == QR_REPEAT_TRACK && played)
    {
        if(start_track(p, i, 0) != 0)
            stop(p);
        return;
    }
    if(advance(p, i, 1, repeat == QR_REPEAT_QUEUE) == 0)
        return;
    trace("player: end of the queue");
    drain(p);
    stop(p);
}

static void pause_now(struct player* p)
{
    /* A jump still held ends where it reached. */
    if(p->scrubbing)
        seek_track(p, p->st.position_ms);
    set_state(p, QR_STATE_PAUSED);
    note_place(p, 1);
}

/* Paused: plays on; stopped: plays the last track again. */
static void play_now(struct player* p, uint32_t state)
{
    if(state == QR_STATE_PAUSED)
        set_state(p, QR_STATE_PLAYING);
    else if(state == QR_STATE_STOPPED && p->st.queue_index >= 0)
        start_track(p, p->st.queue_index, 0);
}

/* One request; returns 1 when the status changed. */
static int apply(struct player* p, const struct request* rq)
{
    uint32_t state = p->st.state;
    switch(rq->command)
    {
    case QR_CMD_PLAY_QUEUE:
        if(rq->arg < 0 || rq->arg >= p->tracks.count(p->tracks.ctx))
            return 0;
        p->unplayable = 0;
        start_track(p, rq->arg, 0);
        return 1;
    case QR_CMD_TOGGLE_PAUSE:
        if(state == QR_STATE_PLAYING)
            pause_now(p);
        else
            play_now(p, state);
        return 1;
    /* What a remote control's button showed, rather than a toggle: two
       pages a moment apart never undo each other. */
    case QR_CMD_PLAY:
        if(state != QR_STATE_PLAYING)
            play_now(p, state);
        return 1;
    case QR_CMD_PAUSE:
        if(state == QR_STATE_PLAYING)
            pause_now(p);
        return 1;
    case QR_CMD_STOP:
        stop(p);
        return 1;
    case QR_CMD_SEEK:
        if(p->src.fd < 0)
            return 0;
        seek_track(p, p->st.position_ms + rq->arg);
        p->resync = 0;
        return 1;
    case QR_CMD_SCRUB:
        if(p->src.fd < 0)
            return 0;
        /* Paused, nothing sounds: an ordinary jump. */
        if(state != QR_STATE_PLAYING)
        {
            seek_track(p, p->st.position_ms + rq->arg);
            p->resync = 0;
        }
        else
            scrub(p, rq->arg);
        return 1;
    case QR_CMD_SKIP:
    {
        int i = p->st.queue_index;
        if(i < 0)
            return 0;
        if(rq->arg < 0 && p->src.fd >= 0 && p->st.position_ms > RESTART_ON_PREVIOUS_MS)
        {
            seek_track(p, 0);
            p->resync = 0;
            return 1;
        }
        int was_paused = state == QR_STATE_PAUSED;
        p->unplayable = 0;
        if(advance(p, i, rq->arg < 0 ? -1 : 1, 1) != 0)
            return 1; /* nothing else to play: the state, maybe an error, is reported */
        if(was_paused)
            set_state(p, QR_STATE_PAUSED);
        return 1;
    }
    }
    return 0;
}

/* Decodes until a grain is ready and queues it on the port. Returns 1, 0
   at the end of the track, or -1 with the error recorded. */
static int produce_grain(struct player* p)
{
    struct source* s = &p->src;
    if(p->resync)
    {
        /* A read gave up midway for a command: from where the sound is. */
        p->resync = 0;
        seek_track(p, p->st.position_ms);
    }
    int r = source_fill(s);
    if(r < 0)
        set_error(p, s->error_site, s->error);
    if(r <= 0)
        return r;
    lock(p);
    float g = output_gain(p->set.volume);
    unlock(p);
    float* grain = p->grains + (size_t)2 * OUTPUT_GRAIN * p->grain_idx;
    for(size_t i = 0; i < 2 * OUTPUT_GRAIN; i++)
        grain[i] = s->buf.fifo[i] * g;
    if(p->fade_in)
    {
        /* After a held jump, the recitation comes back gently. */
        for(uint32_t f = 0; f < OUTPUT_GRAIN; f++)
        {
            uint32_t left = p->fade_in > f ? p->fade_in - f : 0;
            float ramp = 1.0f - (float)left / (float)FADE_IN_FRAMES;
            grain[2 * f] *= ramp;
            grain[2 * f + 1] *= ramp;
        }
        p->fade_in = p->fade_in > OUTPUT_GRAIN ? p->fade_in - OUTPUT_GRAIN : 0;
    }
    source_take_grain(s);
    p->grain_idx ^= 1;
    int rc = output_write(p->out, grain);
    if(rc < 0)
    {
        set_error(p, QR_ERR_AUDIO_OUT, rc);
        return -1;
    }
    p->frames_played += OUTPUT_GRAIN;
    return 1;
}

/* After a grain: the position, announced once per whole second. */
static int advance_position(struct player* p)
{
    int64_t ms = p->base_ms + (int64_t)(p->frames_played * 1000 / OUTPUT_RATE);
    int64_t dur = (int64_t)p->src.info.duration_ms;
    if(dur && ms > dur)
        ms = dur;
    lock(p);
    p->st.position_ms = ms;
    unlock(p);
    if(ms / 1000 == p->notified_second)
        return 0;
    p->notified_second = ms / 1000;
    return 1;
}

/* The port is told when it starts or stops sounding (a pause counts as
   stopped). */
static void announce_playing(struct player* p)
{
    int playing = p->out && p->st.state == QR_STATE_PLAYING;
    if(playing == p->bus_playing)
        return;
    output_set_playing(playing);
    p->bus_playing = playing;
}

/* A grain could not be made: a read that gave up for a command goes on
   after it; anything else ends the track. */
static void grain_failed(struct player* p, int r)
{
    if(r < 0 && p->src.error_site == QR_ERR_READ && commands_waiting(p))
    {
        lock(p);
        p->st.error = 0;
        p->st.error_site = QR_ERR_NONE;
        unlock(p);
        p->resync = 1;
        return;
    }
    if(r == 0)
        end_of_track(p);
    else
    {
        if(p->src.error_site == QR_ERR_READ)
            set_error(p, QR_ERR_NETWORK, EIO);
        stop(p);
    }
}

static void* audio_main(void* arg)
{
    struct player* p = arg;
    for(;;)
    {
        announce_playing(p);
        /* Requests one at a time, all of them before the next grain. */
        struct request rq;
        int have = 0;
        lock(p);
        while(!p->quit && p->q_count == 0 && p->st.state != QR_STATE_PLAYING)
            pthread_cond_wait(&p->cond, &p->lock);
        int quit = p->quit;
        if(p->q_count)
        {
            rq = p->queue[p->q_head];
            p->q_head = (p->q_head + 1) % QUEUE_LEN;
            p->q_count--;
            have = 1;
        }
        unlock(p);
        if(quit)
            break;
        if(have)
        {
            p->tracks.resume(p->tracks.ctx);
            if(apply(p, &rq))
                notify(p);
            continue;
        }
        int changed = 0;
        if(p->st.state == QR_STATE_PLAYING && p->scrubbing)
            changed = scrub_grain(p);
        else if(p->st.state == QR_STATE_PLAYING)
        {
            int r = produce_grain(p);
            if(r > 0)
            {
                if(advance_position(p))
                {
                    /* Once a second: a change in the port's status, as
                       when a game starts, shows in the log; the place is
                       noted. */
                    changed = 1;
                    output_trace_state(p->out);
                    note_place(p, 0);
                }
            }
            else
            {
                grain_failed(p, r);
                changed = 1;
            }
        }
        if(changed)
            notify(p);
    }
    if(p->bus_playing)
        output_set_playing(0);
    close_track(p);
    output_drop(p);
    return NULL;
}

int player_create(struct player** out, const struct player_settings* s, const struct player_tracks* tracks,
                  player_notify_fn notify_fn, void* ctx)
{
    struct player* p = calloc(1, sizeof(*p));
    if(!p)
        return -1;
    p->notify = notify_fn;
    p->ctx = ctx;
    p->tracks = *tracks;
    p->set = *s;
    p->st.state = QR_STATE_STOPPED;
    p->st.volume = s->volume;
    p->st.repeat = s->repeat;
    p->st.seek_back_s = s->seek_back_s;
    p->st.seek_forward_s = s->seek_forward_s;
    p->st.resume = s->resume;
    p->st.volume_step = s->volume_step;
    p->st.scrub_sound = s->scrub_sound;
    p->st.queue_index = -1;
    p->grains = malloc(sizeof(float) * 2 * 2 * OUTPUT_GRAIN);
    if(source_init(&p->src) != 0 || !p->grains)
        goto fail;
    if(pthread_mutex_init(&p->lock, NULL) != 0)
        goto fail;
    if(pthread_cond_init(&p->cond, NULL) != 0)
    {
        pthread_mutex_destroy(&p->lock);
        goto fail;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, AUDIO_STACK);
    int rc = pthread_create(&p->thread, &attr, audio_main, p);
    pthread_attr_destroy(&attr);
    if(rc != 0)
    {
        pthread_cond_destroy(&p->cond);
        pthread_mutex_destroy(&p->lock);
        goto fail;
    }
    *out = p;
    return 0;
fail:
    source_free(&p->src);
    free(p->grains);
    free(p);
    return -1;
}

void player_destroy(struct player* p)
{
    lock(p);
    p->quit = 1;
    pthread_cond_signal(&p->cond);
    unlock(p);
    p->tracks.interrupt(p->tracks.ctx);
    pthread_join(p->thread, NULL);
    pthread_cond_destroy(&p->cond);
    pthread_mutex_destroy(&p->lock);
    source_free(&p->src);
    free(p->grains);
    free(p);
}

void player_request(struct player* p, uint32_t command, int32_t arg)
{
    lock(p);
    /* Settings that need no audio work take effect at once. */
    if(command == QR_CMD_VOLUME)
    {
        p->set.volume = p->st.volume = (uint32_t)(arg < 0 ? 0 : arg > 100 ? 100 : arg);
        unlock(p);
        notify(p);
        return;
    }
    if(command == QR_CMD_SEEK_STEPS)
    {
        uint32_t back = (uint32_t)arg & 0xffff, forward = (uint32_t)arg >> 16;
        if(back >= QR_SEEK_STEP_MIN && back <= QR_SEEK_STEP_MAX && forward >= QR_SEEK_STEP_MIN &&
           forward <= QR_SEEK_STEP_MAX)
        {
            p->set.seek_back_s = p->st.seek_back_s = back;
            p->set.seek_forward_s = p->st.seek_forward_s = forward;
        }
        unlock(p);
        notify(p);
        return;
    }
    if(command == QR_CMD_REPEAT)
    {
        if(arg >= QR_REPEAT_OFF && arg <= QR_REPEAT_QUEUE)
            p->set.repeat = p->st.repeat = (uint32_t)arg;
        unlock(p);
        notify(p);
        return;
    }
    if(command == QR_CMD_RESUME)
    {
        if(arg == 0 || arg == 1)
            p->set.resume = p->st.resume = (uint32_t)arg;
        unlock(p);
        notify(p);
        return;
    }
    if(command == QR_CMD_VOLUME_STEP)
    {
        if(arg >= QR_VOLUME_STEP_MIN && arg <= QR_VOLUME_STEP_MAX)
            p->set.volume_step = p->st.volume_step = (uint32_t)arg;
        unlock(p);
        notify(p);
        return;
    }
    if(command == QR_CMD_SCRUB_SOUND)
    {
        if(arg >= 0 && arg < QR_SCRUB_COUNT)
            p->set.scrub_sound = p->st.scrub_sound = (uint32_t)arg;
        unlock(p);
        notify(p);
        return;
    }
    int dropped = p->q_count == QUEUE_LEN;
    if(dropped)
    {
        /* Commands come from button presses: this only happens if the
           audio thread is stuck, and the oldest command matters least. */
        p->q_head = (p->q_head + 1) % QUEUE_LEN;
        p->q_count--;
    }
    struct request* rq = &p->queue[(p->q_head + p->q_count) % QUEUE_LEN];
    rq->command = command;
    rq->arg = arg;
    p->q_count++;
    pthread_cond_signal(&p->cond);
    unlock(p);
    /* The audio thread may wait for the network in a read: it gives up,
       and takes the command. Every queued command is one interrupt() and,
       once taken, one resume(): the dropped one is never taken. */
    p->tracks.interrupt(p->tracks.ctx);
    if(dropped)
        p->tracks.resume(p->tracks.ctx);
}

void player_status(struct player* p, struct qr_status* st)
{
    lock(p);
    *st = p->st;
    unlock(p);
}

void player_get_settings(struct player* p, struct player_settings* s)
{
    lock(p);
    *s = p->set;
    unlock(p);
}
