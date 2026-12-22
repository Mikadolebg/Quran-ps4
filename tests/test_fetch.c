/* The downloader and the partial files, against a server on 127.0.0.1
   that serves byte ranges: a mirror failing or missing the file gives way
   to the next, a read far ahead is served first, a read reaching past the
   bytes held is served by one request rather than cut again and again, a
   download stopped midway goes on where it stopped, a file that differs on
   another mirror starts over, and a whole file has its own name and the
   server's bytes. */
#include <errno.h>
#include <fcntl.h>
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
#include "fetch.h"
#include "file.h"
#include "inet.h"
#include "media.h"
#include "net.h"

#define SIZE_A     1234567
#define SIZE_OTHER 1000000

static int g_port;
/* Shared with the server's threads. */
static int g_slow_us;        /* per 16 KB sent */
static long long g_served;   /* body bytes of /a */
static int g_requests_a;     /* requests for /a */
static int g_bad_hits;

#define LOAD(v)     __atomic_load_n(&(v), __ATOMIC_SEQ_CST)
#define STORE(v, x) __atomic_store_n(&(v), (x), __ATOMIC_SEQ_CST)
#define ADD(v, x)   __atomic_add_fetch(&(v), (x), __ATOMIC_SEQ_CST)

static uint8_t byte_of(int file, uint64_t i)
{
    return (uint8_t)(((i + (uint64_t)file * 7) * 2654435761u) >> 11);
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
    char head[256];
    int file = 0;
    long long size = 0;
    if(strstr(req, "GET /a/"))
    {
        size = SIZE_A, file = 1;
        ADD(g_requests_a, 1);
    }
    else if(strstr(req, "GET /other/"))
        size = SIZE_OTHER, file = 2;
    else if(strstr(req, "GET /bad/"))
    {
        ADD(g_bad_hits, 1);
        net_send_all(fd, "HTTP/1.1 500 Oops\r\nContent-Length: 0\r\n\r\n", 40);
    }
    else
        net_send_all(fd, "HTTP/1.1 404 No\r\nContent-Length: 0\r\n\r\n", 38);
    if(size)
    {
        long long a = 0, b = size - 1;
        const char* r = strstr(req, "\r\nRange: bytes=");
        if(r)
        {
            sscanf(r + 15, "%lld-%lld", &a, &b);
            if(b >= size)
                b = size - 1;
        }
        if(a >= size)
        {
            int len = snprintf(head, sizeof(head), "HTTP/1.1 416 Range\r\nContent-Range: bytes */%lld\r\n\r\n", size);
            net_send_all(fd, head, (size_t)len);
            close(fd);
            return NULL;
        }
        int len = snprintf(head, sizeof(head),
                           "HTTP/1.1 206 Partial\r\nContent-Range: bytes %lld-%lld/%lld\r\nContent-Length: %lld\r\nETag: \"%d\"\r\n\r\n",
                           a, b, size, b - a + 1, file);
        net_send_all(fd, head, (size_t)len);
        uint8_t buf[16384];
        for(long long at = a; at <= b;)
        {
            size_t k = 0;
            for(; k < sizeof(buf) && at <= b; k++, at++)
                buf[k] = byte_of(file, (uint64_t)at);
            if(net_send_all(fd, buf, k) != 0)
                break;
            if(file == 1)
                ADD(g_served, (long long)k);
            if(LOAD(g_slow_us))
                usleep((useconds_t)LOAD(g_slow_us));
        }
    }
    close(fd);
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
        pthread_t th;
        pthread_create(&th, NULL, serve, (void*)(intptr_t)fd);
        pthread_detach(th);
    }
}

static int g_notified;
static void on_notify(void)
{
    __atomic_add_fetch(&g_notified, 1, __ATOMIC_RELAXED);
}

/* Waits until path is whole on disk, ms at most: 1 when it is. */
static int wait_whole(const char* path, int ms)
{
    struct stat st;
    for(long long end = clock_now_ms() + ms; clock_now_ms() < end; usleep(20000))
        if(stat(path, &st) == 0)
            return 1;
    return 0;
}

