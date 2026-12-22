#include "session.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "catalog.h"
#include "clock.h"
#include "fetch.h"
#include "file.h"
#include "jbuf.h"
#include "library.h"
#include "media.h"
#include "paths.h"
#include "positions.h"
#include "repos.h"
#include "surah.h"
#include "trace.h"

struct track
{
    char id[QR_ID_MAX];
    int surah;
};

/* A file whole in QR_DATA. */
struct whole
{
    struct track t;
    uint64_t size;
};

static struct
{
    pthread_mutex_t lock;
    struct catalog catalog;
    const char* builtin;
    size_t builtin_len;
    struct track queue[SESSION_QUEUE_MAX];
    int count;
    uint32_t queue_seq, catalog_seq, downloads_seq;
    uint32_t downloads_busy;
    /* The track the player reads, and the one asked for after it. */
    struct track open;    /* "" id when none: its place is noted (daemon/positions.h) */
    struct media* current;
    char current_path[512];
    char next_path[512];
    /* interrupt() calls less resume() calls: above 0, a command waits for
       the player, and its reads must not wait for the network. Below 0
       for a moment when a resume overtakes its interrupt. */
    int interrupts;
    /* The downloads asked for and not yet whole. */
    struct track* wanted;
    int nwanted;
    /* The files whole in QR_DATA, for the remote control page: read once
       at the start, then followed as downloads end and files are deleted
       (the app reads the folders itself). */
    struct whole* wholes;
    int nwholes, wholes_cap;
    uint32_t wholes_seq;
    void (*notify)(void);
} g = {.lock = PTHREAD_MUTEX_INITIALIZER};

/* The downloader's jobs, read under g.lock. */
static struct fetch_progress g_jobs[FETCH_MAX_JOBS];

static struct player_tracks g_tracks;

/* ------------------------------------------------------------------ */
/* Tracks                                                              */

