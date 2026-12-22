#include "media.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "clock.h"
#include "file.h"
#include "http.h"
#include "trace.h"

/* path.map: the magic, the size (8 bytes, little-endian), the lengths and
   bytes of the mirror's URL and of its ETag, then one byte per block. */
#define MAP_MAGIC "QRMAP1\n"
#define MAP_MAGIC_LEN 7
#define MAX_PATH 512
/* The map is written after this many new blocks, and when the file
   closes: a power cut loses that much at most. */
#define MAP_EVERY 32
/* Files open at once: those playing and downloading. */
#define MAX_OPEN 16
/* A read that waited this long is traced. */
#define SLOW_READ_MS 2000

struct media
{
    char path[MAX_PATH];
    int fd;
    int whole;
    int refs; /* under g_open_lock: the player and the downloader share it */
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int64_t size; /* -1 until a mirror answered */
    uint32_t nblocks;
    uint8_t* have; /* per block: 1 when held */
    uint32_t held;
    int64_t want;  /* where a read waits, -1 when none */
    int failed;
    int interrupted;
    int remove; /* under g_open_lock: REMOVE_* at the last close */
    unsigned unsaved;
    char source[HTTP_MAX_URL];
    char etag[96];
};

enum
{
    REMOVE_NONE,
    REMOVE_PARTS, /* the .part and the .map */
    REMOVE_ALL    /* and the whole file */
};

static pthread_mutex_t g_open_lock = PTHREAD_MUTEX_INITIALIZER;
static struct media* g_open[MAX_OPEN];
static void (*g_wake)(struct media* m);

static void path_with(char* out, const char* path, const char* suffix)
{
    snprintf(out, MAX_PATH + 8, "%s%s", path, suffix);
}

/* ------------------------------------------------------------------ */
/* The map                                                             */

