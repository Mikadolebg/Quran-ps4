#include "positions.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog.h"
#include "clock.h"
#include "file.h"
#include "jbuf.h"
#include "paths.h"
#include "protocol.h"
#include "repos.h"
#include "surah.h"
#include "trace.h"

struct spot
{
    char id[QR_ID_MAX];
    int surah;
    int64_t ms;          /* 0: from its start */
    int64_t duration_ms; /* 0 when unknown */
    uint32_t used;       /* larger for a track played later */
};

static struct
{
    pthread_mutex_t lock; /* every field below */
    pthread_cond_t wake;  /* save or quit set */
    pthread_cond_t done;  /* a write ended */
    pthread_t writer;
    int running;          /* the writer runs */
    struct spot* spots;
    size_t n, cap;
    uint32_t used;        /* the largest used */
    long last;            /* the spot noted last (the track playing), or -1 */
    int dirty;            /* the places differ from the file */
    int save;             /* the writer is to write them now */
    int writing;          /* the writer writes, the lock let go */
    int quit;
    long long asked_ms;   /* when a write was last asked for, 0 before any note */
    unsigned writes;
    void (*written)(void); /* positions_on_write() */
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .last = -1};

/* Under g.lock: the spot of id:surah, or -1. */
static long find(const char* id, int surah)
{
    if(g.last >= 0 && (size_t)g.last < g.n && g.spots[g.last].surah == surah && !strcmp(g.spots[g.last].id, id))
        return g.last;
    for(size_t i = 0; i < g.n; i++)
        if(g.spots[i].surah == surah && !strcmp(g.spots[i].id, id))
            return (long)i;
    return -1;
}

/* Under g.lock: a new spot for id:surah, the one played longest ago
   making room past POSITIONS_MAX; its index, or -1 without memory. */
static long add(const char* id, int surah)
{
    long i;
    if(g.n == POSITIONS_MAX)
    {
        i = 0;
        for(size_t k = 1; k < g.n; k++)
            if(g.spots[k].used < g.spots[i].used)
                i = (long)k;
    }
    else
    {
        if(g.n == g.cap)
        {
            size_t cap = g.cap ? g.cap * 2 : 64;
            if(cap > POSITIONS_MAX)
                cap = POSITIONS_MAX;
            struct spot* grown = realloc(g.spots, cap * sizeof(*grown));
            if(!grown)
                return -1;
            g.spots = grown;
            g.cap = cap;
        }
        i = (long)g.n++;
    }
    snprintf(g.spots[i].id, sizeof(g.spots[i].id), "%s", id);
    g.spots[i].surah = surah;
    return i;
}

/* "id:surah ms used duration", read at the start; a file written before
   the durations has none. */
static void read_line(char* line)
{
    char* colon = strchr(line, ':');
    if(!colon)
        return;
    *colon = 0;
    char *end, *end2, *end3;
    long surah = strtol(colon + 1, &end, 10);
    long long ms = strtoll(end, &end2, 10);
    unsigned long used = strtoul(end2, &end3, 10);
    long long duration = strtoll(end3, NULL, 10);
    if(!catalog_valid_id(line) || end == colon + 1 || end2 == end || surah < 1 || surah > SURAH_COUNT ||
       (ms != 0 && ms < POSITIONS_MIN_MS) || ms < 0 || find(line, (int)surah) >= 0)
        return;
    long i = add(line, (int)surah);
    if(i < 0)
        return;
    g.spots[i].ms = ms;
    g.spots[i].duration_ms = duration > 0 ? duration : 0;
    g.spots[i].used = (uint32_t)used;
    if((uint32_t)used > g.used)
        g.used = (uint32_t)used;
}

/* Under g.lock, let go while the file is written. */
static void write_locked(void)
{
    size_t cap = g.n * (QR_ID_MAX + 72) + 1, len = 0;
    char* text = malloc(cap);
    if(!text)
        return;
    for(size_t i = 0; i < g.n; i++)
        len += (size_t)snprintf(text + len, cap - len, "%s:%d %lld %u %lld\n", g.spots[i].id, g.spots[i].surah,
                                (long long)g.spots[i].ms, (unsigned)g.spots[i].used,
                                (long long)g.spots[i].duration_ms);
    g.dirty = 0;
    g.writing = 1;
    pthread_mutex_unlock(&g.lock);
    int rc = file_replace(QR_POSITIONS, text, len, 0644);
    int err = errno;
    free(text);
    pthread_mutex_lock(&g.lock);
    g.writing = 0;
    g.writes++;
    if(rc != 0)
    {
        g.dirty = 1;
        trace("positions: %s not written (errno %d)", QR_POSITIONS, err);
    }
}

static void* writer_main(void* arg)
{
    (void)arg;
    pthread_mutex_lock(&g.lock);
    for(;;)
    {
        while(!g.save && !g.quit)
            pthread_cond_wait(&g.wake, &g.lock);
        /* A save asked for while this one writes comes round again. */
        g.save = 0;
        int wrote = g.dirty;
        if(wrote)
            write_locked();
        pthread_cond_broadcast(&g.done);
        if(g.quit)
            break;
        void (*written)(void) = g.written;
        if(wrote && written)
        {
            pthread_mutex_unlock(&g.lock);
            written();
            pthread_mutex_lock(&g.lock);
        }
    }
    pthread_mutex_unlock(&g.lock);
    return NULL;
}

