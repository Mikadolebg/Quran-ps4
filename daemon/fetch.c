#include "fetch.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clock.h"
#include "conn.h"
#include "http.h"
#include "media.h"
#include "trace.h"

/* A request asks for this many bytes at most: a reader's jump elsewhere
   waits no longer than one of them for its turn. */
#define RUN_BYTES     (4u * 1024 * 1024)
/* A reader waiting further ahead than this in the run under way has the
   run give way, rather than wait for the stream to reach it. */
#define AHEAD_BYTES   (256u * 1024)
#define TIMEOUT_MS    20000
/* Failures in a row before the next mirror. */
#define MIRROR_TRIES  3
#define NOTIFY_MS     1000
/* Every worker together downloads this fast at most. The audio server
   ends its companion past half a CPU core ("CustomCore Cpu usage
   [0.517892]. Therefore I Killed.", BackSound's klog); the console's second
   test lost the service downloading a whole recitation at about 10 MB/s. */
#define RATE_BYTES_PER_S (3ull * 1024 * 1024)
#define RATE_BURST_US    200000
/* While bytes come, the CPU the service used is traced this often. */
#define CPU_TRACE_MS     60000
/* Downloads that do not play (the next track, those asked for) wait while
   the service used more than this much of a core over the last second:
   opening an HTTPS connection costs far more CPU than its bytes, and the
   second test lost the service, three times in a row, a second after it
   started taking up many small surahs at once. */
#define CPU_BUDGET_PERCENT 30
#define CPU_WINDOW_MS      1000
#define CPU_PAUSE_MS       100

struct job
{
    char path[512];
    char urls[FETCH_MAX_MIRRORS][HTTP_MAX_URL];
    int nurls;
    int priority;
    int state;
    unsigned seq; /* the order it was asked in */
    /* The file, open only while a worker holds the job: a list of
       downloads keeps no file open while it waits. */
    struct media* m;
    int64_t size; /* as last seen, for fetch_list() while no file is open */
    uint64_t held;
    int mirror;
    int failures; /* in a row, on this mirror */
    int mirrors_failed;
    long long retry_at;
    int forgotten;
    int worker; /* -1 when none holds it */
    uint64_t next; /* where to go on from */
};

static struct
{
    pthread_mutex_t lock;
    pthread_cond_t cond;
    struct job* jobs[FETCH_MAX_JOBS];
    unsigned seq;
    int quit;
    int started;
    pthread_t threads[FETCH_WORKERS];
    struct conn_slot slots[FETCH_WORKERS];
    struct job* busy[FETCH_WORKERS];
    void (*notify)(void);
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .cond = PTHREAD_COND_INITIALIZER};

static void notify(void)
{
    if(g.notify)
        g.notify();
}

void fetch_set_notify(void (*fn)(void))
{
    g.notify = fn;
}

/* ------------------------------------------------------------------ */
/* Jobs                                                                */

/* Under g.lock. */
static struct job* find(const char* path)
{
    for(int i = 0; i < FETCH_MAX_JOBS; i++)
        if(g.jobs[i] && !g.jobs[i]->forgotten && !strcmp(g.jobs[i]->path, path))
            return g.jobs[i];
    return NULL;
}

/* Under g.lock: removes j from the list and frees it. */
static void drop(struct job* j)
{
    for(int i = 0; i < FETCH_MAX_JOBS; i++)
        if(g.jobs[i] == j)
            g.jobs[i] = NULL;
    media_close(j->m);
    free(j);
}

/* Under g.lock: keeps the progress of the job's open file, for the time
   it waits without it. */
static void remember(struct job* j)
{
    if(j->m)
    {
        j->size = media_size(j->m);
        j->held = media_held(j->m);
    }
}

/* Under g.lock: the job to take now, the most urgent first, or NULL;
   *next_retry is when a failed one may be tried again. */
static struct job* pick(long long now, long long* next_retry)
{
    struct job* best = NULL;
    *next_retry = 0;
    for(int i = 0; i < FETCH_MAX_JOBS; i++)
    {
        struct job* j = g.jobs[i];
        if(!j || j->forgotten || j->worker >= 0 || j->state == FETCH_DONE)
            continue;
        if(j->state == FETCH_FAILED && j->retry_at > now)
        {
            if(!*next_retry || j->retry_at < *next_retry)
                *next_retry = j->retry_at;
            continue;
        }
        if(!best || j->priority < best->priority || (j->priority == best->priority && j->seq < best->seq))
            best = j;
    }
    return best;
}

/* Under g.lock: a job of priority is waiting and every worker is busy:
   the least urgent request under way gives way, when less urgent. */
