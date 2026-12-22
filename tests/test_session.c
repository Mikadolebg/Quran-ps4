/* The service's queue and downloads (daemon/session.c), against a server on
   127.0.0.1 whose /a/ files come at once and whose /stall/ files send their
   first block and then nothing: tracks parsed and placed, the queue file
   read, a whole file played without the network, downloads asked for, kept
   in QR_WANTED across a restart and listed in QR_DOWNLOADS, the status and
   the quick menu's titles, the catalog read again. Then the player's
   interrupts (daemon/player.h): a command that came while no track was
   open, or two queued commands, keep the next track's reads from waiting
   for a server that stalls; reads wait again once each interrupt() has its
   resume(), whichever track is open by then, and a resume() that overtook
   its interrupt() leaves them waiting. And what the remote control page
   reads of the service: the files whole on disk followed without reading
   the folders again, a file deleted, the recitations and the downloads as
   JSON, a queue from text; and the favourites, which only the service
   writes (daemon/favourites.h).

   Every file is below QR_ROOT: build every source with
   -DQR_ROOT='"/tmp/qr_session_test"'. */
#ifndef QR_ROOT
#error "build with -DQR_ROOT='\"/tmp/qr_session_test\"'"
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "clock.h"
#include "favourites.h"
#include "fetch.h"
#include "file.h"
#include "inet.h"
#include "jbuf.h"
#include "media.h"
#include "net.h"
#include "paths.h"
#include "repos.h"
#include "session.h"
#include "surah.h"

#define SIZE_A     300000  /* the files of /a/ */
#define SIZE_STALL 1000000 /* the files of /stall/, */
#define STALL_SENT MEDIA_BLOCK /* of which only the first block ever comes */
#define PROMPT_MS  1000    /* a read that fails at once ends within this */
#define BLOCKED_MS 300     /* a read that waits still waits after this */
#define WAIT_MS    10000   /* for a download or a file to come */
#define WHOLE_SIZE 5000    /* the file put whole in QR_DATA */
#define WHOLE_SEED 77

#define LOAD(v)     __atomic_load_n(&(v), __ATOMIC_SEQ_CST)
#define STORE(v, x) __atomic_store_n(&(v), (x), __ATOMIC_SEQ_CST)
#define ADD(v, x)   __atomic_add_fetch(&(v), (x), __ATOMIC_SEQ_CST)

/* Polls until cond holds, WAIT_MS at most. */
#define WAIT_UNTIL(cond)                                                                      \
    for(long long wait_end = clock_now_ms() + WAIT_MS; !(cond) && clock_now_ms() < wait_end;) \
        usleep(10000)

static int g_port;
/* Shared with the server's threads. */
static int g_quit;
static int g_live;                          /* server threads running */
static int g_stall_hits[SURAH_COUNT + 1];   /* requests of /stall/ that reached the stall */
static int g_notified;

static const struct player_tracks* g_tracks;

static uint8_t byte_of(int seed, uint64_t i)
{
    return (uint8_t)(((i + (uint64_t)seed * 7) * 2654435761u) >> 11);
}

/* ------------------------------------------------------------------ */
/* The server                                                          */

/* Until the peer closes fd, or the test ends. */
static void stall(int fd)
{
    while(!LOAD(g_quit))
    {
        struct pollfd p = {fd, POLLIN, 0};
        char c;
        if(poll(&p, 1, 20) > 0 && recv(fd, &c, 1, 0) <= 0)
            return;
    }
}

static void* serve(void* arg)
{
    int fd = (int)(intptr_t)arg;
    char req[4096];
    size_t n = 0;
    req[0] = 0;
    while(n + 1 < sizeof(req) && !strstr(req, "\r\n\r\n"))
    {
        ssize_t got = recv(fd, req + n, sizeof(req) - 1 - n, 0);
        if(got <= 0)
            break;
        n += (size_t)got;
        req[n] = 0;
    }
    char dir[16], head[256];
    int surah;
    if(sscanf(req, "GET /%15[a-z]/%3d.mp3", dir, &surah) != 2 || surah < 1 || surah > SURAH_COUNT ||
       (strcmp(dir, "a") != 0 && strcmp(dir, "stall") != 0))
    {
        net_send_all(fd, "HTTP/1.1 404 No\r\nContent-Length: 0\r\n\r\n", 38);
        close(fd);
        ADD(g_live, -1);
        return NULL;
    }
    int stalls = !strcmp(dir, "stall"), seed = stalls ? 100 + surah : surah;
    long long size = stalls ? SIZE_STALL : SIZE_A, a = 0, b = size - 1;
    const char* r = strstr(req, "\r\nRange: bytes=");
    if(r)
    {
        sscanf(r + 15, "%lld-%lld", &a, &b);
        if(b >= size)
            b = size - 1;
    }
    int len = snprintf(head, sizeof(head),
                       "HTTP/1.1 206 Partial\r\nContent-Range: bytes %lld-%lld/%lld\r\nContent-Length: %lld\r\n"
                       "ETag: \"%d\"\r\n\r\n",
                       a, b, size, b - a + 1, seed);
    net_send_all(fd, head, (size_t)len);
    long long last = stalls && b >= STALL_SENT ? STALL_SENT - 1 : b;
    uint8_t buf[16384];
    for(long long at = a; at <= last;)
    {
        size_t k = 0;
        for(; k < sizeof(buf) && at <= last; k++, at++)
            buf[k] = byte_of(seed, (uint64_t)at);
        if(net_send_all(fd, buf, k) != 0)
            break;
    }
    if(stalls)
    {
        ADD(g_stall_hits[surah], 1);
        stall(fd);
    }
    close(fd);
    ADD(g_live, -1);
    return NULL;
}