static int file_is(const char* path, int file, long long size)
{
    int fd = open(path, O_RDONLY);
    if(fd < 0)
        return 0;
    static uint8_t buf[SIZE_A];
    size_t n = (size_t)read(fd, buf, sizeof(buf));
    close(fd);
    if((long long)n != size)
        return 0;
    for(size_t i = 0; i < n; i++)
        if(buf[i] != byte_of(file, i))
            return 0;
    return 1;
}

static int state_of(const char* path)
{
    struct fetch_progress p[8];
    int n = fetch_list(p, 8);
    for(int i = 0; i < n; i++)
        if(!strcmp(p[i].path, path))
            return p[i].state;
    return -1;
}

static void url(char* out, const char* dir)
{
    sprintf(out, "http://127.0.0.1:%d/%s/001.mp3", g_port, dir);
}

struct far_read
{
    const char* path;
    uint8_t got[16];
    int rc;
    long long took;
};

static void* read_far(void* arg)
{
    struct far_read* f = arg;
    struct media* m;
    if(media_open(&m, f->path) != 0)
        return NULL;
    long long t0 = clock_now_ms();
    f->rc = (int)file_pread(media_fd(m), f->got, sizeof(f->got), SIZE_A - 100);
    f->took = clock_now_ms() - t0;
    media_close(m);
    return NULL;
}

/* The player's first reads of a stream, as the console's log showed them:
   the head, the tail (for a tag), then a frame window from inside the
   first block into the second, which is not there yet. */
struct head_reads
{
    const char* path;
    int ok;
    long long took;    /* the last read */
    int requests;      /* asked for meanwhile */
};

