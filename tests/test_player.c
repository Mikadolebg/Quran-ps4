/* The playback engine with the fake decoder and output: whole files, the
   queue's order and repeat, pause, seek, skip, the commands' interruption
   of the queue's reads, and the error paths.

   usage: test_player DATA_DIR */
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "fake.h"
#include "helpers.h"
#include "mp3.h"
#include "output.h"
#include "player.h"

/* Polling step and limit of the waits below (the tests' own clock). */
#define STEP_US    2000
#define TIMEOUT_US 20000000
/* Tracks of the longest queue below, and room for a file's path. */
#define QUEUE_MAX 3
#define PATH_LEN  512

/* Makes the queue the files of g_dir named in the array names. */
#define SET_QUEUE(names) set_queue(names, (int)(sizeof(names) / sizeof((names)[0])))

static const char* g_data;
static char g_dir[256];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_notified;

/* The queue, as the service keeps it: the files of its tracks, the
   descriptor of the one the player opened, and the calls the player made.
   A fault is an open while a track is still open, a close while none is,
   or a descriptor found closed by someone else. */
static char g_queue[QUEUE_MAX][PATH_LEN];
static int g_queue_len;
static int g_track_fd = -1;
static int g_track_faults;
static int g_interrupts, g_resumes;
/* g_resumes when the player last opened a track, and last closed one. */
static int g_resumes_at_open, g_resumes_at_close;
/* The player whose state queue_open notes, and that state. */
static struct player* g_watched;
static int g_state_at_open = -1;
/* Where the queue says a track was left (resume_at), and what the player
   told of the places (left_at): how many times, the last ones. */
static int64_t g_left_ms_given;
static int g_left_calls, g_left_urgent;
static int64_t g_left_ms, g_left_duration;

static void on_notify(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    g_notified++;
    pthread_mutex_unlock(&g_lock);
}

/* One of the numbers above, read under their lock. */
static int counted(const int* n)
{
    pthread_mutex_lock(&g_lock);
    int v = *n;
    pthread_mutex_unlock(&g_lock);
    return v;
}

static int queue_count(void* ctx)
{
    (void)ctx;
    return counted(&g_queue_len);
}

/* A file that is not there fails here, as in the service: the player gets
   no descriptor for it. */
static int queue_open(void* ctx, int i, int* fd, uint32_t* site)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    struct player* watched = g_watched;
    pthread_mutex_unlock(&g_lock);
    struct qr_status st = {0};
    if(watched)
        player_status(watched, &st);
    pthread_mutex_lock(&g_lock);
    g_state_at_open = watched ? (int)st.state : -1;
    if(g_track_fd >= 0)
        g_track_faults++;
    g_resumes_at_open = g_resumes;
    g_track_fd = i >= 0 && i < g_queue_len ? open(g_queue[i], O_RDONLY) : -1;
    *fd = g_track_fd;
    pthread_mutex_unlock(&g_lock);
    if(*fd >= 0)
        return 0;
    *site = QR_ERR_OPEN;
    return -1;
}

static void queue_close(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    if(g_track_fd < 0 || close(g_track_fd) != 0)
        g_track_faults++;
    g_track_fd = -1;
    g_resumes_at_close = g_resumes;
    pthread_mutex_unlock(&g_lock);
}

static void queue_interrupt(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    g_interrupts++;
    pthread_mutex_unlock(&g_lock);
}

static void queue_resume(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    g_resumes++;
    pthread_mutex_unlock(&g_lock);
}

static int64_t queue_resume_at(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    int64_t ms = g_left_ms_given;
    pthread_mutex_unlock(&g_lock);
    return ms;
}

static void queue_left_at(void* ctx, int64_t ms, int64_t duration_ms, int urgent)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    g_left_calls++;
    g_left_ms = ms;
    g_left_duration = duration_ms;
    g_left_urgent = urgent;
    pthread_mutex_unlock(&g_lock);
}

static const struct player_tracks kTracks = {
    .count = queue_count,
    .open = queue_open,
    .close = queue_close,
    .interrupt = queue_interrupt,
    .resume = queue_resume,
    .resume_at = queue_resume_at,
    .left_at = queue_left_at,
};

static void set_queue(const char* const* names, int n)
{
    pthread_mutex_lock(&g_lock);
    for(int i = 0; i < n; i++)
        snprintf(g_queue[i], PATH_LEN, "%s/%s", g_dir, names[i]);
    g_queue_len = n;
    pthread_mutex_unlock(&g_lock);
}