static void preempt(int priority)
{
    int worst = -1;
    for(int w = 0; w < FETCH_WORKERS; w++)
    {
        if(!g.busy[w])
            return; /* a worker is free */
        if(worst < 0 || g.busy[w]->priority > g.busy[worst]->priority)
            worst = w;
    }
    if(worst >= 0 && g.busy[worst]->priority > priority)
        conn_abort(&g.slots[worst]);
}

/* ------------------------------------------------------------------ */
/* One request                                                         */

enum outcome
{
    MORE,     /* the file is not whole yet, nothing went wrong */
    WHOLE,
    FAILED,   /* this mirror failed */
    MISSING,  /* this mirror has no such file */
    MISMATCH, /* this mirror's file differs from the one begun */
    STOPPED
};

struct request
{
    struct job* job;
    struct media* m;
    const char* url; /* a copy: fetch_want() may change the job's */
    int background;  /* not for the track playing: paced by the CPU used */
    struct conn_slot* slot;
    long long disk_us; /* the worker's CPU writing the file */
    uint64_t start, at, end;
    int mismatch;
    int preempted;
    long long last_notify;
};

static int on_head(void* ctx, const struct http_response* rs)
{
    struct request* r = ctx;
    int64_t total = rs->total;
    if(rs->status == 200)
        r->start = r->at = 0; /* the server sent the whole file */
    else if(rs->from != (int64_t)r->start)
        return 1;
    if(total <= 0 || media_begin(r->m, rs->url, total, rs->etag) != 0)
    {
        r->mismatch = total > 0;
        return 1;
    }
    if(r->end > (uint64_t)total || !r->end)
        r->end = (uint64_t)total;
    return 0;
}

static struct
{
    pthread_mutex_t lock;
    long long due_us; /* when the bytes received so far are paid for */
    uint64_t bytes;   /* since `since`, for the CPU trace */
    unsigned requests; /* opened since `since`: each one a connection */
    long long since, cpu_since;
    /* The workers' own CPU in that time: writing to the files, and the
       rest of their requests (connection, TLS, HTTP); -1 when unknown. */
    long long disk_us, request_us;
} g_rate = {.lock = PTHREAD_MUTEX_INITIALIZER};

/* A worker's CPU time for the trace of throttle(), and one request more. */
static void count_cpu(long long disk_us, long long request_us)
{
    pthread_mutex_lock(&g_rate.lock);
    g_rate.requests++;
    if(disk_us < 0 || request_us < 0 || g_rate.disk_us < 0)
        g_rate.disk_us = g_rate.request_us = -1;
    else
    {
        g_rate.disk_us += disk_us;
        g_rate.request_us += request_us;
    }
    pthread_mutex_unlock(&g_rate.lock);
}

static struct
{
    pthread_mutex_t lock;
    long long t0, cpu0;  /* the window under way */
    int last_percent;    /* of the last whole window, -1 before one */
} g_cpu = {.lock = PTHREAD_MUTEX_INITIALIZER, .last_percent = -1};

/* The share of a core the service used lately, in percent, or -1 when the
   console does not tell. */
static int cpu_percent(void)
{
    long long now = clock_now_ms(), cpu = clock_cpu_ms();
    if(cpu < 0)
        return -1;
    pthread_mutex_lock(&g_cpu.lock);
    if(!g_cpu.t0 || now - g_cpu.t0 > 4 * CPU_WINDOW_MS)
    {
        g_cpu.t0 = now;
        g_cpu.cpu0 = cpu;
    }
    long long span = now - g_cpu.t0;
    int partial = span > 0 ? (int)((cpu - g_cpu.cpu0) * 100 / span) : -1;
    if(span >= CPU_WINDOW_MS)
    {
        g_cpu.last_percent = partial;
        g_cpu.t0 = now;
        g_cpu.cpu0 = cpu;
    }
    int percent = g_cpu.last_percent;
    if(span >= CPU_WINDOW_MS / 4 && partial > percent)
        percent = partial;
    pthread_mutex_unlock(&g_cpu.lock);
    return percent;
}

/* A download that does not play waits while the service is busy: at most
   about a second each time, so that it still moves when playback alone
   uses that much, and no longer once the track playing needs the worker
   (preempt() aborts slot). */
static void cpu_pace(int background, struct conn_slot* slot)
{
    for(int i = 0; background && i < CPU_WINDOW_MS / CPU_PAUSE_MS && !conn_slot_aborted(slot) &&
                   cpu_percent() > CPU_BUDGET_PERCENT;
        i++)
        usleep(CPU_PAUSE_MS * 1000);
}