static void* server_main(void* arg)
{
    int listener = (int)(intptr_t)arg;
    for(;;)
    {
        int fd = accept(listener, NULL, NULL);
        if(fd < 0)
            return NULL;
        ADD(g_live, 1);
        pthread_t th;
        pthread_create(&th, NULL, serve, (void*)(intptr_t)fd);
        pthread_detach(th);
    }
}

/* ------------------------------------------------------------------ */
/* Files                                                               */

static void on_notify(void)
{
    ADD(g_notified, 1);
}

static int put_file(const char* path, const void* data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if(fd < 0)
        return -1;
    int rc = file_write_all(fd, data, len);
    close(fd);
    return rc;
}

static int put_text(const char* path, const char* text)
{
    return put_file(path, text, strlen(text));
}

/* 1 when path holds text exactly. */
static int text_is(const char* path, const char* text)
{
    size_t len;
    char* got = repos_read_file(path, &len);
    int same = got && !strcmp(got, text);
    free(got);
    return same;
}

/* 1 when path is whole on disk with the bytes of /a/ for seed. */
static int whole_is(const char* path, int seed)
{
    static uint8_t buf[SIZE_A + 1];
    int fd = open(path, O_RDONLY);
    if(fd < 0)
        return 0;
    size_t n = file_pread(fd, buf, sizeof(buf), 0);
    close(fd);
    if(n != SIZE_A)
        return 0;
    for(size_t i = 0; i < n; i++)
        if(buf[i] != byte_of(seed, i))
            return 0;
    return 1;
}

/* QR_DOWNLOADS's lines and the status's busy downloads are these. */
static int downloads_are(int lines, int busy)
{
    struct qr_status st;
    memset(&st, 0, sizeof(st));
    session_status(&st);
    size_t len;
    char* text = repos_read_file(QR_DOWNLOADS, &len);
    int n = 0;
    for(char* c = text; c && *c; c++)
        n += *c == '\n';
    free(text);
    return text && n == lines && st.downloads_busy == (uint32_t)busy;
}

/* QR_DOWNLOADS lists path in state. */
static int downloads_list(const char* path, int state)
{
    char line[600];
    snprintf(line, sizeof(line), "%s %d ", path, state);
    size_t len;
    char* text = repos_read_file(QR_DOWNLOADS, &len);
    char* at = text ? strstr(text, line) : NULL;
    int found = at && (at == text || at[-1] == '\n');
    free(text);
    return found;
}

/* The downloader holds at least n bytes of path, its size known. */
static int held(const char* path, uint64_t n)
{
    static struct fetch_progress jobs[FETCH_MAX_JOBS];
    int count = fetch_list(jobs, FETCH_MAX_JOBS);
    for(int i = 0; i < count; i++)
        if(!strcmp(jobs[i].path, path))
            return jobs[i].size == SIZE_STALL && jobs[i].held >= n;
    return 0;
}

static struct qr_status status_of(int index, uint32_t state)
{
    struct qr_status st;
    memset(&st, 0, sizeof(st));
    st.queue_index = index;
    st.state = state;
    session_status(&st);
    return st;
}

static void track(char* out, const char* id, int surah)
{
    session_track_path(id, surah, out, 512);
}

/* The file a surah streams into, played without being downloaded. */
static void stream(char* out, const char* id, int surah)
{
    session_stream_path(id, surah, out, 512);
}

/* No file of path is left: neither whole, nor its .part and .map. */
static int gone(const char* path)
{
    char p[520];
    int left = access(path, F_OK) == 0;
    snprintf(p, sizeof(p), "%s.part", path);
    left |= access(p, F_OK) == 0;
    snprintf(p, sizeof(p), "%s.map", path);
    left |= access(p, F_OK) == 0;
    return !left;
}

/* What fn writes: 1 when it is want, begins with it, or has it. */
static int json_is(void (*fn)(struct jbuf*), const char* want)
{
    struct jbuf b = {0};
    fn(&b);
    int same = b.p && !b.failed && !strcmp(b.p, want);
    if(!same)
        fprintf(stderr, "JSON: %s\n", b.p ? b.p : "(none)");
    free(b.p);
    return same;
}

static int json_starts(void (*fn)(struct jbuf*), const char* want)
{
    struct jbuf b = {0};
    fn(&b);
    int same = b.p && !b.failed && !strncmp(b.p, want, strlen(want));
    free(b.p);
    return same;
}

static int json_has(void (*fn)(struct jbuf*), const char* want)
{
    struct jbuf b = {0};
    fn(&b);
    int same = b.p && !b.failed && strstr(b.p, want) != NULL;
    free(b.p);
    return same;
}

/* ------------------------------------------------------------------ */
/* Reads of the open track, from another thread                        */