static void set_track(const char* name)
{
    set_queue(&name, 1);
}

/* The queue most tests play: a and b, at 44.1 and 48 kHz, then c, the
   4-second file. A queue of one track plays kFirst. */
static const char* const kAbc[] = {"a.mp3", "b.mp3", "c.mp3"};
static const int kA = 0, kB = 1, kC = 2, kFirst = 0;

static void copy(const char* from, const char* to)
{
    char src[512], dst[512];
    snprintf(src, sizeof(src), "%s/%s", g_data, from);
    snprintf(dst, sizeof(dst), "%s/%s", g_dir, to);
    copy_file(src, dst);
}

/* The tags and the Xing frame of `from`, without any audio frame. */
static void copy_head(const char* from, const char* to)
{
    char src[512], dst[512];
    snprintf(src, sizeof(src), "%s/%s", g_data, from);
    snprintf(dst, sizeof(dst), "%s/%s", g_dir, to);
    int fd = open(src, O_RDONLY);
    struct mp3_info info;
    CHECK(fd >= 0 && mp3_probe_fd(fd, &info, NULL) == 0 && info.header_frame);
    size_t n = (size_t)(info.audio_start + info.first.bytes);
    char* buf = malloc(n);
    CHECK(pread(fd, buf, n, 0) == (ssize_t)n);
    close(fd);
    FILE* f = fopen(dst, "wb");
    fwrite(buf, 1, n, f);
    fclose(f);
    free(buf);
}

/* Waits until the status satisfies pred; 1 when it did. */
static int wait_for(struct player* p, int (*pred)(const struct qr_status*, const void*), const void* arg,
                    struct qr_status* st)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        player_status(p, st);
        if(pred(st, arg))
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static int is_state(const struct qr_status* st, const void* arg)
{
    return st->state == *(const uint32_t*)arg;
}

static int is_playing_track(const struct qr_status* st, const void* arg)
{
    return st->state == QR_STATE_PLAYING && st->queue_index == *(const int*)arg;
}

static int position_at_least(const struct qr_status* st, const void* arg)
{
    return st->position_ms >= *(const int64_t*)arg;
}

static const uint32_t kStopped = QR_STATE_STOPPED, kPlaying = QR_STATE_PLAYING, kPaused = QR_STATE_PAUSED;

static struct player* start_player_with(uint32_t repeat, uint32_t resume)
{
    struct player_settings s = {100,    repeat, QR_SEEK_STEP_DEFAULT, QR_SEEK_STEP_DEFAULT,
                                resume, QR_VOLUME_STEP_DEFAULT, QR_SCRUB_SILENCE};
    struct player* p;
    CHECK_EQ_INT(player_create(&p, &s, &kTracks, on_notify, NULL), 0);
    return p;
}

static struct player* start_player(uint32_t repeat)
{
    return start_player_with(repeat, 0);
}

/* Destroys the player, which has then closed every track it opened, the
   descriptors left open until then: they are the queue's. */
static void end_player(struct player* p)
{
    player_destroy(p);
    CHECK_EQ_INT(counted(&g_track_fd), -1);
    CHECK_EQ_INT(counted(&g_track_faults), 0);
}

/* A whole file: its length at 48 kHz, a clean 1 kHz sine, then stop. */
static void test_whole_file(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 0);
    fake_output_reset();
    set_track("a.mp3");
    struct player* p = start_player(QR_REPEAT_OFF);
    int before = counted(&g_notified);
    player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
    struct qr_status st;
    CHECK(wait_for(p, is_playing_track, &kFirst, &st));
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK(counted(&g_notified) - before >= 4); /* start, three seconds, stop */
    CHECK_EQ_INT(st.error_site, QR_ERR_NONE);
    /* 3 s of sine; the frame count includes the encoder's delay and
       padding, and the last grain is completed with silence. */
    size_t frames = fake_output_frames();
    double seconds = (double)frames / OUTPUT_RATE;
    printf("  whole file: %zu frames (%.3f s), %ld frames decoded\n", frames, seconds, fake_decoder_frames());
    CHECK(seconds > 3.0 && seconds < 3.1);
    static float out[2 * 48000];
    size_t n = fake_output_copy(out, 48000);
    CHECK_EQ_INT(n, 48000);
    /* Zero crossings of the left channel over the second half-second
       (past the filter's start): 1000 per half-second for 1 kHz. */
    int crossings = 0;
    double peak = 0;
    for(size_t i = 24000; i < 48000; i++)
    {
        if((out[2 * i - 2] < 0) != (out[2 * i] < 0))
            crossings++;
        peak = fmax(peak, fabs(out[2 * i]));
    }
    CHECK(crossings >= 998 && crossings <= 1002);
    CHECK(fabs(peak - 0.5) < 0.01);
    CHECK_EQ_INT(fake_output_open_ports(), 0);
    end_player(p);
}