/* Waits as long as len more bytes take at RATE_BYTES_PER_S, every worker
   together. No lock held by the caller. */
static void throttle(size_t len)
{
    pthread_mutex_lock(&g_rate.lock);
    long long now_ms = clock_now_ms(), now_us = now_ms * 1000;
    if(g_rate.due_us < now_us - RATE_BURST_US)
        g_rate.due_us = now_us - RATE_BURST_US;
    g_rate.due_us += (long long)((uint64_t)len * 1000000ull / RATE_BYTES_PER_S);
    long long wait_us = g_rate.due_us - now_us;
    g_rate.bytes += len;
    if(!g_rate.since || now_ms - g_rate.since > 2 * CPU_TRACE_MS)
    {
        g_rate.since = now_ms;
        g_rate.cpu_since = clock_cpu_ms();
        g_rate.bytes = len;
        g_rate.requests = 1;
        g_rate.disk_us = g_rate.request_us = 0;
    }
    else if(now_ms - g_rate.since >= CPU_TRACE_MS)
    {
        long long cpu = clock_cpu_ms(), span = now_ms - g_rate.since;
        /* Per mille of a core: where the downloads' CPU goes. */
        trace("fetch: %llu KB in %lld s, %u requests, CPU %lld%% of a core (downloads: files %lld.%lld%%, requests "
              "%lld.%lld%%)",
              (unsigned long long)(g_rate.bytes / 1024), span / 1000, g_rate.requests,
              cpu >= 0 && g_rate.cpu_since >= 0 ? (cpu - g_rate.cpu_since) * 100 / span : -1,
              g_rate.disk_us / span / 10, g_rate.disk_us / span % 10, g_rate.request_us / span / 10,
              g_rate.request_us / span % 10);
        g_rate.since = now_ms;
        g_rate.cpu_since = cpu;
        g_rate.bytes = 0;
        g_rate.requests = 0;
        g_rate.disk_us = g_rate.request_us = 0;
    }
    pthread_mutex_unlock(&g_rate.lock);
    if(wait_us > 0)
        usleep((useconds_t)wait_us);
}

static int on_body(void* ctx, const void* data, size_t len)
{
    struct request* r = ctx;
    long long t0 = clock_thread_cpu_us();
    int written = media_write(r->m, r->start, r->at, data, len);
    long long t1 = clock_thread_cpu_us();
    r->disk_us = t0 < 0 || t1 < 0 || r->disk_us < 0 ? -1 : r->disk_us + (t1 - t0);
    if(written != 0)
        return 1;
    r->at += len;
    throttle(len);
    cpu_pace(r->background, r->slot);
    /* A reader waits elsewhere: this request gives way to it. */
    int64_t want = media_wanted(r->m);
    if(want >= 0 && ((uint64_t)want < r->start || (uint64_t)want >= r->end || (uint64_t)want >= r->at + AHEAD_BYTES))
    {
        r->preempted = 1;
        return 1;
    }
    long long now = clock_now_ms();
    if(now - r->last_notify >= NOTIFY_MS)
    {
        r->last_notify = now;
        notify();
    }
    return 0;
}

static int mirror_of(const struct job* j, const char* source)
{
    for(int i = 0; i < j->nurls; i++)
        if(!strcmp(j->urls[i], source))
            return i;
    return -1;
}

/* Under g.lock: the mirror to ask, copied into url. A file begun goes on
   from the mirror it came from, while listed. */
static void choose_mirror(struct job* j, char* url, size_t cap)
{
    char source[HTTP_MAX_URL];
    media_source(j->m, source, sizeof(source));
    int from_source = source[0] ? mirror_of(j, source) : -1;
    if(from_source >= 0 && !j->mirrors_failed)
        j->mirror = from_source;
    snprintf(url, cap, "%s", j->urls[j->mirror]);
}

/* Without g.lock: the job's fields read here are the worker's own while
   it holds the job (next), or set before (m). */