static void* read_head(void* arg)
{
    struct head_reads* h = arg;
    struct media* m;
    if(media_open(&m, h->path) != 0)
        return NULL;
    int fd = media_fd(m);
    static uint8_t buf[71790];
    int ok = file_pread(fd, buf, 12, 0) == 12 && file_pread(fd, buf, 3, SIZE_A - 128) == 3;
    int before = LOAD(g_requests_a);
    long long t0 = clock_now_ms();
    ok = ok && file_pread(fd, buf, sizeof(buf), 6889) == sizeof(buf);
    h->took = clock_now_ms() - t0;
    h->requests = LOAD(g_requests_a) - before;
    for(size_t i = 0; ok && i < sizeof(buf); i++)
        ok = buf[i] == byte_of(1, 6889 + (uint64_t)i);
    h->ok = ok;
    media_close(m);
    return NULL;
}

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    signal(SIGPIPE, SIG_IGN);
    int listener = inet_listen(0, 16);
    struct inet_addr4 a;
    socklen_t al = sizeof(a);
    getsockname(listener, (struct sockaddr*)&a, &al);
    g_port = inet_order16(a.sin_port);
    pthread_t srv;
    pthread_create(&srv, NULL, server_main, (void*)(intptr_t)listener);
    char dir[64], path[128], u_a[128], u_bad[128], u_missing[128], u_other[128];
    snprintf(dir, sizeof(dir), "/tmp/quran_fetch_%d", (int)getpid());
    mkdir(dir, 0755);
    url(u_a, "a");
    url(u_bad, "bad");
    url(u_missing, "missing");
    url(u_other, "other");
    fetch_set_notify(on_notify);
    CHECK_EQ_INT(fetch_start(), 0);

    /* A failing mirror, tried MIRROR_TRIES times, then the next one. */
    snprintf(path, sizeof(path), "%s/1.mp3", dir);
    const char* mirrors1[] = {u_bad, u_a};
    CHECK_EQ_INT(fetch_want(path, mirrors1, 2, FETCH_DOWNLOAD), 0);
    CHECK(wait_whole(path, 10000));
    CHECK(file_is(path, 1, SIZE_A));
    CHECK_EQ_INT(LOAD(g_bad_hits), 3);
    char extra[160];
    snprintf(extra, sizeof(extra), "%s.part", path);
    CHECK(access(extra, F_OK) != 0);
    snprintf(extra, sizeof(extra), "%s.map", path);
    CHECK(access(extra, F_OK) != 0);
    CHECK(LOAD(g_notified) > 0);
    CHECK_EQ_INT(state_of(path), -1); /* done: no longer listed */

    /* A mirror without the file gives way at once. */
    snprintf(path, sizeof(path), "%s/2.mp3", dir);
    const char* mirrors2[] = {u_missing, u_a};
    CHECK_EQ_INT(fetch_want(path, mirrors2, 2, FETCH_DOWNLOAD), 0);
    CHECK(wait_whole(path, 10000));
    CHECK(file_is(path, 1, SIZE_A));

    /* Every mirror failing: listed as failed, and a read fails at once. */
    snprintf(path, sizeof(path), "%s/3.mp3", dir);
    const char* mirrors3[] = {u_missing};
    CHECK_EQ_INT(fetch_want(path, mirrors3, 1, FETCH_DOWNLOAD), 0);
    for(long long end = clock_now_ms() + 5000; state_of(path) != FETCH_FAILED && clock_now_ms() < end;)
        usleep(20000);
    CHECK_EQ_INT(state_of(path), FETCH_FAILED);
    struct far_read f3 = {path, {0}, -1, 0};
    read_far(&f3);
    CHECK(f3.rc == 0 && f3.took < 500);
    fetch_forget(path);

    /* A read far ahead of a slow download is served first. */
    STORE(g_slow_us, 20000); /* 16 KB every 20 ms: 1.5 s for the file */
    snprintf(path, sizeof(path), "%s/4.mp3", dir);
    const char* mirrors4[] = {u_a};
    CHECK_EQ_INT(fetch_want(path, mirrors4, 1, FETCH_PLAYING), 0);
    usleep(300000);
    struct far_read f4 = {path, {0}, -1, 0};
    pthread_t rd;
    pthread_create(&rd, NULL, read_far, &f4);
    pthread_join(rd, NULL);
    CHECK_EQ_INT(f4.rc, 16);
    int same = 1;
    for(int i = 0; i < 16; i++)
        same &= f4.got[i] == byte_of(1, SIZE_A - 100 + (uint64_t)i);
    CHECK(same);
    CHECK(f4.took < 3000);

    /* A read from inside the first block into the second, after a read of
       the tail cut the first request: it waits where its bytes begin to
       lack, so the request bringing them goes on rather than being cut
       for it, with a new connection, again and again (the console waited
       tens of seconds before a stream began). */
    char path6[128];
    snprintf(path6, sizeof(path6), "%s/6.mp3", dir);
    CHECK_EQ_INT(fetch_want(path6, mirrors4, 1, FETCH_PLAYING), 0);
    struct head_reads h6 = {path6, 0, -1, 0};
    pthread_create(&rd, NULL, read_head, &h6);
    pthread_join(rd, NULL);
    CHECK(h6.ok);
    CHECK(h6.took >= 0 && h6.took < 3000);
    CHECK(h6.requests <= 3);
    fetch_forget(path6);

    /* Stopped midway: the partial file and its map stay, and the download
       goes on from there. */
    fetch_forget(path);
    usleep(200000);
    snprintf(extra, sizeof(extra), "%s.map", path);
    CHECK(access(extra, F_OK) == 0);
    STORE(g_slow_us, 0);
    long long before = LOAD(g_served);
    CHECK_EQ_INT(fetch_want(path, mirrors4, 1, FETCH_DOWNLOAD), 0);
    CHECK(wait_whole(path, 10000));
    CHECK(file_is(path, 1, SIZE_A));
    CHECK(LOAD(g_served) - before < SIZE_A);

    /* Begun from one mirror, the file differs on the only one left: it
       starts over from that one. */
    STORE(g_slow_us, 20000);
    snprintf(path, sizeof(path), "%s/5.mp3", dir);
    CHECK_EQ_INT(fetch_want(path, mirrors4, 1, FETCH_DOWNLOAD), 0);
    usleep(300000);
    fetch_forget(path);
    usleep(200000);
    STORE(g_slow_us, 0);
    const char* mirrors5[] = {u_other};
    CHECK_EQ_INT(fetch_want(path, mirrors5, 1, FETCH_DOWNLOAD), 0);
    CHECK(wait_whole(path, 10000));
    CHECK(file_is(path, 2, SIZE_OTHER));

    fetch_stop();
    shutdown(listener, SHUT_RDWR);
    pthread_join(srv, NULL);
    close(listener);
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    CHECK(system(cmd) == 0);
    return check_report("test_fetch");
}