/* The other formats, at 44.1 kHz and at 96 kHz (halved before the
   filter): their length at 48 kHz and the tone of their left channel, the
   file's own 440 Hz for WAV, whose samples need no decoder, the fake
   decoder's 1 kHz for FLAC, with its blocks of up to 8192 samples. */
static void test_formats(void)
{
    static const struct
    {
        const char* name;
        double seconds;
        int crossings; /* in 0.25 s */
    } files[] = {{"s16.wav", 1.5, 220},  {"f32.wav", 0.5, 220},  {"s16.flac", 1.5, 500},
                 {"s24.flac", 0.5, 500}, {"sine.ogg", 1.5, 500}, {"sine.opus", 1.5, 500},
                 {"sine.aac", 1.5, 500}, {"sine.m4a", 1.5, 500}, {"sine.mp2", 1.5, 500}};
    for(size_t f = 0; f < sizeof(files) / sizeof(files[0]); f++)
    {
        fake_decoder_set(0, 0, 0);
        fake_output_set(0, 0);
        fake_output_reset();
        copy(files[f].name, files[f].name);
        set_track(files[f].name);
        struct player* p = start_player(QR_REPEAT_OFF);
        player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
        struct qr_status st;
        CHECK(wait_for(p, is_playing_track, &kFirst, &st));
        CHECK(wait_for(p, is_state, &kStopped, &st));
        CHECK_EQ_INT(st.error_site, QR_ERR_NONE);
        double seconds = (double)fake_output_frames() / OUTPUT_RATE;
        static float out[2 * 48000];
        size_t n = fake_output_copy(out, 48000);
        int crossings = 0;
        for(size_t i = 4801; i < 4800 + 12000 && i < n; i++)
            crossings += (out[2 * i - 2] < 0) != (out[2 * i] < 0);
        printf("  %s: %.3f s, %d crossings in 0.25 s\n", files[f].name, seconds, crossings);
        CHECK(seconds >= files[f].seconds && seconds < files[f].seconds + 0.1);
        CHECK(crossings >= files[f].crossings - 2 && crossings <= files[f].crossings + 2);
        end_player(p);
    }
}

/* REPEAT_OFF plays the rest of the queue in order, then stops;
   REPEAT_QUEUE goes around; REPEAT_TRACK replays the same track. */
static void test_queue_and_repeat(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 0);
    SET_QUEUE(kAbc);
    struct qr_status st;

    struct player* p = start_player(QR_REPEAT_OFF);
    player_request(p, QR_CMD_PLAY_QUEUE, kB);
    CHECK(wait_for(p, is_playing_track, &kB, &st));
    CHECK(wait_for(p, is_playing_track, &kC, &st));
    CHECK(wait_for(p, is_state, &kStopped, &st));
    end_player(p);

    p = start_player(QR_REPEAT_QUEUE);
    player_request(p, QR_CMD_PLAY_QUEUE, kC);
    CHECK(wait_for(p, is_playing_track, &kC, &st));
    CHECK(wait_for(p, is_playing_track, &kA, &st));
    player_request(p, QR_CMD_STOP, 0);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    end_player(p);

    fake_output_set(0, 1000);
    p = start_player(QR_REPEAT_TRACK);
    player_request(p, QR_CMD_PLAY_QUEUE, kA);
    int64_t late = 2000;
    CHECK(wait_for(p, position_at_least, &late, &st));
    /* Back to the start of the same track after its end. */
    int looped = 0;
    for(int t = 0; t < TIMEOUT_US && !looped; t += STEP_US)
    {
        player_status(p, &st);
        looped = st.position_ms < 1000 && st.queue_index == kA && st.state == QR_STATE_PLAYING;
        usleep(STEP_US);
    }
    CHECK(looped);
    end_player(p);
}

static int playing_state_is(int want)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        if(fake_output_playing() == want)
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