static enum outcome request_once(struct job* j, int w, const char* url, int background)
{
    struct media* m = j->m;
    if(media_whole(m))
        return WHOLE;
    /* A connection costs more CPU than its bytes: paced before it opens. */
    cpu_pace(background, &g.slots[w]);
    struct request r = {j, m, url, background, &g.slots[w], 0, 0, 0, 0, 0, 0, clock_now_ms()};
    long long cpu0 = clock_thread_cpu_us();
    if(media_size(m) < 0)
        r.end = RUN_BYTES; /* the size comes with the answer */
    else
    {
        int64_t want = media_wanted(m);
        uint64_t from = want >= 0 ? (uint64_t)want : j->next;
        if(media_gap(m, from, RUN_BYTES, &r.start, &r.end) != 0)
            return WHOLE;
    }
    r.at = r.start;
    struct http_request rq = {r.url, (int64_t)r.start, (int64_t)r.end - 1, NULL, on_head, on_body, &r,
                              &g.slots[w], TIMEOUT_MS};
    struct http_response rs;
    int rc = http_get(&rq, &rs);
    long long cpu1 = clock_thread_cpu_us();
    count_cpu(r.disk_us, cpu0 < 0 || cpu1 < 0 || r.disk_us < 0 ? -1 : (cpu1 - cpu0) - r.disk_us);
    j->next = r.at;
    if(r.mismatch)
        return MISMATCH;
    if(rc == HTTP_OK || (rc == HTTP_ERR_STOPPED && r.preempted))
        return media_whole(m) ? WHOLE : MORE;
    if(rc == HTTP_ERR_STOPPED)
        return STOPPED;
    if(rc == HTTP_ERR_STATUS && (rs.status == 404 || rs.status == 410))
        return MISSING;
    /* The range asked for is past this mirror's end: another file. */
    if(rc == HTTP_ERR_STATUS && rs.status == 416)
        return MISMATCH;
    return FAILED;
}

/* Under g.lock, after a request: the job's next state. */
static void settle(struct job* j, enum outcome o)
{
    switch(o)
    {
    case MORE:
    case STOPPED:
        j->state = FETCH_WAITING;
        if(o == MORE)
            j->failures = 0;
        return;
    case WHOLE:
        j->state = FETCH_DONE;
        return;
    case MISMATCH:
        /* The file changed on its mirror, or the mirror changed: from
           the start. */
        trace("fetch: %s differs on %s, starting over", j->path, j->urls[j->mirror]);
        media_reset(j->m);
        j->next = 0;
        j->state = FETCH_WAITING;
        return;
    case FAILED:
    case MISSING:
        if(o == FAILED && ++j->failures < MIRROR_TRIES)
        {
            j->state = FETCH_WAITING;
            return;
        }
        j->failures = 0;
        if(++j->mirrors_failed < j->nurls)
        {
            j->mirror = (j->mirror + 1) % j->nurls;
            trace("fetch: %s: trying %s", j->path, j->urls[j->mirror]);
            j->state = FETCH_WAITING;
            return;
        }
        trace("fetch: %s: no mirror answers", j->path);
        j->mirrors_failed = 0;
        j->state = FETCH_FAILED;
        j->retry_at = clock_now_ms() + FETCH_RETRY_MS;
        media_fail(j->m);
        return;
    }
}

static void* worker_main(void* arg)
{
    int w = (int)(intptr_t)arg;
    pthread_mutex_lock(&g.lock);
    while(!g.quit)
    {
        long long now = clock_now_ms(), next_retry;
        struct job* j = pick(now, &next_retry);
        if(!j)
        {
            if(next_retry)
            {
                struct timespec until;
                clock_deadline_in(&until, (long)(next_retry - now));
                pthread_cond_timedwait(&g.cond, &g.lock, &until);
            }
            else
                pthread_cond_wait(&g.cond, &g.lock);
            continue;
        }
        if(media_open(&j->m, j->path) != 0)
        {
            /* Too many files open: later. */
            j->m = NULL;
            j->state = FETCH_FAILED;
            j->retry_at = now + FETCH_RETRY_MS;
            continue;
        }
        /* Tried again: a reader of the file waits for it again. */
        media_retry(j->m);
        j->state = FETCH_ACTIVE;
        j->worker = w;
        g.busy[w] = j;
        char url[HTTP_MAX_URL];
        choose_mirror(j, url, sizeof(url));
        int background = j->priority != FETCH_PLAYING;
        conn_slot_reset(&g.slots[w]);
        pthread_mutex_unlock(&g.lock);
        notify();
        enum outcome o = request_once(j, w, url, background);
        pthread_mutex_lock(&g.lock);
        g.busy[w] = NULL;
        j->worker = -1;
        if(!j->forgotten)
            settle(j, o);
        remember(j);
        media_close(j->m);
        j->m = NULL;
        if(j->forgotten || j->state == FETCH_DONE)
            drop(j);
        pthread_mutex_unlock(&g.lock);
        notify();
        pthread_mutex_lock(&g.lock);
    }
    pthread_mutex_unlock(&g.lock);
    return NULL;
}

/* media.h's waker: a reader waits for bytes of m. A download that
   failed keeps its file closed until it is tried again: its reader fails
   at once rather than wait for nothing. */