int session_parse_track(const char* text, char id[QR_ID_MAX], int* surah)
{
    const char* colon = strchr(text, ':');
    if(!colon || colon == text || (size_t)(colon - text) >= QR_ID_MAX)
        return -1;
    for(const char* c = text; c < colon; c++)
        if(!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
            return -1;
    char* end;
    long n = strtol(colon + 1, &end, 10);
    if(end == colon + 1 || (*end && *end != '\n' && *end != '\r' && *end != ' ') || n < 0 || n > SURAH_COUNT)
        return -1;
    memcpy(id, text, (size_t)(colon - text));
    id[colon - text] = 0;
    *surah = (int)n;
    return 0;
}

int session_track_path(const char* id, int surah, char* out, size_t cap)
{
    int n = snprintf(out, cap, "%s/%s/%03d.mp3", QR_DATA, id, surah);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

int session_stream_path(const char* id, int surah, char* out, size_t cap)
{
    int n = snprintf(out, cap, "%s/%s-%03d.mp3", QR_STREAMS, id, surah);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

static int is_stream(const char* path)
{
    return !strncmp(path, QR_STREAMS "/", strlen(QR_STREAMS "/"));
}

static int wanted_index(const char* path);

/* Under g.lock: the file track t plays from. A download, whole or under
   way, plays from its own file, which is kept; any other surah streams
   into QR_STREAMS, which keeps nothing. */
static int play_path(const struct track* t, char* path, size_t cap)
{
    struct stat st;
    if(session_track_path(t->id, t->surah, path, cap) != 0)
        return -1;
    if(stat(path, &st) == 0 || wanted_index(path) >= 0)
        return 0;
    mkdir(QR_DATA, 0755);
    mkdir(QR_STREAMS, 0755);
    return session_stream_path(t->id, t->surah, path, cap);
}

/* Under g.lock: asks for the track's file at priority: a download's own
   file, or for FETCH_PLAYING and FETCH_NEXT the file it plays from. 0,
   or -1 when the recitation is unknown or lacks the surah. */
static int want_track(const struct track* t, int priority, char* path, size_t cap)
{
    const struct recitation* r = catalog_find(&g.catalog, t->id);
    if(!r || !recitation_has(r, t->surah))
        return -1;
    if(priority == FETCH_DOWNLOAD ? session_track_path(t->id, t->surah, path, cap) != 0
                                  : play_path(t, path, cap) != 0)
        return -1;
    char urls[CATALOG_MIRRORS][CATALOG_URL_MAX];
    const char* list[CATALOG_MIRRORS];
    int n = 0;
    for(int m = 0; m < r->mirrors; m++)
        if(recitation_url(r, m, t->surah, urls[n], sizeof(urls[n])) == 0)
        {
            list[n] = urls[n];
            n++;
        }
    if(!is_stream(path))
    {
        char dir[300];
        snprintf(dir, sizeof(dir), "%s/%s", QR_DATA, t->id);
        mkdir(QR_DATA, 0755);
        mkdir(dir, 0755);
    }
    struct stat st;
    if(stat(path, &st) == 0)
        return 0; /* whole */
    /* Playing, or next: it comes first already. */
    if(priority == FETCH_DOWNLOAD && (!strcmp(path, g.current_path) || !strcmp(path, g.next_path)))
        return 0;
    return n && fetch_want(path, list, n, priority) == 0 ? 0 : -1;
}

/* Under g.lock: the index in g.wanted of the track at path, asked for as
   a download, or -1. */
static int wanted_index(const char* path)
{
    for(int i = 0; i < g.nwanted; i++)
    {
        char p[512];
        if(session_track_path(g.wanted[i].id, g.wanted[i].surah, p, sizeof(p)) == 0 && !strcmp(p, path))
            return i;
    }
    return -1;
}

/* Under g.lock: track t is whole on disk, size bytes. */
static void whole_add(const struct track* t, uint64_t size)
{
    for(int i = 0; i < g.nwholes; i++)
        if(g.wholes[i].t.surah == t->surah && !strcmp(g.wholes[i].t.id, t->id))
        {
            if(g.wholes[i].size != size)
                g.wholes_seq++;
            g.wholes[i].size = size;
            return;
        }
    if(g.nwholes == g.wholes_cap)
    {
        int cap = g.wholes_cap ? 2 * g.wholes_cap : 128;
        struct whole* grown = realloc(g.wholes, (size_t)cap * sizeof(*grown));
        if(!grown)
            return;
        g.wholes = grown;
        g.wholes_cap = cap;
    }
    g.wholes[g.nwholes].t = *t;
    g.wholes[g.nwholes++].size = size;
    g.wholes_seq++;
}

/* Under g.lock: library_scan()'s. */
static void found_whole(void* ctx, const char* id, int surah, uint64_t size)
{
    (void)ctx;
    struct track t;
    snprintf(t.id, sizeof(t.id), "%s", id);
    t.surah = surah;
    whole_add(&t, size);
}

/* Under g.lock: path is no longer played, nor next. A stream is
   deleted. A download goes back to the downloads' turn; one no longer
   asked for (cancelled) stops, and what it got is deleted. */
static void release(char* path)
{
    if(!path[0] || !strcmp(path, g.current_path) || !strcmp(path, g.next_path))
        return;
    int w = is_stream(path) ? -1 : wanted_index(path);
    char again[512];
    if(w >= 0)
    {
        want_track(&g.wanted[w], FETCH_DOWNLOAD, again, sizeof(again));
        return;
    }
    fetch_forget(path);
    media_remove(path, is_stream(path));
}

/* The streams a stop of the service left behind. */
static void clear_streams(void)
{
    DIR* dp = opendir(QR_STREAMS);
    if(!dp)
        return;
    struct dirent* e;
    while((e = readdir(dp)))
    {
        char p[512];
        if(e->d_name[0] != '.' && snprintf(p, sizeof(p), "%s/%s", QR_STREAMS, e->d_name) < (int)sizeof(p))
            unlink(p);
    }
    closedir(dp);
}

/* Under g.lock: the open track's reads wait for the network only while no
   command waits. */
static void apply_interrupts(struct media* m)
{
    if(!m)
        return;
    if(g.interrupts > 0)
        media_interrupt(m);
    else
        media_resume(m);
}

static int tracks_count(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g.lock);
    int n = g.count;
    pthread_mutex_unlock(&g.lock);
    return n;
}

static int tracks_open(void* ctx, int i, int* fd, uint32_t* site)
{
    (void)ctx;
    pthread_mutex_lock(&g.lock);
    int rc = -1;
    char path[512], next[512] = "";
    *site = QR_ERR_UNKNOWN;
    if(i >= 0 && i < g.count && want_track(&g.queue[i], FETCH_PLAYING, path, sizeof(path)) == 0)
    {
        struct media* m;
        *site = QR_ERR_OPEN;
        if(media_open(&m, path) == 0)
        {
            /* A command that came before this open: no read waits for
               this track either. */
            apply_interrupts(m);
            g.open = g.queue[i];
            g.current = m;
            snprintf(g.current_path, sizeof(g.current_path), "%s", path);
            *fd = media_fd(m);
            rc = 0;
            /* The next track downloads behind this one. */
            if(i + 1 < g.count && want_track(&g.queue[i + 1], FETCH_NEXT, next, sizeof(next)) != 0)
                next[0] = 0;
        }
    }
    char old_next[512];
    snprintf(old_next, sizeof(old_next), "%s", g.next_path);
    snprintf(g.next_path, sizeof(g.next_path), "%s", next);
    release(old_next);
    pthread_mutex_unlock(&g.lock);
    return rc;
}

static void tracks_close(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g.lock);
    struct media* m = g.current;
    char path[512];
    snprintf(path, sizeof(path), "%s", g.current_path);
    g.current = NULL;
    g.current_path[0] = 0;
    g.open.id[0] = 0;
    release(path);
    pthread_mutex_unlock(&g.lock);
    media_close(m);
}

static void tracks_interrupt(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g.lock);
    g.interrupts++;
    apply_interrupts(g.current);
    pthread_mutex_unlock(&g.lock);
}