/* The media bus is told when the service plays, as the system's BGM player
   does: on at play, off at pause, on again, off at stop; nothing at start. */
static void test_playing_state(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 20000); /* about real time: the file outlasts the test */
    fake_output_reset();
    set_track("c.mp3");
    struct player* p = start_player(QR_REPEAT_OFF);
    usleep(30000);
    CHECK_EQ_INT(fake_output_playing_calls(), 0);
    struct qr_status st;
    pthread_mutex_lock(&g_lock);
    g_watched = p;
    pthread_mutex_unlock(&g_lock);
    player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    /* While the track opened, the status said so: a press then is no
       press on the track before. */
    CHECK_EQ_INT(counted(&g_state_at_open), QR_STATE_OPENING);
    pthread_mutex_lock(&g_lock);
    g_watched = NULL;
    pthread_mutex_unlock(&g_lock);
    CHECK(playing_state_is(1));
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    CHECK(playing_state_is(0));
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    CHECK(playing_state_is(1));
    player_request(p, QR_CMD_STOP, 0);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK(playing_state_is(0));
    CHECK_EQ_INT(fake_output_playing_calls(), 4);
    end_player(p);
    CHECK_EQ_INT(fake_output_playing(), 0);
}

static void test_pause_seek_skip(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 2000); /* 2 ms per 21 ms grain */
    SET_QUEUE(kAbc);
    struct qr_status st;
    struct player* p = start_player(QR_REPEAT_OFF);
    /* c is the 4-second file: room for the seeks below. */
    player_request(p, QR_CMD_PLAY_QUEUE, kC);
    int64_t half = 500;
    CHECK(wait_for(p, position_at_least, &half, &st));

    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    size_t frozen = fake_output_frames();
    usleep(100000);
    CHECK_EQ_INT(fake_output_frames(), frozen);
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPlaying, &st));

    /* Seeks are made while paused, where the position stays where the
       seek put it. */
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    int64_t target = st.position_ms + 800;
    player_request(p, QR_CMD_SEEK, 800);
    CHECK(wait_for(p, position_at_least, &target, &st));
    CHECK_EQ_INT(st.position_ms, target);
    /* Far past the end: one second before it. */
    player_request(p, QR_CMD_SEEK, 3600000);
    int64_t near_end = st.duration_ms - 1000;
    CHECK(wait_for(p, position_at_least, &near_end, &st));
    CHECK_EQ_INT(st.position_ms, near_end);
    player_request(p, QR_CMD_SEEK, -3600000);
    usleep(30000);
    player_status(p, &st);
    CHECK_EQ_INT(st.position_ms, 0);

    /* A skip goes around the queue (a, b, c); "previous" restarts the
       track past 3 s, else goes to the previous track. */
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    player_request(p, QR_CMD_SKIP, 1);
    CHECK(wait_for(p, is_playing_track, &kA, &st));
    player_request(p, QR_CMD_SKIP, 1);
    CHECK(wait_for(p, is_playing_track, &kB, &st));
    player_request(p, QR_CMD_SKIP, -1);
    CHECK(wait_for(p, is_playing_track, &kA, &st));
    player_request(p, QR_CMD_SKIP, -1);
    CHECK(wait_for(p, is_playing_track, &kC, &st));
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    player_request(p, QR_CMD_SEEK, 3200); /* stops at 4.05 s - 1 s */
    int64_t past = 3001;
    CHECK(wait_for(p, position_at_least, &past, &st));
    player_request(p, QR_CMD_SKIP, -1);
    usleep(30000);
    player_status(p, &st);
    CHECK_EQ_INT(st.queue_index, kC);
    CHECK_EQ_INT(st.position_ms, 0);
    CHECK_EQ_INT(st.state, QR_STATE_PAUSED);
    player_request(p, QR_CMD_SKIP, -1);
    usleep(30000);
    player_status(p, &st);
    CHECK_EQ_INT(st.queue_index, kB);
    CHECK_EQ_INT(st.state, QR_STATE_PAUSED);

    player_request(p, QR_CMD_VOLUME, 40);
    player_request(p, QR_CMD_REPEAT, QR_REPEAT_QUEUE);
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 40);
    CHECK_EQ_INT(st.repeat, QR_REPEAT_QUEUE);
    player_request(p, QR_CMD_VOLUME, 250);
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 100);
    end_player(p);
}