static void put64(uint8_t* p, uint64_t v)
{
    for(int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t get64(const uint8_t* p)
{
    uint64_t v = 0;
    for(int i = 7; i >= 0; i--)
        v = v << 8 | p[i];
    return v;
}

static uint32_t blocks_of(int64_t size)
{
    return (uint32_t)((size + MEDIA_BLOCK - 1) / MEDIA_BLOCK);
}

/* Under m->lock. */
static void save_map(struct media* m)
{
    if(m->whole || m->size < 0)
        return;
    size_t ul = strlen(m->source), el = strlen(m->etag);
    size_t len = MAP_MAGIC_LEN + 8 + 2 + ul + 1 + el + m->nblocks;
    uint8_t* buf = malloc(len);
    if(!buf)
        return;
    uint8_t* p = buf;
    memcpy(p, MAP_MAGIC, MAP_MAGIC_LEN);
    p += MAP_MAGIC_LEN;
    put64(p, (uint64_t)m->size);
    p += 8;
    p[0] = (uint8_t)ul;
    p[1] = (uint8_t)(ul >> 8);
    memcpy(p + 2, m->source, ul);
    p += 2 + ul;
    *p++ = (uint8_t)el;
    memcpy(p, m->etag, el);
    p += el;
    memcpy(p, m->have, m->nblocks);
    char map[MAX_PATH + 8];
    path_with(map, m->path, ".map");
    if(file_replace(map, buf, len, 0644) != 0)
        trace("media: %s not saved (errno %d)", map, errno);
    free(buf);
    m->unsaved = 0;
}

/* Under m->lock: what path.map says, when it matches path.part. */
static void load_map(struct media* m)
{
    char map[MAX_PATH + 8];
    path_with(map, m->path, ".map");
    int fd = open(map, O_RDONLY);
    if(fd < 0)
        return;
    struct stat st;
    uint8_t* buf = NULL;
    if(fstat(fd, &st) == 0 && st.st_size > MAP_MAGIC_LEN + 11 && st.st_size < (1 << 24) &&
       (buf = malloc((size_t)st.st_size)) && file_pread(fd, buf, (size_t)st.st_size, 0) == (size_t)st.st_size)
    {
        const uint8_t *p = buf, *end = buf + st.st_size;
        int64_t size = (int64_t)get64(p + MAP_MAGIC_LEN);
        p += MAP_MAGIC_LEN + 8;
        size_t ul = (size_t)(p[0] | p[1] << 8);
        p += 2;
        struct stat part;
        if(!memcmp(buf, MAP_MAGIC, MAP_MAGIC_LEN) && size > 0 && ul < sizeof(m->source) && p + ul + 1 <= end &&
           fstat(m->fd, &part) == 0 && part.st_size == size)
        {
            memcpy(m->source, p, ul);
            m->source[ul] = 0;
            p += ul;
            size_t el = *p++;
            uint32_t n = blocks_of(size);
            if(el < sizeof(m->etag) && p + el + n == end && (m->have = malloc(n)))
            {
                memcpy(m->etag, p, el);
                m->etag[el] = 0;
                memcpy(m->have, p + el, n);
                m->size = size;
                m->nblocks = n;
                for(uint32_t i = 0; i < n; i++)
                    m->held += m->have[i] = m->have[i] ? 1 : 0;
            }
        }
    }
    free(buf);
    close(fd);
    if(m->size < 0)
    {
        m->source[0] = m->etag[0] = 0;
        trace("media: %s: map unusable, the download starts over", map);
    }
}

/* Under m->lock: every block held, the file takes its own name. */
static void finish(struct media* m)
{
    char part[MAX_PATH + 8], map[MAX_PATH + 8];
    path_with(part, m->path, ".part");
    path_with(map, m->path, ".map");
    if(fsync(m->fd) != 0 || rename(part, m->path) != 0)
    {
        trace("media: %s not completed (errno %d)", m->path, errno);
        save_map(m);
        return;
    }
    unlink(map);
    m->whole = 1;
    trace("media: %s whole (%lld bytes)", m->path, (long long)m->size);
}

/* ------------------------------------------------------------------ */
/* Reads waiting for their bytes                                       */

/* Under m->lock: 1 when [at, at + n) is held, clipped to the size. */
static int range_held(const struct media* m, uint64_t at, size_t n)
{
    if(m->whole)
        return 1;
    if(m->size < 0)
        return 0;
    if(at >= (uint64_t)m->size || !n)
        return 1;
    uint64_t end = at + n < (uint64_t)m->size ? at + n : (uint64_t)m->size;
    for(uint64_t b = at / MEDIA_BLOCK; b <= (end - 1) / MEDIA_BLOCK; b++)
        if(!m->have[b])
            return 0;
    return 1;
}

/* Under m->lock: where a read of [at, at + n) waits, the first of its
   bytes not held, at a block's start (at itself in the first block, or
   before the size is known). The downloader serves that byte: a read
   from inside a block held into the next one waits for the next one,
   which the request under way may be bringing, not for at, behind it
   (taken for a read elsewhere, that request was cut short again and
   again, each time with a new connection, and the stream did not start
   for tens of seconds: the console's log of 2026-12-22). */
static uint64_t first_missing(const struct media* m, uint64_t at, size_t n)
{
    if(m->whole || m->size < 0 || at >= (uint64_t)m->size || !n)
        return at;
    uint64_t end = at + n < (uint64_t)m->size ? at + n : (uint64_t)m->size;
    for(uint64_t b = at / MEDIA_BLOCK; b <= (end - 1) / MEDIA_BLOCK; b++)
        if(!m->have[b])
            return b * MEDIA_BLOCK > at ? b * MEDIA_BLOCK : at;
    return at;
}

/* common/file.h's question: are the bytes there now? */
static int held_now(int fd, uint64_t at, size_t n)
{
    struct media* m = NULL;
    pthread_mutex_lock(&g_open_lock);
    for(int i = 0; i < MAX_OPEN && !m; i++)
        if(g_open[i] && g_open[i]->fd == fd)
            m = g_open[i];
    pthread_mutex_unlock(&g_open_lock);
    if(!m)
        return 1;
    pthread_mutex_lock(&m->lock);
    int ok = range_held(m, at, n);
    pthread_mutex_unlock(&m->lock);
    return ok;
}

/* common/file.h's gate: a read of a partial file waits for its bytes. */
static int gate(int fd, uint64_t at, size_t n)
{
    struct media* m = NULL;
    pthread_mutex_lock(&g_open_lock);
    for(int i = 0; i < MAX_OPEN && !m; i++)
        if(g_open[i] && g_open[i]->fd == fd)
            m = g_open[i];
    pthread_mutex_unlock(&g_open_lock);
    if(!m)
        return 0;
    pthread_mutex_lock(&m->lock);
    int ok = range_held(m, at, n), woken = 0;
    long long start = clock_now_ms(), deadline = start + MEDIA_WAIT_MS;
    while(!ok && !m->failed && !m->interrupted)
    {
        long long left = deadline - clock_now_ms();
        if(left <= 0)
            break;
        m->want = (int64_t)first_missing(m, at, n);
        if(!woken && g_wake)
        {
            woken = 1;
            pthread_mutex_unlock(&m->lock);
            g_wake(m);
            pthread_mutex_lock(&m->lock);
            /* What changed meanwhile is seen before waiting. */
            ok = range_held(m, at, n);
            continue;
        }
        struct timespec until;
        clock_deadline_in(&until, (long)left);
        pthread_cond_timedwait(&m->cond, &m->lock, &until);
        ok = range_held(m, at, n);
    }
    m->want = -1;
    long long waited = clock_now_ms() - start;
    pthread_mutex_unlock(&m->lock);
    /* A wait a listener notices, in the log: what it waited for, and how
       it ended. */
    if(waited >= SLOW_READ_MS)
        trace("media: %s: a read at %llu waited %lld ms (%s)", m->path, (unsigned long long)at, waited,
              ok ? "served" : m->failed ? "failed" : m->interrupted ? "a command came" : "in vain");
    return ok ? 0 : -1;
}

const char* media_path(const struct media* m)
{
    return m->path;
}

void media_set_waker(void (*wake)(struct media* m))
{
    g_wake = wake;
    /* Once, before the threads that read start. */
    file_read_gate = gate;
    file_held = held_now;
}

/* ------------------------------------------------------------------ */
/* Files                                                               */

static void remove_files(const char* path, int whole_too)
{
    char p[MAX_PATH + 8];
    path_with(p, path, ".part");
    unlink(p);
    path_with(p, path, ".map");
    unlink(p);
    if(whole_too)
        unlink(path);
}

int media_open(struct media** out, const char* path)
{
    if(strlen(path) >= MAX_PATH)
        return -1;
    /* The same file is one object, whoever opens it. */
    pthread_mutex_lock(&g_open_lock);
    for(int i = 0; i < MAX_OPEN; i++)
        if(g_open[i] && !strcmp(g_open[i]->path, path))
        {
            g_open[i]->refs++;
            g_open[i]->remove = REMOVE_NONE;
            *out = g_open[i];
            pthread_mutex_unlock(&g_open_lock);
            return 0;
        }
    pthread_mutex_unlock(&g_open_lock);
    struct media* m = calloc(1, sizeof(*m));
    if(!m)
        return -1;
    snprintf(m->path, sizeof(m->path), "%s", path);
    m->size = -1;
    m->want = -1;
    m->refs = 1;
    pthread_mutex_init(&m->lock, NULL);
    pthread_cond_init(&m->cond, NULL);
    struct stat st;
    m->fd = open(path, O_RDONLY);
    if(m->fd >= 0 && fstat(m->fd, &st) == 0)
    {
        m->whole = 1;
        m->size = st.st_size;
    }
    else
    {
        if(m->fd >= 0)
            close(m->fd);
        char part[MAX_PATH + 8];
        path_with(part, path, ".part");
        m->fd = open(part, O_RDWR | O_CREAT, 0644);
        if(m->fd < 0)
        {
            trace("media: %s not opened (errno %d)", part, errno);
            pthread_cond_destroy(&m->cond);
            pthread_mutex_destroy(&m->lock);
            free(m);
            return -1;
        }
        load_map(m);
    }
    /* Another thread may have opened the same file meanwhile: one object
       for both, or the reader would wait for blocks written to another. */
    pthread_mutex_lock(&g_open_lock);
    struct media* other = NULL;
    int slot = -1;
    for(int i = 0; i < MAX_OPEN && !other; i++)
    {
        if(g_open[i] && !strcmp(g_open[i]->path, path))
            other = g_open[i];
        else if(!g_open[i] && slot < 0)
            slot = i;
    }
    if(other)
    {
        other->refs++;
        other->remove = REMOVE_NONE;
    }
    else if(slot >= 0)
        g_open[slot] = m;
    pthread_mutex_unlock(&g_open_lock);
    if(other || slot < 0)
    {
        if(!other)
            trace("media: more than %d files open", MAX_OPEN);
        close(m->fd);
        free(m->have);
        pthread_cond_destroy(&m->cond);
        pthread_mutex_destroy(&m->lock);
        free(m);
        if(!other)
            return -1;
        m = other;
    }
    *out = m;
    return 0;
}

void media_close(struct media* m)
{
    if(!m)
        return;
    pthread_mutex_lock(&g_open_lock);
    int last = --m->refs == 0;
    for(int i = 0; i < MAX_OPEN && last; i++)
        if(g_open[i] == m)
            g_open[i] = NULL;
    int remove = m->remove;
    pthread_mutex_unlock(&g_open_lock);
    if(!last)
        return;
    pthread_mutex_lock(&m->lock);
    if(m->unsaved && remove == REMOVE_NONE)
        save_map(m);
    pthread_mutex_unlock(&m->lock);
    close(m->fd);
    if(remove != REMOVE_NONE)
        remove_files(m->path, remove == REMOVE_ALL);
    free(m->have);
    pthread_cond_destroy(&m->cond);
    pthread_mutex_destroy(&m->lock);
    free(m);
}

void media_remove(const char* path, int whole_too)
{
    pthread_mutex_lock(&g_open_lock);
    struct media* m = NULL;
    for(int i = 0; i < MAX_OPEN && !m; i++)
        if(g_open[i] && !strcmp(g_open[i]->path, path))
            m = g_open[i];
    if(m)
        m->remove = whole_too ? REMOVE_ALL : REMOVE_PARTS;
    else
        remove_files(path, whole_too);
    pthread_mutex_unlock(&g_open_lock);
}

int media_fd(const struct media* m)
{
    return m->fd;
}

int media_whole(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    int whole = m->whole;
    pthread_mutex_unlock(&m->lock);
    return whole;
}

int64_t media_size(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    int64_t size = m->size;
    pthread_mutex_unlock(&m->lock);
    return size;
}

uint64_t media_segments(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    uint64_t bits = 0;
    if(m->whole)
        bits = UINT64_MAX;
    else if(m->size > 0)
        for(int i = 0; i < 64; i++)
        {
            uint64_t from = (uint64_t)m->size * (uint64_t)i / 64, to = (uint64_t)m->size * (uint64_t)(i + 1) / 64;
            if(to > from && range_held(m, from, to - from))
                bits |= 1ull << i;
        }
    pthread_mutex_unlock(&m->lock);
    return bits;
}

uint64_t media_held(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    uint64_t n = 0;
    if(m->whole)
        n = (uint64_t)m->size;
    else if(m->size > 0)
    {
        n = (uint64_t)m->held * MEDIA_BLOCK;
        /* The last block is shorter. */
        if(m->have[m->nblocks - 1])
            n -= (uint64_t)m->nblocks * MEDIA_BLOCK - (uint64_t)m->size;
    }
    pthread_mutex_unlock(&m->lock);
    return n;
}

/* ------------------------------------------------------------------ */
/* The downloader's side                                               */

int media_gap(struct media* m, uint64_t from, uint64_t max_len, uint64_t* start, uint64_t* end)
{
    pthread_mutex_lock(&m->lock);
    int rc = -1;
    if(!m->whole && m->size >= 0 && m->held < m->nblocks)
    {
        uint32_t first = (uint32_t)(from / MEDIA_BLOCK);
        if(first >= m->nblocks)
            first = 0;
        uint32_t b = first;
        while(m->have[b])
            b = (b + 1) % m->nblocks; /* a block is missing: this ends */
        uint32_t e = b, cap = (uint32_t)(max_len / MEDIA_BLOCK);
        if(!cap)
            cap = 1;
        while(e < m->nblocks && !m->have[e] && e - b < cap)
            e++;
        *start = (uint64_t)b * MEDIA_BLOCK;
        *end = (uint64_t)e * MEDIA_BLOCK < (uint64_t)m->size ? (uint64_t)e * MEDIA_BLOCK : (uint64_t)m->size;
        rc = 0;
    }
    pthread_mutex_unlock(&m->lock);
    return rc;
}

int media_begin(struct media* m, const char* url, int64_t size, const char* etag)
{
    pthread_mutex_lock(&m->lock);
    int rc = 0;
    if(m->whole)
        rc = size == m->size ? 0 : -1;
    else if(m->size >= 0)
    {
        rc = size == m->size ? 0 : -1;
        if(!rc && !m->source[0])
            snprintf(m->source, sizeof(m->source), "%s", url);
    }
    else if(size <= 0 || ftruncate(m->fd, size) != 0 || !(m->have = calloc(blocks_of(size), 1)))
        rc = -1;
    else
    {
        m->size = size;
        m->nblocks = blocks_of(size);
        m->held = 0;
        snprintf(m->source, sizeof(m->source), "%s", url);
        snprintf(m->etag, sizeof(m->etag), "%s", etag ? etag : "");
        save_map(m);
    }
    pthread_cond_broadcast(&m->cond);
    pthread_mutex_unlock(&m->lock);
    return rc;
}

void media_source(struct media* m, char* out, size_t cap)
{
    pthread_mutex_lock(&m->lock);
    snprintf(out, cap, "%s", m->source);
    pthread_mutex_unlock(&m->lock);
}

int media_write(struct media* m, uint64_t start, uint64_t at, const void* data, size_t len)
{
    pthread_mutex_lock(&m->lock);
    int rc = -1;
    if(!m->whole && m->size >= 0 && at + len <= (uint64_t)m->size)
    {
        const uint8_t* p = data;
        uint64_t off = at;
        size_t left = len;
        while(left)
        {
            ssize_t put = pwrite(m->fd, p, left, (off_t)off);
            if(put <= 0)
                break;
            p += put;
            off += (uint64_t)put;
            left -= (size_t)put;
        }
        if(!left)
        {
            rc = 0;
            /* The blocks filled whole since start. */
            uint64_t done = at + len;
            uint32_t from = (uint32_t)(start / MEDIA_BLOCK);
            uint32_t to = done == (uint64_t)m->size ? m->nblocks : (uint32_t)(done / MEDIA_BLOCK);
            int changed = 0;
            for(uint32_t b = from; b < to; b++)
                if(!m->have[b])
                {
                    m->have[b] = 1;
                    m->held++;
                    m->unsaved++;
                    changed = 1;
                }
            if(m->held == m->nblocks)
                finish(m);
            else if(m->unsaved >= MAP_EVERY)
                save_map(m);
            if(changed)
                pthread_cond_broadcast(&m->cond);
        }
        else
            trace("media: %s: write failed (errno %d)", m->path, errno);
    }
    pthread_mutex_unlock(&m->lock);
    return rc;
}

int64_t media_wanted(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    int64_t want = m->want;
    pthread_mutex_unlock(&m->lock);
    return want;
}

void media_fail(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    m->failed = 1;
    pthread_cond_broadcast(&m->cond);
    pthread_mutex_unlock(&m->lock);
}

void media_retry(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    m->failed = 0;
    pthread_mutex_unlock(&m->lock);
}

int media_reset(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    int rc = -1;
    if(!m->whole && ftruncate(m->fd, 0) == 0)
    {
        free(m->have);
        m->have = NULL;
        m->size = -1;
        m->nblocks = m->held = m->unsaved = 0;
        m->source[0] = m->etag[0] = 0;
        char map[MAX_PATH + 8];
        path_with(map, m->path, ".map");
        unlink(map);
        rc = 0;
    }
    pthread_mutex_unlock(&m->lock);
    return rc;
}

void media_interrupt(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    m->interrupted = 1;
    pthread_cond_broadcast(&m->cond);
    pthread_mutex_unlock(&m->lock);
}

void media_resume(struct media* m)
{
    pthread_mutex_lock(&m->lock);
    m->interrupted = 0;
    pthread_mutex_unlock(&m->lock);
}