static void tracks_resume(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g.lock);
    g.interrupts--;
    apply_interrupts(g.current);
    pthread_mutex_unlock(&g.lock);
}

/* The track open, copied: id "" when none. */
static struct track open_track(void)
{
    pthread_mutex_lock(&g.lock);
    struct track t = g.open;
    pthread_mutex_unlock(&g.lock);
    return t;
}

static int64_t tracks_resume_at(void* ctx)
{
    (void)ctx;
    struct track t = open_track();
    int64_t ms = t.id[0] ? positions_get(t.id, t.surah) : 0;
    if(ms)
        trace("session: %s:%d goes on from %lld ms", t.id, t.surah, (long long)ms);
    return ms;
}

static void tracks_left_at(void* ctx, int64_t ms, int64_t duration_ms, int urgent)
{
    (void)ctx;
    struct track t = open_track();
    if(t.id[0])
        positions_note(t.id, t.surah, ms, duration_ms, urgent, clock_now_ms());
}

const struct player_tracks* session_tracks(void)
{
    g_tracks.count = tracks_count;
    g_tracks.open = tracks_open;
    g_tracks.close = tracks_close;
    g_tracks.interrupt = tracks_interrupt;
    g_tracks.resume = tracks_resume;
    g_tracks.resume_at = tracks_resume_at;
    g_tracks.left_at = tracks_left_at;
    return &g_tracks;
}

/* ------------------------------------------------------------------ */
/* The queue                                                           */