struct reader
{
    pthread_t thread;
    int fd;
    uint64_t at;
    uint8_t got[16];
    size_t n;
    int err;
    int done;
};

static void* reader_main(void* arg)
{
    struct reader* r = arg;
    errno = 0;
    r->n = file_pread(r->fd, r->got, sizeof(r->got), r->at);
    r->err = errno;
    STORE(r->done, 1);
    return NULL;
}

static void reader_start(struct reader* r, int fd, uint64_t at)
{
    memset(r, 0, sizeof(*r));
    r->fd = fd;
    r->at = at;
    pthread_create(&r->thread, NULL, reader_main, r);
}

/* 1 when the read ended within ms. */
static int reader_ends(struct reader* r, int ms)
{
    for(long long end = clock_now_ms() + ms; !LOAD(r->done) && clock_now_ms() < end;)
        usleep(5000);
    return LOAD(r->done);
}

/* A read at `at` fails at once (EIO). One that waits instead is let go by
   one more interrupt(), and its resume(), so that the count stays. */
static int read_fails_at_once(int fd, uint64_t at)
{
    struct reader r;
    reader_start(&r, fd, at);
    int prompt = reader_ends(&r, PROMPT_MS);
    if(!prompt)
        g_tracks->interrupt(g_tracks->ctx);
    pthread_join(r.thread, NULL);
    if(!prompt)
        g_tracks->resume(g_tracks->ctx);
    return prompt && r.n == 0 && r.err == EIO;
}

/* A read at `at` still waits after BLOCKED_MS, then one more interrupt()
   ends it at once (EIO); its resume() follows. */
static int read_waits(int fd, uint64_t at)
{
    struct reader r;
    reader_start(&r, fd, at);
    int waited = !reader_ends(&r, BLOCKED_MS);
    g_tracks->interrupt(g_tracks->ctx);
    int released = reader_ends(&r, PROMPT_MS);
    pthread_join(r.thread, NULL);
    g_tracks->resume(g_tracks->ctx);
    return waited && released && r.n == 0 && r.err == EIO;
}

/* ------------------------------------------------------------------ */
/* Tests                                                               */

static void test_parse(void)
{
    char id[QR_ID_MAX];
    int s = -1;
    CHECK_EQ_INT(session_parse_track("test-a:7", id, &s), 0);
    CHECK(!strcmp(id, "test-a") && s == 7);
    CHECK_EQ_INT(session_parse_track("a1-b:114\r\n", id, &s), 0);
    CHECK(!strcmp(id, "a1-b") && s == 114);
    CHECK_EQ_INT(session_parse_track("x:0", id, &s), 0);
    CHECK_EQ_INT(s, 0);
    CHECK_EQ_INT(session_parse_track("x:3 more", id, &s), 0);
    CHECK_EQ_INT(s, 3);
    const char* bad[] = {"", "x", ":1", "x:", "x:115", "x:-1", "x:1x", "x:1:2", "X:1", "a_b:1", "a b:1", "x\n:1"};
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        int rc = session_parse_track(bad[i], id, &s);
        if(rc != -1)
            fprintf(stderr, "taken: \"%s\"\n", bad[i]);
        CHECK_EQ_INT(rc, -1);
    }
    /* The longest id that fits, and one more character. */
    char text[QR_ID_MAX + 8];
    memset(text, 'a', QR_ID_MAX - 1);
    strcpy(text + QR_ID_MAX - 1, ":1");
    CHECK_EQ_INT(session_parse_track(text, id, &s), 0);
    CHECK_EQ_INT(strlen(id), QR_ID_MAX - 1);
    memset(text, 'a', QR_ID_MAX);
    strcpy(text + QR_ID_MAX, ":1");
    CHECK_EQ_INT(session_parse_track(text, id, &s), -1);

    char p[128];
    CHECK_EQ_INT(session_track_path("test-a", 7, p, sizeof(p)), 0);
    CHECK(!strcmp(p, QR_DATA "/test-a/007.mp3"));
    CHECK_EQ_INT(session_track_path("test-a", 114, p, sizeof(p)), 0);
    CHECK(!strcmp(p, QR_DATA "/test-a/114.mp3"));
    size_t n = strlen(p);
    CHECK_EQ_INT(session_track_path("test-a", 114, p, n + 1), 0);
    CHECK_EQ_INT(session_track_path("test-a", 114, p, n), -1);
}

/* The downloads asked for before a restart go on, and leave QR_WANTED
   once whole. */
static void test_restart(void)
{
    char a3[512];
    track(a3, "test-a", 3);
    WAIT_UNTIL(whole_is(a3, 3));
    CHECK(whole_is(a3, 3));
    WAIT_UNTIL(text_is(QR_WANTED, "") && downloads_are(0, 0));
    CHECK(text_is(QR_WANTED, ""));
    CHECK(downloads_are(0, 0));
    CHECK(LOAD(g_notified) > 0);
}