/* A command makes the queue's reads give up at once, for the audio thread
   may be waiting in one for the network; the audio thread lets them wait
   again before it applies the command, so that the track it opens or
   closes for it reads as usual. Settings, which need no audio work,
   interrupt nothing; destroying the player interrupts the reads, for its
   thread to end. */
static void test_interrupt(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 20000); /* about real time: no track ends during the test */
    SET_QUEUE(kAbc);
    struct qr_status st;
    struct player* p = start_player(QR_REPEAT_OFF);
    int interrupts = counted(&g_interrupts), resumes = counted(&g_resumes);

    player_request(p, QR_CMD_PLAY_QUEUE, kB);
    CHECK_EQ_INT(counted(&g_interrupts), interrupts + 1);
    CHECK(wait_for(p, is_playing_track, &kB, &st));
    CHECK_EQ_INT(counted(&g_resumes_at_open), resumes + 1);
    player_request(p, QR_CMD_SKIP, 1);
    CHECK_EQ_INT(counted(&g_interrupts), interrupts + 2);
    CHECK(wait_for(p, is_playing_track, &kC, &st));
    CHECK_EQ_INT(counted(&g_resumes_at_close), resumes + 2);
    CHECK_EQ_INT(counted(&g_resumes_at_open), resumes + 2);
    player_request(p, QR_CMD_STOP, 0);
    CHECK_EQ_INT(counted(&g_interrupts), interrupts + 3);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK_EQ_INT(counted(&g_resumes_at_close), resumes + 3);

    player_request(p, QR_CMD_VOLUME, 50);
    player_request(p, QR_CMD_REPEAT, QR_REPEAT_QUEUE);
    player_request(p, QR_CMD_SEEK_STEPS, 15 | 90 << 16);
    CHECK_EQ_INT(counted(&g_interrupts), interrupts + 3);
    end_player(p);
    CHECK_EQ_INT(counted(&g_interrupts), interrupts + 4);
    CHECK_EQ_INT(counted(&g_resumes), resumes + 3);
}

static int position_below(const struct qr_status* st, const void* arg)
{
    return st->position_ms < *(const int64_t*)arg;
}

static int64_t counted64(const int64_t* n)
{
    pthread_mutex_lock(&g_lock);
    int64_t v = *n;
    pthread_mutex_unlock(&g_lock);
    return v;
}

/* With the resume setting on, a track starts where the queue says it was
   left; the player tells its place every second of playback and when it
   pauses or gives way, never for a track that did not play. Off, a track
   starts from its start. */
static void test_resume(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 20000); /* about real time */
    fake_output_reset();
    set_track("c.mp3");
    pthread_mutex_lock(&g_lock);
    g_left_ms_given = 1500;
    g_left_calls = 0;
    pthread_mutex_unlock(&g_lock);
    struct player* p = start_player_with(QR_REPEAT_OFF, 1);
    struct qr_status st;
    player_status(p, &st);
    CHECK_EQ_INT(st.resume, 1);
    CHECK_EQ_INT(st.volume_step, QR_VOLUME_STEP_DEFAULT);
    player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    CHECK(st.position_ms >= 1400 && st.position_ms < 2500);
    CHECK_EQ_INT(counted(&g_left_calls), 0);
    /* A second on, the place is told, not urgently. */
    const int64_t later = 2600;
    CHECK(wait_for(p, position_at_least, &later, &st));
    CHECK(counted(&g_left_calls) >= 1);
    CHECK_EQ_INT(counted(&g_left_urgent), 0);
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    CHECK_EQ_INT(counted(&g_left_urgent), 1);
    CHECK(counted64(&g_left_ms) >= 2500);
    CHECK(counted64(&g_left_duration) > 3500 && counted64(&g_left_duration) < 4500);
    player_request(p, QR_CMD_STOP, 0);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    /* Off: from the start, whatever the queue says. */
    player_request(p, QR_CMD_RESUME, 0);
    player_request(p, QR_CMD_RESUME, 7); /* not a setting: ignored */
    player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    CHECK(st.position_ms < 1000);
    CHECK_EQ_INT(st.resume, 0);
    player_request(p, QR_CMD_STOP, 0);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    /* A track that cannot be opened did not play: nothing is told. */
    pthread_mutex_lock(&g_lock);
    g_left_calls = 0;
    pthread_mutex_unlock(&g_lock);
    set_track("missing.mp3");
    player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK_EQ_INT(counted(&g_left_calls), 0);
    pthread_mutex_lock(&g_lock);
    g_left_ms_given = 0;
    pthread_mutex_unlock(&g_lock);
    end_player(p);
}