int positions_start(void)
{
    pthread_mutex_lock(&g.lock);
    g.n = 0;
    g.used = 0;
    g.last = -1;
    g.dirty = g.save = g.quit = 0;
    g.asked_ms = 0;
    size_t len;
    char* text = repos_read_file(QR_POSITIONS, &len);
    for(char* line = text; line && *line;)
    {
        char* end = strchr(line, '\n');
        if(end)
            *end = 0;
        read_line(line);
        line = end ? end + 1 : NULL;
    }
    free(text);
    trace("positions: %zu tracks", g.n);
    pthread_cond_init(&g.wake, NULL);
    pthread_cond_init(&g.done, NULL);
    g.running = pthread_create(&g.writer, NULL, writer_main, NULL) == 0;
    int running = g.running;
    pthread_mutex_unlock(&g.lock);
    if(!running)
    {
        trace("positions: no writer, the places are kept for this run only");
        pthread_cond_destroy(&g.wake);
        pthread_cond_destroy(&g.done);
        return -1;
    }
    return 0;
}

void positions_stop(void)
{
    pthread_mutex_lock(&g.lock);
    int running = g.running;
    g.quit = 1;
    if(running)
        pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
    if(running)
    {
        pthread_join(g.writer, NULL);
        pthread_cond_destroy(&g.wake);
        pthread_cond_destroy(&g.done);
    }
    pthread_mutex_lock(&g.lock);
    g.running = 0;
    free(g.spots);
    g.spots = NULL;
    g.n = g.cap = 0;
    g.last = -1;
    pthread_mutex_unlock(&g.lock);
}

void positions_flush(long ms)
{
    pthread_mutex_lock(&g.lock);
    if(g.running)
    {
        struct timespec until;
        clock_deadline_in(&until, ms);
        if(g.dirty)
        {
            g.save = 1;
            pthread_cond_signal(&g.wake);
        }
        while((g.save || g.writing) && pthread_cond_timedwait(&g.done, &g.lock, &until) == 0)
            ;
    }
    pthread_mutex_unlock(&g.lock);
}

int64_t positions_get(const char* id, int surah)
{
    pthread_mutex_lock(&g.lock);
    long i = find(id, surah);
    int64_t ms = i >= 0 ? g.spots[i].ms : 0;
    pthread_mutex_unlock(&g.lock);
    return ms;
}

void positions_note(const char* id, int surah, int64_t ms, int64_t duration_ms, int urgent, long long now_ms)
{
    /* Heard long enough, a track is among those played; its place is its
       start near either end. */
    int heard = ms >= POSITIONS_MIN_MS;
    int64_t place = heard && !(duration_ms > 0 && ms > duration_ms - POSITIONS_END_MS) ? ms : 0;
    pthread_mutex_lock(&g.lock);
    long i = find(id, surah);
    int changed = 0;
    if(i < 0 && heard)
    {
        i = add(id, surah);
        changed = i >= 0;
    }
    if(i >= 0)
    {
        /* Another track than the one noted last comes to the top of the
           tracks played last: written now, for the app to show it. */
        if(i != g.last)
            urgent = changed = 1;
        changed |= g.spots[i].ms != place || g.spots[i].duration_ms != duration_ms;
        g.spots[i].ms = place;
        g.spots[i].duration_ms = duration_ms;
        g.spots[i].used = ++g.used;
        g.last = i;
    }
    if(changed)
        g.dirty = 1;
    if(!g.asked_ms)
        g.asked_ms = now_ms;
    if(g.dirty && (urgent || now_ms - g.asked_ms >= POSITIONS_SAVE_MS))
    {
        g.asked_ms = now_ms;
        g.save = 1;
        if(g.running)
            pthread_cond_signal(&g.wake);
    }
    pthread_mutex_unlock(&g.lock);
}

unsigned positions_writes(void)
{
    pthread_mutex_lock(&g.lock);
    unsigned n = g.writes;
    pthread_mutex_unlock(&g.lock);
    return n;
}

void positions_on_write(void (*fn)(void))
{
    pthread_mutex_lock(&g.lock);
    g.written = fn;
    pthread_mutex_unlock(&g.lock);
}

void positions_recent_json(struct jbuf* b, size_t max)
{
    pthread_mutex_lock(&g.lock);
    /* The latest first: each time the latest of those used before. */
    uint32_t below = UINT32_MAX;
    jb_raw(b, "[");
    for(size_t k = 0; k < max; k++)
    {
        long best = -1;
        for(size_t i = 0; i < g.n; i++)
            if(g.spots[i].used < below && (best < 0 || g.spots[i].used > g.spots[best].used))
                best = (long)i;
        if(best < 0)
            break;
        below = g.spots[best].used;
        jb_raw(b, k ? ",[" : "[");
        jb_str(b, g.spots[best].id);
        jb_fmt(b, ",%d,%lld,%lld]", g.spots[best].surah, (long long)g.spots[best].ms,
               (long long)g.spots[best].duration_ms);
    }
    jb_raw(b, "]");
    pthread_mutex_unlock(&g.lock);
}