static void test_downloads(void)
{
    char b1[512], b5[512], b9[512], a2[512];
    track(b1, "test-b", 1);
    track(b5, "test-b", 5);
    track(b9, "test-b", 9);
    track(a2, "test-a", 2);

    /* Unknown recitations, and text that is no track, are not asked for. */
    uint32_t seq = status_of(-1, QR_STATE_STOPPED).downloads_seq;
    session_download("nope:1");
    session_download("Bad:1");
    session_download("test-a:4"); /* test-a lacks surah 4 */
    CHECK(text_is(QR_WANTED, ""));
    CHECK(status_of(-1, QR_STATE_STOPPED).downloads_seq != seq);

    /* A download under way is listed, and counted as busy. */
    session_download("test-b:5");
    CHECK(text_is(QR_WANTED, "test-b:5\n"));
    WAIT_UNTIL(LOAD(g_stall_hits[5]) == 1);
    WAIT_UNTIL(downloads_list(b5, FETCH_ACTIVE) && downloads_are(1, 1));
    CHECK(downloads_list(b5, FETCH_ACTIVE));
    CHECK(downloads_are(1, 1));
    /* As the page reads it: [id, surah, state, held, size]. */
    char want[128];
    snprintf(want, sizeof(want), "[[\"test-b\",5,%d,", FETCH_ACTIVE);
    CHECK(json_starts(session_jobs_json, want));

    /* One that ends whole leaves both lists; the other stays. */
    session_download("test-a:2");
    CHECK(text_is(QR_WANTED, "test-b:5\ntest-a:2\n"));
    WAIT_UNTIL(whole_is(a2, 2));
    CHECK(whole_is(a2, 2));
    WAIT_UNTIL(text_is(QR_WANTED, "test-b:5\n") && downloads_are(1, 1));
    CHECK(text_is(QR_WANTED, "test-b:5\n"));
    CHECK(downloads_are(1, 1));
    CHECK(downloads_list(b5, FETCH_ACTIVE));

    /* "id:0": every surah of the recitation, each once. */
    session_download("test-b:0");
    CHECK(text_is(QR_WANTED, "test-b:5\ntest-b:1\ntest-b:9\n"));
    WAIT_UNTIL(LOAD(g_stall_hits[1]) == 1);
    session_cancel("test-b:1");
    CHECK(text_is(QR_WANTED, "test-b:5\ntest-b:9\n"));
    /* The worker it freed takes the last one. */
    WAIT_UNTIL(LOAD(g_stall_hits[9]) == 1);
    CHECK_EQ_INT(LOAD(g_stall_hits[9]), 1);
    session_cancel("test-b:0");
    CHECK(text_is(QR_WANTED, ""));
    WAIT_UNTIL(downloads_are(0, 0));
    CHECK(downloads_are(0, 0));
    /* A download cancelled loses what it got. */
    WAIT_UNTIL(gone(b1) && gone(b5) && gone(b9));
    CHECK(gone(b1) && gone(b5) && gone(b9));

    /* "*": every download at once. */
    session_download("test-b:0");
    CHECK(text_is(QR_WANTED, "test-b:1\ntest-b:5\ntest-b:9\n"));
    session_cancel("*");
    CHECK(text_is(QR_WANTED, ""));
    WAIT_UNTIL(downloads_are(0, 0) && gone(b1) && gone(b5) && gone(b9));
    CHECK(downloads_are(0, 0));
    CHECK(gone(b1) && gone(b5) && gone(b9));
}

/* The files whole on disk: found at the start in the folders named by a
   recitation id (not in another folder, nor a file of another name), and
   followed since as downloads end and files are deleted. What the
   catalog knows, the recitations as JSON, and a queue from text. */
static void test_lists(void)
{
    char a3[512];
    track(a3, "test-a", 3);
    uint32_t catalog, downloads, wholes;
    session_seqs(&catalog, &downloads, &wholes);
    CHECK(json_is(session_files_json, "[[\"test-a\",1,5000],[\"test-a\",3,300000]]"));
    CHECK(session_known("test-a", 2) && session_known("test-a", 0) && session_known("test-b", 9));
    CHECK(!session_known("test-a", 4) && !session_known("test-b", 2) && !session_known("nope", 0) &&
          !session_known("test-a", 115));

    static const char* const kBad[] = {"../x:1", "test-a:0", "test-a:115", "test-a", "Test-a:1", "test-a/../x:1"};
    for(size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); i++)
        CHECK_EQ_INT(session_delete(kBad[i]), -1);
    int notified = LOAD(g_notified);
    CHECK_EQ_INT(session_delete("test-a:3"), 0);
    CHECK(gone(a3));
    CHECK(LOAD(g_notified) > notified);
    uint32_t c2, d2, w2;
    session_seqs(&c2, &d2, &w2);
    CHECK(c2 == catalog && d2 != downloads && w2 != wholes);
    CHECK(json_is(session_files_json, "[[\"test-a\",1,5000]]"));
    /* Gone already: nothing to do. */
    CHECK_EQ_INT(session_delete("test-a:3"), 0);

    /* The recitations: their surahs in 15 bytes, bit n - 1 for surah n. */
    CHECK(json_has(session_recitations_json,
                   "{\"id\":\"test-a\",\"reciter\":\"Reciter A\",\"reciter_ar\":\"\",\"riwaya\":\"hafs\",\"style\":"
                   "\"murattal\",\"surahs\":\"070000000000000000000000000000\",\"mirrors\":1}"));
    CHECK(json_has(session_recitations_json, "\"id\":\"test-b\",\"reciter\":\"Reciter B\",\"reciter_ar\":\"\","
                                             "\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":"
                                             "\"110100000000000000000000000000\""));
    CHECK(json_starts(session_recitations_json, "[{\"id\":"));

    /* A queue from text, as the page sends it. */
    uint32_t seq = status_of(-1, QR_STATE_STOPPED).queue_seq;
    CHECK_EQ_INT(session_set_queue("test-b:5\ntest-a:2"), 2);
    struct qr_status st = status_of(1, QR_STATE_STOPPED);
    CHECK(st.queue_seq != seq && st.queue_length == 2 && !strcmp(st.recitation, "test-a") && st.surah == 2);
}