/* A jump held (QR_CMD_SCRUB): the place moves at once, and the track is
   not read meanwhile, the scrub sound playing in its place; once the jumps
   stop, the track plays from the place reached. Paused, a held jump is an
   ordinary one. The scrub sound and the volume step are settings. */
static void test_scrub(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 20000);
    fake_output_reset();
    set_track("c.mp3");
    struct player* p = start_player(QR_REPEAT_OFF);
    struct qr_status st;
    player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    for(int i = 0; i < 3; i++)
        player_request(p, QR_CMD_SCRUB, 800);
    const int64_t reached = 2400;
    CHECK(wait_for(p, position_at_least, &reached, &st));
    int64_t held = st.position_ms; /* 2400 past where the first jump found it */
    CHECK(held < 2400 + 300);
    long decoded = fake_decoder_frames();
    size_t written = fake_output_frames();
    /* Still held: jumps of nothing, as the pad repeats, each well within
       PLAYER_SCRUB_HOLD_MS of the one before, however busy the machine. */
    for(int i = 0; i < 4; i++)
    {
        usleep(40000);
        player_request(p, QR_CMD_SCRUB, 0);
    }
    usleep(40000);
    player_status(p, &st);
    CHECK_EQ_INT(st.position_ms, held);
    CHECK_EQ_INT(st.state, QR_STATE_PLAYING);
    CHECK_EQ_INT(fake_decoder_frames(), decoded);
    CHECK(fake_output_frames() > written); /* the scrub sound, paced as the track */
    /* Let go: the track again, from there. */
    const int64_t after = 2600;
    CHECK(wait_for(p, position_at_least, &after, &st));
    CHECK(fake_decoder_frames() > decoded);
    /* Backwards, below the start: the start. */
    player_request(p, QR_CMD_SCRUB, -5000);
    const int64_t start = 100;
    CHECK(wait_for(p, position_below, &start, &st));
    player_request(p, QR_CMD_TOGGLE_PAUSE, 0);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    CHECK(st.position_ms < 100);
    /* Paused: an ordinary jump. */
    player_request(p, QR_CMD_SCRUB, 1000);
    const int64_t one = 1000;
    CHECK(wait_for(p, position_at_least, &one, &st));
    CHECK_EQ_INT(st.state, QR_STATE_PAUSED);
    player_request(p, QR_CMD_SCRUB_SOUND, QR_SCRUB_WIND);
    player_request(p, QR_CMD_SCRUB_SOUND, QR_SCRUB_COUNT); /* out of range: ignored */
    player_request(p, QR_CMD_VOLUME_STEP, 12);
    player_request(p, QR_CMD_VOLUME_STEP, QR_VOLUME_STEP_MAX + 1);
    player_status(p, &st);
    CHECK_EQ_INT(st.scrub_sound, QR_SCRUB_WIND);
    CHECK_EQ_INT(st.volume_step, 12);
    struct player_settings set;
    player_get_settings(p, &set);
    CHECK_EQ_INT(set.scrub_sound, QR_SCRUB_WIND);
    CHECK_EQ_INT(set.volume_step, 12);
    end_player(p);
}

static void test_ports_and_errors(void)
{
    /* a, a file that is not there, and a text file named .mp3. */
    static const char* const queue[] = {"a.mp3", "missing.mp3", "not.mp3"};
    static const int kMissing = 1, kText = 2;
    SET_QUEUE(queue);
    struct qr_status st;

    /* A refused port stops the playback, with the error in the status. */
    fake_decoder_set(0, 0, 0);
    fake_output_set((int)0x80260005, 1000);
    fake_output_reset();
    struct player* p = start_player(QR_REPEAT_OFF);
    player_request(p, QR_CMD_PLAY_QUEUE, kA);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, QR_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, QR_ERR_AUDIO_OUT);
    CHECK_EQ_INT((uint32_t)st.error, 0x80260005u);
    CHECK_EQ_INT(fake_output_open_ports(), 0);
    end_player(p);

    fake_output_set(0, 0);
    p = start_player(QR_REPEAT_OFF);
    player_request(p, QR_CMD_PLAY_QUEUE, kMissing);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, QR_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, QR_ERR_OPEN);

    fake_decoder_set(-77, 0, 0);
    player_request(p, QR_CMD_PLAY_QUEUE, kA);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, QR_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, QR_ERR_DECODER);
    CHECK_EQ_INT(st.error, -77);

    /* A decoder that rejects every frame: the file is given up. */
    fake_decoder_set(0, -5, 0);
    player_request(p, QR_CMD_PLAY_QUEUE, kA);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.error_site, QR_ERR_DECODER);
    CHECK_EQ_INT(fake_output_open_ports(), 0);
    end_player(p);

    fake_decoder_set(0, 0, 0);
    p = start_player(QR_REPEAT_OFF);
    player_request(p, QR_CMD_PLAY_QUEUE, kText);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.error_site, QR_ERR_FORMAT);
    end_player(p);
}