static void wake(struct media* m)
{
    pthread_mutex_lock(&g.lock);
    struct job* j = find(media_path(m));
    if(j && j->state == FETCH_FAILED && j->worker < 0)
        media_fail(m);
    pthread_cond_broadcast(&g.cond);
    /* A request of the file's own, under way, serves the reader: no
       other request gives way for nothing (and opens a connection again
       when it goes on). */
    if(j && j->worker < 0)
        preempt(FETCH_PLAYING);
    pthread_mutex_unlock(&g.lock);
}

/* ------------------------------------------------------------------ */
/* Interface                                                           */

int fetch_start(void)
{
    for(int w = 0; w < FETCH_WORKERS; w++)
        conn_slot_init(&g.slots[w]);
    media_set_waker(wake);
    g.quit = 0;
    for(int w = 0; w < FETCH_WORKERS; w++)
        if(pthread_create(&g.threads[w], NULL, worker_main, (void*)(intptr_t)w) != 0)
        {
            fetch_stop();
            return -1;
        }
        else
            g.started = w + 1;
    return 0;
}

void fetch_stop(void)
{
    pthread_mutex_lock(&g.lock);
    g.quit = 1;
    for(int w = 0; w < FETCH_WORKERS; w++)
        conn_abort(&g.slots[w]);
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
    for(int w = 0; w < g.started; w++)
        pthread_join(g.threads[w], NULL);
    g.started = 0;
    pthread_mutex_lock(&g.lock);
    for(int i = 0; i < FETCH_MAX_JOBS; i++)
        if(g.jobs[i])
            drop(g.jobs[i]);
    pthread_mutex_unlock(&g.lock);
}

int fetch_want(const char* path, const char* const* urls, int n, int priority)
{
    if(n < 1 || strlen(path) >= sizeof(((struct job*)0)->path))
        return -1;
    if(n > FETCH_MAX_MIRRORS)
        n = FETCH_MAX_MIRRORS;
    pthread_mutex_lock(&g.lock);
    struct job* j = find(path);
    if(!j)
    {
        int slot = -1;
        for(int i = 0; i < FETCH_MAX_JOBS && slot < 0; i++)
            if(!g.jobs[i])
                slot = i;
        if(slot < 0 || !(j = calloc(1, sizeof(*j))))
        {
            pthread_mutex_unlock(&g.lock);
            return -1;
        }
        snprintf(j->path, sizeof(j->path), "%s", path);
        j->worker = -1;
        j->seq = ++g.seq;
        j->size = -1;
        /* What a file begun before holds, for the list. */
        if(media_open(&j->m, path) == 0)
        {
            remember(j);
            media_close(j->m);
            j->m = NULL;
        }
        g.jobs[slot] = j;
    }
    char current[HTTP_MAX_URL];
    snprintf(current, sizeof(current), "%s", j->urls[j->mirror]);
    for(int i = 0; i < n; i++)
        snprintf(j->urls[i], sizeof(j->urls[i]), "%s", urls[i]);
    j->nurls = n;
    int same = mirror_of(j, current);
    j->mirror = same >= 0 ? same : 0;
    j->priority = priority;
    if(j->state == FETCH_FAILED)
    {
        /* Asked again: tried again now. */
        j->state = FETCH_WAITING;
        j->mirrors_failed = 0;
    }
    pthread_cond_broadcast(&g.cond);
    if(j->worker < 0)
        preempt(priority);
    pthread_mutex_unlock(&g.lock);
    return 0;
}

void fetch_forget(const char* path)
{
    pthread_mutex_lock(&g.lock);
    struct job* j = find(path);
    if(j)
    {
        j->forgotten = 1;
        if(j->worker >= 0)
            conn_abort(&g.slots[j->worker]);
        else
            drop(j);
    }
    pthread_mutex_unlock(&g.lock);
}

int fetch_list(struct fetch_progress* out, int max)
{
    pthread_mutex_lock(&g.lock);
    int n = 0;
    for(int i = 0; i < FETCH_MAX_JOBS && n < max; i++)
    {
        struct job* j = g.jobs[i];
        if(!j || j->forgotten)
            continue;
        struct fetch_progress* p = &out[n++];
        snprintf(p->path, sizeof(p->path), "%s", j->path);
        p->priority = (uint8_t)j->priority;
        p->state = (uint8_t)j->state;
        p->size = j->m ? media_size(j->m) : j->size;
        p->held = j->m ? media_held(j->m) : j->held;
    }
    pthread_mutex_unlock(&g.lock);
    return n;
}