/* The favourites: read with their lines checked, changed one at a time,
   each change written at once in the files' format; a change that cannot
   be written is undone. */
static void test_favourites(void)
{
    CHECK_EQ_INT(put_text(QR_FAVOURITES, "test-a:2 100\nnot a line\nBad:1 5\ntest-a:2 200\ntest-b:9 300\r\n"), 0);
    CHECK_EQ_INT(put_text(QR_FAV_RECITERS, "test-b\n../x\ntest-b\ntest-a\n"), 0);
    favourites_load();
    uint32_t seq = favourites_seq();
    CHECK(json_is(favourites_json,
                  "{\"surahs\":[[\"test-a\",2,100],[\"test-b\",9,300]],\"reciters\":[\"test-b\",\"test-a\"]}"));
    CHECK_EQ_INT(favourites_set("test-a", 3, 1, 400), 1);
    CHECK(text_is(QR_FAVOURITES, "test-a:2 100\ntest-b:9 300\ntest-a:3 400\n"));
    CHECK(favourites_seq() != seq);
    seq = favourites_seq();
    CHECK_EQ_INT(favourites_set("test-a", 3, 1, 500), 0);
    CHECK_EQ_INT(favourites_set("test-a", 4, 0, 0), 0);
    CHECK_EQ_INT(favourites_seq(), seq);
    CHECK_EQ_INT(favourites_set("test-a", 2, 0, 0), 1);
    CHECK(text_is(QR_FAVOURITES, "test-b:9 300\ntest-a:3 400\n"));
    CHECK_EQ_INT(favourites_set("test-b", 0, 0, 0), 1);
    CHECK(text_is(QR_FAV_RECITERS, "test-a\n"));
    /* Whether the catalog knows it is the caller's to check. */
    CHECK_EQ_INT(favourites_set("gone-one", 0, 1, 0), 1);
    CHECK(text_is(QR_FAV_RECITERS, "test-a\ngone-one\n"));
    static const char* const kBad[] = {"../x", "Test", "", "a/b", "a.b"};
    for(size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); i++)
        CHECK_EQ_INT(favourites_set(kBad[i], 1, 1, 0), -1);
    CHECK_EQ_INT(favourites_set("test-a", 115, 1, 0), -1);
    CHECK_EQ_INT(favourites_set("test-a", -1, 1, 0), -1);

    /* The file cannot be replaced: nothing changes. */
    seq = favourites_seq();
    CHECK_EQ_INT(unlink(QR_FAV_RECITERS), 0);
    CHECK_EQ_INT(mkdir(QR_FAV_RECITERS, 0755), 0);
    CHECK_EQ_INT(favourites_set("test-b", 0, 1, 0), -1);
    CHECK_EQ_INT(favourites_set("test-a", 0, 0, 0), -1);
    CHECK_EQ_INT(favourites_seq(), seq);
    CHECK(json_is(favourites_json,
                  "{\"surahs\":[[\"test-b\",9,300],[\"test-a\",3,400]],\"reciters\":[\"test-a\",\"gone-one\"]}"));
    CHECK_EQ_INT(rmdir(QR_FAV_RECITERS), 0);
    CHECK_EQ_INT(unlink(QR_FAVOURITES), 0);
    CHECK_EQ_INT(mkdir(QR_FAVOURITES, 0755), 0);
    CHECK_EQ_INT(favourites_set("test-b", 9, 0, 0), -1);
    CHECK_EQ_INT(favourites_set("test-b", 1, 1, 0), -1);
    CHECK(json_is(favourites_json,
                  "{\"surahs\":[[\"test-b\",9,300],[\"test-a\",3,400]],\"reciters\":[\"test-a\",\"gone-one\"]}"));
    CHECK_EQ_INT(rmdir(QR_FAVOURITES), 0);

    /* The classic reciters, added after the user's own, each once. */
    CHECK_EQ_INT(put_text(QR_FAV_RECITERS, "test-a\nsaad-al-ghamdi-hafs-murattal\n"), 0);
    favourites_load();
    CHECK_EQ_INT(favourites_add_classics(), 7);
    CHECK(text_is(QR_FAV_RECITERS, "test-a\nsaad-al-ghamdi-hafs-murattal\nmishary-rashid-alafasy-hafs-murattal\n"
                                   "abdul-basit-abdul-samad-hafs-murattal\nmahmoud-khalil-al-husary-hafs-murattal\n"
                                   "mohamed-siddiq-al-minshawi-hafs-murattal\nabdul-rahman-al-sudais-hafs-murattal\n"
                                   "maher-al-muaiqly-hafs-murattal\nsaud-al-shuraim-hafs-murattal\n"));
    CHECK_EQ_INT(favourites_add_classics(), 0);
    CHECK_EQ_INT(unlink(QR_FAV_RECITERS), 0);
    favourites_free();
}