/* The queue from text, "id:surah" lines: its length. */
static int set_queue(const char* text)
{
    pthread_mutex_lock(&g.lock);
    g.count = 0;
    for(const char* line = text; line && *line && g.count < SESSION_QUEUE_MAX;)
    {
        const char* end = strchr(line, '\n');
        struct track t;
        if(session_parse_track(line, t.id, &t.surah) == 0 && t.surah >= 1)
            g.queue[g.count++] = t;
        line = end ? end + 1 : NULL;
    }
    g.queue_seq++;
    int n = g.count;
    pthread_mutex_unlock(&g.lock);
    return n;
}

int session_read_queue(void)
{
    size_t len;
    char* text = repos_read_file(QR_QUEUE, &len);
    int n = set_queue(text);
    free(text);
    return n;
}

int session_set_queue(const char* text)
{
    return set_queue(text);
}

int session_track_titles(int i, char* title, size_t tcap, char* artist, size_t acap, char* album, size_t bcap)
{
    pthread_mutex_lock(&g.lock);
    int rc = -1;
    if(i >= 0 && i < g.count)
    {
        const struct track* t = &g.queue[i];
        const struct surah* s = &surahs[t->surah];
        snprintf(title, tcap, "%d. %s - %s", t->surah, s->name, s->name_ar);
        const struct recitation* r = catalog_find(&g.catalog, t->id);
        snprintf(artist, acap, "%s", r ? r->reciter : t->id);
        if(r)
            snprintf(album, bcap, "%s, %s", r->riwaya, r->style);
        else
            album[0] = 0;
        rc = 0;
    }
    pthread_mutex_unlock(&g.lock);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Downloads                                                           */

/* Under g.lock. */
static void save_wanted(void)
{
    size_t cap = (size_t)g.nwanted * (QR_ID_MAX + 8) + 1, len = 0;
    char* text = malloc(cap);
    if(!text)
        return;
    text[0] = 0;
    for(int i = 0; i < g.nwanted; i++)
        len += (size_t)snprintf(text + len, cap - len, "%s:%d\n", g.wanted[i].id, g.wanted[i].surah);
    if(file_replace(QR_WANTED, text, len, 0644) != 0)
        trace("session: %s not saved (errno %d)", QR_WANTED, errno);
    free(text);
}

/* Under g.lock: asks for t as a download, kept in the list. 0, or -1
   when its recitation lacks it. The list keeps it even when the
   downloader has no room yet: write_downloads() asks again. */
static int add_wanted(const struct track* t)
{
    const struct recitation* r = catalog_find(&g.catalog, t->id);
    char path[512];
    if(!r || !recitation_has(r, t->surah) || session_track_path(t->id, t->surah, path, sizeof(path)) != 0)
        return -1;
    if(want_track(t, FETCH_DOWNLOAD, path, sizeof(path)) != 0)
        trace("session: %s waits for room in the downloader", path);
    struct stat st;
    if(stat(path, &st) == 0)
    {
        /* Copied there over FTP since the service started, maybe. */
        whole_add(t, (uint64_t)st.st_size);
        return 0;
    }
    if(wanted_index(path) >= 0)
        return 0;
    struct track* grown = realloc(g.wanted, (size_t)(g.nwanted + 1) * sizeof(*grown));
    if(!grown)
        return -1;
    g.wanted = grown;
    g.wanted[g.nwanted++] = *t;
    return 0;
}

/* Applies fn to each track of text, "id:surah" a line, or to every surah
   of the recitation for "id:0"; the list is saved once. */
static void each_track(const char* text, int (*fn)(const struct track*))
{
    int tracks = 0;
    pthread_mutex_lock(&g.lock);
    for(const char* line = text; line && *line;)
    {
        struct track t;
        if(session_parse_track(line, t.id, &t.surah) == 0)
        {
            const struct recitation* r = catalog_find(&g.catalog, t.id);
            tracks++;
            if(t.surah)
                fn(&t);
            else if(r)
                for(t.surah = 1; t.surah <= SURAH_COUNT; t.surah++)
                    if(recitation_has(r, t.surah))
                        fn(&t);
        }
        const char* nl = strchr(line, '\n');
        line = nl ? nl + 1 : NULL;
    }
    if(tracks)
    {
        save_wanted();
        g.downloads_seq++;
    }
    pthread_mutex_unlock(&g.lock);
}

void session_download(const char* track)
{
    each_track(track, add_wanted);
}

/* Under g.lock. */
static int remove_wanted(const struct track* t)
{
    for(int i = 0; i < g.nwanted; i++)
        if(!strcmp(g.wanted[i].id, t->id) && g.wanted[i].surah == t->surah)
        {
            g.wanted[i] = g.wanted[--g.nwanted];
            char path[512];
            if(session_track_path(t->id, t->surah, path, sizeof(path)) == 0)
                release(path);
            return 0;
        }
    return -1;
}

void session_cancel(const char* track)
{
    if(strcmp(track, "*") != 0)
    {
        each_track(track, remove_wanted);
        return;
    }
    /* Every download. */
    pthread_mutex_lock(&g.lock);
    while(g.nwanted)
    {
        struct track t = g.wanted[g.nwanted - 1];
        remove_wanted(&t);
    }
    save_wanted();
    g.downloads_seq++;
    pthread_mutex_unlock(&g.lock);
}

/* Writes QR_DOWNLOADS from the downloader's jobs and drops the wanted
   tracks now whole. Called after the downloader's notifications, from
   either worker: g.lock keeps the jobs' array and the file's order. */
static void write_downloads(void)
{
    struct fetch_progress* jobs = g_jobs;
    pthread_mutex_lock(&g.lock);
    int n = fetch_list(jobs, FETCH_MAX_JOBS);
    int dropped = 0;
    for(int i = 0; i < g.nwanted;)
    {
        char path[512];
        struct stat st;
        if(session_track_path(g.wanted[i].id, g.wanted[i].surah, path, sizeof(path)) == 0 && stat(path, &st) == 0)
        {
            whole_add(&g.wanted[i], (uint64_t)st.st_size);
            g.wanted[i] = g.wanted[--g.nwanted];
            dropped = 1;
        }
        else
            i++;
    }
    if(dropped)
    {
        save_wanted();
        /* Room in the downloader: the tracks waiting for it. */
        for(int i = 0; i < g.nwanted; i++)
        {
            char path[512];
            want_track(&g.wanted[i], FETCH_DOWNLOAD, path, sizeof(path));
        }
    }
    size_t cap = (size_t)n * 600 + 1, len = 0;
    char* text = malloc(cap);
    uint32_t busy = 0;
    if(text)
    {
        text[0] = 0;
        for(int i = 0; i < n; i++)
        {
            /* A download that plays is listed still. */
            if(jobs[i].priority != FETCH_DOWNLOAD && wanted_index(jobs[i].path) < 0)
                continue;
            busy += jobs[i].state != FETCH_FAILED;
            len += (size_t)snprintf(text + len, cap - len, "%s %u %llu %lld\n", jobs[i].path, jobs[i].state,
                                    (unsigned long long)jobs[i].held, (long long)jobs[i].size);
        }
        file_replace(QR_DOWNLOADS, text, len, 0644);
        free(text);
    }
    g.downloads_busy = busy;
    g.downloads_seq++;
    pthread_mutex_unlock(&g.lock);
}

/* The downloader's notifications, at most once a second while a file
   comes, and at each change of state. */
static void on_fetch(void)
{
    write_downloads();
    if(g.notify)
        g.notify();
}

/* ------------------------------------------------------------------ */
/* Catalog, start and stop                                             */

void session_catalog_changed(void)
{
    struct catalog c = {0};
    repos_load(&c, g.builtin, g.builtin_len);
    pthread_mutex_lock(&g.lock);
    catalog_free(&g.catalog);
    g.catalog = c;
    g.catalog_seq++;
    pthread_mutex_unlock(&g.lock);
    trace("session: %zu recitations", c.count);
    if(g.notify)
        g.notify();
}

int session_start(const char* builtin, size_t len, void (*notify)(void))
{
    g.builtin = builtin;
    g.builtin_len = len;
    g.notify = notify;
    session_catalog_changed();
    session_read_queue();
    clear_streams();
    pthread_mutex_lock(&g.lock);
    library_scan(found_whole, NULL);
    pthread_mutex_unlock(&g.lock);
    fetch_set_notify(on_fetch);
    if(fetch_start() != 0)
        return -1;
    /* The downloads asked for before go on. */
    size_t l;
    char* text = repos_read_file(QR_WANTED, &l);
    if(text)
        session_download(text);
    free(text);
    return 0;
}

void session_stop(void)
{
    fetch_stop();
    pthread_mutex_lock(&g.lock);
    catalog_free(&g.catalog);
    free(g.wanted);
    g.wanted = NULL;
    g.nwanted = 0;
    free(g.wholes);
    g.wholes = NULL;
    g.nwholes = g.wholes_cap = 0;
    pthread_mutex_unlock(&g.lock);
}

void session_status(struct qr_status* st)
{
    pthread_mutex_lock(&g.lock);
    st->queue_length = (uint32_t)g.count;
    st->queue_seq = g.queue_seq;
    st->catalog_seq = g.catalog_seq;
    st->downloads_seq = g.downloads_seq;
    st->downloads_busy = g.downloads_busy;
    int i = st->queue_index;
    if(i >= 0 && i < g.count)
    {
        snprintf(st->recitation, sizeof(st->recitation), "%s", g.queue[i].id);
        st->surah = (uint32_t)g.queue[i].surah;
    }
    else
    {
        st->recitation[0] = 0;
        st->surah = 0;
    }
    st->waiting = g.current && st->state == QR_STATE_PLAYING && media_wanted(g.current) >= 0;
    st->buffered = g.current ? media_segments(g.current) : 0;
    pthread_mutex_unlock(&g.lock);
}

/* ------------------------------------------------------------------ */
/* The remote control page's lists                                     */

int session_known(const char* id, int surah)
{
    pthread_mutex_lock(&g.lock);
    const struct recitation* r = catalog_find(&g.catalog, id);
    int known = r && (surah == 0 || (surah >= 1 && surah <= SURAH_COUNT && recitation_has(r, surah)));
    pthread_mutex_unlock(&g.lock);
    return known;
}

/* The file of the track at line deleted: 0, or -1. */
static int delete_track(const char* line)
{
    struct track t;
    char path[512];
    if(session_parse_track(line, t.id, &t.surah) != 0 || t.surah < 1 ||
       session_track_path(t.id, t.surah, path, sizeof(path)) != 0)
        return -1;
    if(unlink(path) != 0 && errno != ENOENT)
    {
        trace("session: %s not deleted (errno %d)", path, errno);
        return -1;
    }
    pthread_mutex_lock(&g.lock);
    for(int i = 0; i < g.nwholes; i++)
        if(g.wholes[i].t.surah == t.surah && !strcmp(g.wholes[i].t.id, t.id))
        {
            g.wholes[i] = g.wholes[--g.nwholes];
            g.wholes_seq++;
            break;
        }
    pthread_mutex_unlock(&g.lock);
    return 0;
}

int session_delete(const char* text)
{
    int deleted = 0, failed = 0;
    for(const char* line = text; line && *line;)
    {
        if(delete_track(line) == 0)
            deleted++;
        else
            failed++;
        const char* nl = strchr(line, '\n');
        line = nl ? nl + 1 : NULL;
    }
    if(deleted)
    {
        pthread_mutex_lock(&g.lock);
        g.downloads_seq++;
        pthread_mutex_unlock(&g.lock);
        if(g.notify)
            g.notify();
    }
    return failed || !deleted ? -1 : 0;
}

void session_seqs(uint32_t* catalog, uint32_t* downloads, uint32_t* wholes)
{
    pthread_mutex_lock(&g.lock);
    *catalog = g.catalog_seq;
    *downloads = g.downloads_seq;
    *wholes = g.wholes_seq;
    pthread_mutex_unlock(&g.lock);
}

void session_recitations_json(struct jbuf* b)
{
    pthread_mutex_lock(&g.lock);
    jb_raw(b, "[");
    for(size_t i = 0; i < g.catalog.count; i++)
    {
        const struct recitation* r = &g.catalog.list[i];
        jb_raw(b, i ? ",{\"id\":" : "{\"id\":");
        jb_str(b, r->id);
        jb_raw(b, ",\"reciter\":");
        jb_str(b, r->reciter);
        jb_raw(b, ",\"reciter_ar\":");
        jb_str(b, r->reciter_ar);
        jb_raw(b, ",\"riwaya\":");
        jb_str(b, r->riwaya);
        jb_raw(b, ",\"style\":");
        jb_str(b, r->style);
        /* Bit n - 1 of the bytes in turn: surah n is there. */
        static const char kHex[] = "0123456789abcdef";
        char bits[2 * sizeof(r->surahs) + 1];
        for(size_t k = 0; k < sizeof(r->surahs); k++)
        {
            bits[2 * k] = kHex[r->surahs[k] >> 4];
            bits[2 * k + 1] = kHex[r->surahs[k] & 15];
        }
        bits[sizeof(bits) - 1] = 0;
        jb_fmt(b, ",\"surahs\":\"%s\",\"mirrors\":%u}", bits, r->mirrors);
    }
    jb_raw(b, "]");
    pthread_mutex_unlock(&g.lock);
}

void session_files_json(struct jbuf* b)
{
    pthread_mutex_lock(&g.lock);
    jb_raw(b, "[");
    for(int i = 0; i < g.nwholes; i++)
    {
        jb_raw(b, i ? ",[" : "[");
        jb_str(b, g.wholes[i].t.id);
        jb_fmt(b, ",%d,%llu]", g.wholes[i].t.surah, (unsigned long long)g.wholes[i].size);
    }
    jb_raw(b, "]");
    pthread_mutex_unlock(&g.lock);
}

/* The track of a download's path, QR_DATA/<id>/NNN.mp3: 0, or -1. */
static int track_of_path(const char* path, struct track* t)
{
    size_t root = strlen(QR_DATA);
    if(strncmp(path, QR_DATA "/", root + 1) != 0)
        return -1;
    const char* id = path + root + 1;
    const char* slash = strchr(id, '/');
    if(!slash || (size_t)(slash - id) >= sizeof(t->id))
        return -1;
    memcpy(t->id, id, (size_t)(slash - id));
    t->id[slash - id] = 0;
    char* end;
    long n = strtol(slash + 1, &end, 10);
    if(strcmp(end, ".mp3") != 0 || n < 1 || n > SURAH_COUNT)
        return -1;
    t->surah = (int)n;
    return 0;
}

void session_jobs_json(struct jbuf* b)
{
    pthread_mutex_lock(&g.lock);
    int n = fetch_list(g_jobs, FETCH_MAX_JOBS), first = 1;
    jb_raw(b, "[");
    for(int i = 0; i < n; i++)
    {
        struct track t;
        /* The downloads, as QR_DOWNLOADS lists them (write_downloads()). */
        if((g_jobs[i].priority != FETCH_DOWNLOAD && wanted_index(g_jobs[i].path) < 0) ||
           track_of_path(g_jobs[i].path, &t) != 0)
            continue;
        jb_raw(b, first ? "[" : ",[");
        first = 0;
        jb_str(b, t.id);
        jb_fmt(b, ",%d,%u,%llu,%lld]", t.surah, g_jobs[i].state, (unsigned long long)g_jobs[i].held,
               (long long)g_jobs[i].size);
    }
    jb_raw(b, "]");
    pthread_mutex_unlock(&g.lock);
}