/* Tracks that cannot be played are passed over by the end of a track and
   by a skip; a file without audio stops the player at once instead of
   looping. */
static void test_unplayable(void)
{
    /* a, a text file named .mp3, then b. */
    static const char* const mixed[] = {"a.mp3", "not.mp3", "b.mp3"};
    static const int kLast = 2;
    SET_QUEUE(mixed);
    struct qr_status st;
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 0);

    struct player* p = start_player(QR_REPEAT_OFF);
    player_request(p, QR_CMD_PLAY_QUEUE, kA);
    CHECK(wait_for(p, is_playing_track, &kLast, &st));
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK_EQ_INT(st.error_site, QR_ERR_NONE);
    fake_output_set(0, 2000);
    player_request(p, QR_CMD_PLAY_QUEUE, kA);
    CHECK(wait_for(p, is_playing_track, &kA, &st));
    player_request(p, QR_CMD_SKIP, 1);
    CHECK(wait_for(p, is_playing_track, &kLast, &st));
    player_request(p, QR_CMD_STOP, 0);
    CHECK(wait_for(p, is_state, &kStopped, &st));

    /* Only a Xing frame, on repeat: refused once, no replay loop. */
    set_track("header_only.mp3");
    player_request(p, QR_CMD_REPEAT, QR_REPEAT_TRACK);
    long before = fake_decoder_frames();
    player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
    usleep(100000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, QR_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, QR_ERR_FORMAT);
    CHECK_EQ_INT(fake_decoder_frames(), before);
    end_player(p);
}

/* Mono MPEG-2 at 22.05 kHz, the decoder giving mono or stereo PCM. */
static void test_mono(void)
{
    set_track("mono.mp3");
    for(int upmix = 0; upmix < 2; upmix++)
    {
        fake_decoder_set(0, 0, upmix);
        fake_output_set(0, 0);
        fake_output_reset();
        struct player* p = start_player(QR_REPEAT_OFF);
        player_request(p, QR_CMD_PLAY_QUEUE, kFirst);
        struct qr_status st;
        CHECK(wait_for(p, is_playing_track, &kFirst, &st));
        CHECK(wait_for(p, is_state, &kStopped, &st));
        double seconds = (double)fake_output_frames() / OUTPUT_RATE;
        CHECK(seconds > 2.0 && seconds < 2.15);
        static float out[2 * 24000];
        size_t n = fake_output_copy(out, 24000);
        double diff = 0;
        for(size_t i = 0; i < n; i++)
            diff = fmax(diff, fabs(out[2 * i] - out[2 * i + 1]));
        CHECK(diff < 1e-6); /* both channels carry the mono signal */
        end_player(p);
    }
}

int main(int argc, char** argv)
{
    g_data = argc > 1 ? argv[1] : "tests/data";
    snprintf(g_dir, sizeof(g_dir), "/tmp/qr_player_%d", (int)getpid());
    CHECK_EQ_INT(mkdir(g_dir, 0777), 0);
    copy("cbr44.mp3", "a.mp3");
    copy("s48.mp3", "b.mp3");
    copy("vbr44.mp3", "c.mp3");
    copy("mono22.mp3", "mono.mp3");
    copy_head("vbr44.mp3", "header_only.mp3");
    char text[PATH_LEN];
    snprintf(text, sizeof(text), "%s/not.mp3", g_dir);
    FILE* f = fopen(text, "w");
    fputs("not audio at all\n", f);
    fclose(f);
    test_whole_file();
    test_formats();
    test_playing_state();
    test_queue_and_repeat();
    test_pause_seek_skip();
    test_interrupt();
    test_resume();
    test_scrub();
    test_ports_and_errors();
    test_unplayable();
    test_mono();
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_dir);
    CHECK(system(cmd) == 0);
    return check_report("test_player");
}