/* Lines that are no track, and surah 0, are left out of the queue. */
static const char kQueue[] = "test-a:1\r\n"
                             "not a track\n"
                             "test-stall:1\n"
                             "test-stall:2\n"
                             "test-a:0\n"
                             "late-one:4\n"
                             "Bad-Id:3\n"
                             "test-a:115\n"
                             "test-a:2";

static void test_queue(const char* late_repo)
{
    CHECK_EQ_INT(session_read_queue(), 5);
    CHECK_EQ_INT(g_tracks->count(g_tracks->ctx), 5);
    struct qr_status st = status_of(1, QR_STATE_PLAYING);
    CHECK_EQ_INT(st.queue_length, 5);
    CHECK(!strcmp(st.recitation, "test-stall"));
    CHECK_EQ_INT(st.surah, 1);
    CHECK_EQ_INT(st.waiting, 0);
    st = status_of(4, QR_STATE_STOPPED);
    CHECK(!strcmp(st.recitation, "test-a"));
    CHECK_EQ_INT(st.surah, 2);
    st = status_of(5, QR_STATE_STOPPED);
    CHECK(!strcmp(st.recitation, "") && st.surah == 0);
    st = status_of(-1, QR_STATE_STOPPED);
    CHECK(!strcmp(st.recitation, "") && st.surah == 0);

    char title[256], artist[128], album[128], want[256];
    CHECK_EQ_INT(session_track_titles(0, title, sizeof(title), artist, sizeof(artist), album, sizeof(album)), 0);
    snprintf(want, sizeof(want), "1. %s - %s", surahs[1].name, surahs[1].name_ar);
    CHECK(!strcmp(title, want));
    CHECK(!strcmp(artist, "Reciter A"));
    CHECK(!strcmp(album, "hafs, murattal"));
    CHECK_EQ_INT(session_track_titles(2, title, sizeof(title), artist, sizeof(artist), album, sizeof(album)), 0);
    CHECK(!strcmp(artist, "Reciter S") && !strcmp(album, "warsh, mujawwad"));
    CHECK_EQ_INT(session_track_titles(5, title, sizeof(title), artist, sizeof(artist), album, sizeof(album)), -1);
    CHECK_EQ_INT(session_track_titles(-1, title, sizeof(title), artist, sizeof(artist), album, sizeof(album)), -1);

    /* A recitation in no repository: named by its id, and not played. */
    CHECK_EQ_INT(session_track_titles(3, title, sizeof(title), artist, sizeof(artist), album, sizeof(album)), 0);
    snprintf(want, sizeof(want), "4. %s - %s", surahs[4].name, surahs[4].name_ar);
    CHECK(!strcmp(title, want));
    CHECK(!strcmp(artist, "late-one") && !strcmp(album, ""));
    int fd = -1;
    uint32_t site = 0;
    CHECK_EQ_INT(g_tracks->open(g_tracks->ctx, 3, &fd, &site), -1);
    CHECK_EQ_INT(site, QR_ERR_UNKNOWN);
    CHECK_EQ_INT(g_tracks->open(g_tracks->ctx, 5, &fd, &site), -1);
    CHECK_EQ_INT(g_tracks->open(g_tracks->ctx, -1, &fd, &site), -1);

    /* An online repository's copy brings it. */
    char copy[300];
    repos_copy_path(QR_DEFAULT_REPO, ".json", copy, sizeof(copy));
    CHECK_EQ_INT(put_text(copy, late_repo), 0);
    uint32_t seq = status_of(-1, QR_STATE_STOPPED).catalog_seq;
    int notified = LOAD(g_notified);
    session_catalog_changed();
    CHECK(status_of(-1, QR_STATE_STOPPED).catalog_seq != seq);
    CHECK(LOAD(g_notified) > notified);
    CHECK_EQ_INT(session_track_titles(3, title, sizeof(title), artist, sizeof(artist), album, sizeof(album)), 0);
    CHECK(!strcmp(artist, "Late Reciter") && !strcmp(album, "qalun, muallim"));
    /* The package's catalog still adds what the copy lacks. */
    CHECK_EQ_INT(session_track_titles(0, title, sizeof(title), artist, sizeof(artist), album, sizeof(album)), 0);
    CHECK(!strcmp(artist, "Reciter A"));
}

/* A file whole in QR_DATA plays without the network, interrupted or not. */
static void test_whole(void)
{
    char a1[512], part[520];
    track(a1, "test-a", 1);
    int fd = -1;
    uint32_t site = 0;
    CHECK_EQ_INT(g_tracks->open(g_tracks->ctx, 0, &fd, &site), 0);
    uint8_t got[16];
    int same = file_pread(fd, got, sizeof(got), 1000) == sizeof(got);
    for(int i = 0; i < 16; i++)
        same &= got[i] == byte_of(WHOLE_SEED, 1000 + (uint64_t)i);
    CHECK(same);
    CHECK_EQ_INT(file_pread(fd, got, sizeof(got), WHOLE_SIZE - 4), 4);
    g_tracks->interrupt(g_tracks->ctx);
    CHECK_EQ_INT(file_pread(fd, got, sizeof(got), 0), 16);
    g_tracks->resume(g_tracks->ctx);
    CHECK_EQ_INT(status_of(0, QR_STATE_PLAYING).waiting, 0);
    /* Whole: every 64th of it shows as held. */
    CHECK(status_of(0, QR_STATE_PLAYING).buffered == UINT64_MAX);
    snprintf(part, sizeof(part), "%s.part", a1);
    CHECK(access(part, F_OK) != 0);
    g_tracks->close(g_tracks->ctx);
}

static void test_interrupts(void)
{
    char s1[512], s2[512], d1[512];
    stream(s1, "test-stall", 1);
    stream(s2, "test-stall", 2);
    track(d1, "test-stall", 1);
    const uint64_t far = SIZE_STALL - 100;
    int fd = -1;
    uint32_t site = 0;

    /* 1. A command came while no track was open: the next track's reads
       do not wait for the network. Bytes held still read. */
    g_tracks->interrupt(g_tracks->ctx); /* 1 */
    CHECK_EQ_INT(g_tracks->open(g_tracks->ctx, 1, &fd, &site), 0);
    WAIT_UNTIL(held(s1, STALL_SENT));
    CHECK(held(s1, STALL_SENT));
    uint8_t got[16];
    int same = file_pread(fd, got, sizeof(got), 100) == sizeof(got);
    for(int i = 0; i < 16; i++)
        same &= got[i] == byte_of(101, 100 + (uint64_t)i);
    CHECK(same);
    CHECK(read_fails_at_once(fd, far));

    /* 2. Two commands queued, one taken: still interrupted. */
    g_tracks->interrupt(g_tracks->ctx); /* 2 */
    g_tracks->resume(g_tracks->ctx);    /* 1 */
    CHECK(read_fails_at_once(fd, far));
    /* Both taken: reads wait again, and the status says so while
       playing; a new command ends the wait at once. */
    g_tracks->resume(g_tracks->ctx); /* 0 */
    struct reader r;
    reader_start(&r, fd, far);
    CHECK(!reader_ends(&r, BLOCKED_MS));
    CHECK_EQ_INT(status_of(1, QR_STATE_PLAYING).waiting, 1);
    CHECK_EQ_INT(status_of(1, QR_STATE_PAUSED).waiting, 0);
    g_tracks->interrupt(g_tracks->ctx); /* 1 */
    CHECK(reader_ends(&r, PROMPT_MS));
    pthread_join(r.thread, NULL);
    CHECK(r.n == 0 && r.err == EIO);
    CHECK_EQ_INT(status_of(1, QR_STATE_PLAYING).waiting, 0);

    /* A surah not downloaded streams: nothing of it stays once it no
       longer plays, and nothing goes to QR_DATA. */
    CHECK(gone(d1));
    g_tracks->close(g_tracks->ctx);
    WAIT_UNTIL(gone(s1));
    CHECK(gone(s1));
    CHECK(access(QR_DATA "/test-stall", F_OK) != 0);

    /* The count goes on to the next track opened. */
    CHECK_EQ_INT(g_tracks->open(g_tracks->ctx, 2, &fd, &site), 0);
    WAIT_UNTIL(held(s2, STALL_SENT));
    CHECK(held(s2, STALL_SENT));
    CHECK(read_fails_at_once(fd, far));
    g_tracks->resume(g_tracks->ctx); /* 0 */
    CHECK(read_waits(fd, far));

    /* 3. A resume() that overtook its interrupt(): reads are not
       interrupted afterwards. */
    g_tracks->resume(g_tracks->ctx);    /* -1 */
    g_tracks->interrupt(g_tracks->ctx); /* 0 */
    CHECK(read_waits(fd, far));
    g_tracks->close(g_tracks->ctx);
    WAIT_UNTIL(gone(s2));
    CHECK(gone(s2));
}

/* The queue file read again, then gone. */
static void test_queue_again(void)
{
    uint32_t seq = status_of(-1, QR_STATE_STOPPED).queue_seq;
    CHECK_EQ_INT(put_text(QR_QUEUE, "test-a:2\n"), 0);
    CHECK_EQ_INT(session_read_queue(), 1);
    CHECK(status_of(-1, QR_STATE_STOPPED).queue_seq != seq);
    struct qr_status st = status_of(0, QR_STATE_STOPPED);
    CHECK(st.queue_length == 1 && !strcmp(st.recitation, "test-a") && st.surah == 2);
    /* Downloaded earlier: it plays whole. */
    int fd = -1;
    uint32_t site = 0;
    CHECK_EQ_INT(g_tracks->open(g_tracks->ctx, 0, &fd, &site), 0);
    uint8_t got[16];
    CHECK_EQ_INT(file_pread(fd, got, sizeof(got), SIZE_A - 16), 16);
    CHECK_EQ_INT(got[15], byte_of(2, SIZE_A - 1));
    g_tracks->close(g_tracks->ctx);
    unlink(QR_QUEUE);
    CHECK_EQ_INT(session_read_queue(), 0);
    CHECK_EQ_INT(g_tracks->count(g_tracks->ctx), 0);
    CHECK_EQ_INT(status_of(0, QR_STATE_STOPPED).queue_length, 0);
}

static int make_dirs(void)
{
    const char* dirs[] = {QR_ROOT, QR_ROOT "/user", QR_ROOT "/user/home", QR_HOME, QR_REPOS_DIR,
                          QR_ROOT "/data", QR_DATA, QR_DATA "/test-a", QR_STREAMS};
    for(size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        if(mkdir(dirs[i], 0755) != 0)
            return -1;
    return 0;
}

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    /* Every source must see the same QR_ROOT, below /tmp. */
    char probe[512], copy[300];
    session_track_path("x", 1, probe, sizeof(probe));
    repos_copy_path(QR_DEFAULT_REPO, ".json", copy, sizeof(copy));
    if(strncmp(QR_ROOT, "/tmp/", 5) != 0 || strcmp(probe, QR_DATA "/x/001.mp3") != 0 ||
       strncmp(copy, QR_REPOS_DIR "/", strlen(QR_REPOS_DIR) + 1) != 0)
    {
        fprintf(stderr, "test_session: build every source with -DQR_ROOT='\"/tmp/...\"'\n");
        return 1;
    }
    test_parse();

    signal(SIGPIPE, SIG_IGN);
    CHECK(system("rm -rf " QR_ROOT) == 0);
    if(make_dirs() != 0)
    {
        fprintf(stderr, "test_session: %s not made\n", QR_ROOT);
        return 1;
    }
    int listener = inet_listen(0, 16);
    struct inet_addr4 a;
    socklen_t al = sizeof(a);
    getsockname(listener, (struct sockaddr*)&a, &al);
    g_port = inet_order16(a.sin_port);
    pthread_t srv;
    pthread_create(&srv, NULL, server_main, (void*)(intptr_t)listener);

    static char catalog[2048], late_repo[512];
    snprintf(catalog, sizeof(catalog),
             "{\"format\":\"quran-repo/1\",\"recitations\":["
             "{\"id\":\"test-a\",\"reciter\":\"Reciter A\",\"riwaya\":\"hafs\",\"style\":\"murattal\","
             "\"surahs\":\"1-3\",\"urls\":[\"http://127.0.0.1:%d/a/{sss}.mp3\"]},"
             "{\"id\":\"test-stall\",\"reciter\":\"Reciter S\",\"riwaya\":\"warsh\",\"style\":\"mujawwad\","
             "\"surahs\":\"1-114\",\"urls\":[\"http://127.0.0.1:%d/stall/{sss}.mp3\"]},"
             "{\"id\":\"test-b\",\"reciter\":\"Reciter B\",\"riwaya\":\"hafs\",\"style\":\"murattal\","
             "\"surahs\":\"1,5,9\",\"urls\":[\"http://127.0.0.1:%d/stall/{s}.mp3\"]}]}",
             g_port, g_port, g_port);
    snprintf(late_repo, sizeof(late_repo),
             "{\"format\":\"quran-repo/1\",\"recitations\":["
             "{\"id\":\"late-one\",\"reciter\":\"Late Reciter\",\"riwaya\":\"qalun\",\"style\":\"muallim\","
             "\"surahs\":\"4\",\"urls\":[\"http://127.0.0.1:%d/a/{sss}.mp3\"]}]}",
             g_port);

    /* What a previous run left: the queue, a download asked for, and a
       file whole on disk. */
    CHECK_EQ_INT(put_text(QR_QUEUE, kQueue), 0);
    CHECK_EQ_INT(put_text(QR_WANTED, "test-a:3\nnot a track\n"), 0);
    static uint8_t whole[WHOLE_SIZE];
    for(size_t i = 0; i < sizeof(whole); i++)
        whole[i] = byte_of(WHOLE_SEED, i);
    char a1[512];
    track(a1, "test-a", 1);
    CHECK_EQ_INT(put_file(a1, whole, sizeof(whole)), 0);
    CHECK_EQ_INT(put_text(QR_STREAMS "/test-a-002.mp3.part", "left"), 0);
    /* Not whole files of a recitation: the page's list skips them. */
    CHECK_EQ_INT(mkdir(QR_DATA "/Not-an-id", 0755), 0);
    CHECK_EQ_INT(put_text(QR_DATA "/Not-an-id/002.mp3", "x"), 0);
    CHECK_EQ_INT(put_text(QR_DATA "/test-a/115.mp3", "x"), 0);
    CHECK_EQ_INT(put_text(QR_DATA "/test-a/02.mp3", "x"), 0);

    g_tracks = session_tracks();
    CHECK_EQ_INT(session_start(catalog, strlen(catalog), on_notify), 0);
    /* A stream a stop left behind is gone. */
    CHECK(access(QR_STREAMS "/test-a-002.mp3.part", F_OK) != 0);
    test_restart();
    test_lists();
    test_favourites();
    test_downloads();
    test_queue(late_repo);
    test_whole();
    test_interrupts();
    test_queue_again();
    session_stop();

    STORE(g_quit, 1);
    shutdown(listener, SHUT_RDWR);
    pthread_join(srv, NULL);
    close(listener);
    for(long long end = clock_now_ms() + WAIT_MS; LOAD(g_live) && clock_now_ms() < end;)
        usleep(10000);
    CHECK_EQ_INT(LOAD(g_live), 0);
    CHECK(system("rm -rf " QR_ROOT) == 0);
    return check_report("test_session");
}
