/* The network client: URLs, name queries and answers, then HTTP against a
   server on 127.0.0.1 that answers as each check scripts it (lengths,
   chunks, ranges, redirects, 304, errors, a long header, an answer cut
   short, a silent server, a request stopped from another thread), over
   TCP and over TLS with the server's certificate trusted or not. */
#include <mbedtls/base64.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "clock.h"
#include "conn.h"
#include "dns.h"
#include "http.h"
#include "inet.h"
#include "net.h"
#include "tls_server.h"

/* ------------------------------------------------------------------ */
/* URLs and name queries                                               */

static void test_urls(void)
{
    struct http_url u;
    CHECK_EQ_INT(http_parse_url("https://cdn.mp3quran.net/audio/afs/001.mp3", &u), 0);
    CHECK(u.tls == 1 && u.port == 443 && !strcmp(u.host, "cdn.mp3quran.net") && !strcmp(u.path, "/audio/afs/001.mp3"));
    CHECK_EQ_INT(http_parse_url("http://Example.ORG:8080?q=1#frag", &u), 0);
    CHECK(u.tls == 0 && u.port == 8080 && !strcmp(u.host, "Example.ORG") && !strcmp(u.path, "/?q=1"));
    CHECK_EQ_INT(http_parse_url("HTTPS://a.b", &u), 0);
    CHECK(!strcmp(u.path, "/"));
    CHECK_EQ_INT(http_parse_url("ftp://a.b/", &u), -1);
    CHECK_EQ_INT(http_parse_url("https://user@a.b/", &u), -1);
    CHECK_EQ_INT(http_parse_url("https://[::1]/", &u), -1);
    CHECK_EQ_INT(http_parse_url("https:///x", &u), -1);
    CHECK_EQ_INT(http_parse_url("https://a.b:0/", &u), -1);
    CHECK_EQ_INT(http_parse_url("https://a.b:70000/", &u), -1);
    CHECK_EQ_INT(http_parse_url("https://a.b/x y", &u), -1);
    CHECK_EQ_INT(http_parse_url("https://a.b/x\r\nHost: evil", &u), -1);

    char out[HTTP_MAX_URL];
    CHECK_EQ_INT(http_resolve("https://a.b/x/y.mp3", "https://c.d/z", out, sizeof(out)), 0);
    CHECK(!strcmp(out, "https://c.d/z"));
    CHECK_EQ_INT(http_resolve("https://a.b/x/y.mp3", "//c.d/z", out, sizeof(out)), 0);
    CHECK(!strcmp(out, "https://c.d/z"));
    CHECK_EQ_INT(http_resolve("https://a.b/x/y.mp3", "/z?k=v", out, sizeof(out)), 0);
    CHECK(!strcmp(out, "https://a.b:443/z?k=v"));
    CHECK_EQ_INT(http_resolve("http://a.b:81/x/y.mp3?q", "z.mp3", out, sizeof(out)), 0);
    CHECK(!strcmp(out, "http://a.b:81/x/z.mp3"));
    CHECK_EQ_INT(http_resolve("https://a.b/", "javascript:alert(1)", out, sizeof(out)), -1);
}

/* An answer to query id for name: a CNAME, then an A record whose name is
   a pointer to the question. */
static size_t make_answer(uint8_t* m, uint16_t id, const char* name, uint32_t ip)
{
    size_t n = dns_query(m, 512, name, id);
    m[2] = 0x81;
    m[3] = 0x80;
    m[7] = 2; /* two answers */
    static const uint8_t cname[] = {0xc0, 0x0c, 0, 5, 0, 1, 0, 0, 0, 60, 0, 4, 1, 'x', 0xc0, 0x0c};
    memcpy(m + n, cname, sizeof(cname));
    n += sizeof(cname);
    const uint8_t a[] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, ip >> 24, ip >> 16 & 0xff, ip >> 8 & 0xff, ip & 0xff};
    memcpy(m + n, a, sizeof(a));
    return n + sizeof(a);
}

static void test_dns(void)
{
    uint8_t m[512];
    size_t n = dns_query(m, sizeof(m), "cdn.mp3quran.net", 0x1234);
    static const uint8_t expect[] = {0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 3, 'c', 'd', 'n', 8, 'm', 'p', '3', 'q',
                                     'u', 'r', 'a', 'n', 3, 'n', 'e', 't', 0, 0, 1, 0, 1};
    CHECK(n == sizeof(expect) && !memcmp(m, expect, n));
    CHECK_EQ_INT(dns_query(m, sizeof(m), "a..b", 1), 0);
    CHECK_EQ_INT(dns_query(m, sizeof(m), "", 1), 0);
    char long_label[80];
    memset(long_label, 'a', 64);
    strcpy(long_label + 64, ".com");
    CHECK_EQ_INT(dns_query(m, sizeof(m), long_label, 1), 0);
    CHECK(dns_query(m, sizeof(m), "trailing.dot.", 1) > 0);

    uint32_t ip = 0;
    n = make_answer(m, 0xbeef, "everyayah.com", 0x68150a0b);
    CHECK_EQ_INT(dns_answer(m, n, 0xbeef, &ip), 0);
    CHECK_EQ_INT(ip, 0x68150a0b);
    CHECK_EQ_INT(dns_answer(m, n, 0xbeee, &ip), -1); /* another query's */
    for(size_t cut = 0; cut < n; cut++)
        CHECK(dns_answer(m, cut, 0xbeef, &ip) == -1);
    m[3] = 0x83; /* NXDOMAIN */
    CHECK_EQ_INT(dns_answer(m, n, 0xbeef, &ip), -1);
    m[3] = 0x80;
    m[2] |= 0x02; /* truncated */
    CHECK_EQ_INT(dns_answer(m, n, 0xbeef, &ip), -1);
    m[2] = 0x01; /* not a response */
    CHECK_EQ_INT(dns_answer(m, n, 0xbeef, &ip), -1);

    CHECK_EQ_INT(dns_resolve("10.1.2.3", &ip, 1000), 0);
    CHECK_EQ_INT(ip, 0x0a010203);
    CHECK_EQ_INT(dns_resolve("localhost", &ip, 1000), 0);
    CHECK_EQ_INT(ip, 0x7f000001);
}

/* ------------------------------------------------------------------ */
/* A scripted server                                                   */

enum script
{
    S_LENGTH,
    S_CHUNKED,
    S_RANGE,
    S_REDIRECT,
    S_LOOP,
    S_NOT_MODIFIED,
    S_NOT_FOUND,
    S_LONG_HEADER,
    S_CUT_SHORT,
    S_SILENT,
    S_BIG
};

#define BIG_BYTES (3 * 1024 * 1024 + 17)

static struct
{
    int listener;
    int port;
    struct tls* tls; /* NULL: plain TCP; under g_srv_lock */
    int busy;        /* a connection is served, with the tls it began with; under g_srv_lock */
    enum script script;
    char request[4096]; /* the last request's head */
    int requests;
} g_srv;
static pthread_mutex_t g_srv_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_srv_idle = PTHREAD_COND_INITIALIZER;

/* The server's certificate for the next connections; returns once the one
   being served, if any, has ended, so that the former can be freed. */
static void serve_with(struct tls* tls)
{
    pthread_mutex_lock(&g_srv_lock);
    while(g_srv.busy)
        pthread_cond_wait(&g_srv_idle, &g_srv_lock);
    g_srv.tls = tls;
    pthread_mutex_unlock(&g_srv_lock);
}

static int srv_write(struct tls_conn* t, int fd, const void* p, size_t n)
{
    if(t)
        return tls_write(t, p, n);
    return net_send_all(fd, p, n);
}

static int big_byte(size_t i)
{
    return (int)((i * 2654435761u) >> 13 & 0xff);
}

static void answer(struct tls_conn* t, int fd)
{
    char out[8192];
    const char* head = "";
    switch(g_srv.script)
    {
    case S_LENGTH:
        head = "HTTP/1.1 200 OK\r\nContent-Type: audio/mpeg\r\nContent-Length: 5\r\nETag: \"v1\"\r\n\r\nhello";
        break;
    case S_CHUNKED:
        head = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n5;ext=1\r\npedia\r\n0\r\nX-T: 1\r\n\r\n";
        break;
    case S_RANGE:
        head = strstr(g_srv.request, "\r\nRange: bytes=10-19\r\n")
                   ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 10-19/100\r\nContent-Length: 10\r\n\r\n0123456789"
                   : "HTTP/1.1 400 Bad\r\nContent-Length: 0\r\n\r\n";
        break;
    case S_REDIRECT:
        head = strstr(g_srv.request, "GET /final ") ? "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"
                                                     : "HTTP/1.1 302 Found\r\nLocation: /final\r\nContent-Length: 0\r\n\r\n";
        break;
    case S_LOOP:
        head = "HTTP/1.1 301 Moved\r\nLocation: /again\r\n\r\n";
        break;
    case S_NOT_MODIFIED:
        head = strstr(g_srv.request, "\r\nIf-None-Match: \"v1\"\r\n") ? "HTTP/1.1 304 Not Modified\r\n\r\n"
                                                                        : "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        break;
    case S_NOT_FOUND:
        head = "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot found";
        break;
    case S_LONG_HEADER:
    {
        int n = snprintf(out, sizeof(out), "HTTP/1.1 200 OK\r\nX-Long: ");
        memset(out + n, 'y', 6000);
        n += 6000;
        snprintf(out + n, sizeof(out) - (size_t)n, "\r\nContent-Length: 3\r\n\r\nabc");
        head = out;
        break;
    }
    case S_CUT_SHORT:
        head = "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n12345";
        break;
    case S_SILENT:
        srv_write(t, fd, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n", 39);
        usleep(1500000);
        return;
    case S_BIG:
    {
        int n = snprintf(out, sizeof(out), "HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n", BIG_BYTES);
        srv_write(t, fd, out, (size_t)n);
        for(size_t i = 0; i < BIG_BYTES;)
        {
            size_t k = 0;
            for(; k < sizeof(out) && i < BIG_BYTES; k++, i++)
                out[k] = (char)big_byte(i);
            if(srv_write(t, fd, out, k) != 0)
                return;
        }
        return;
    }
    }
    srv_write(t, fd, head, strlen(head));
}

/* The connection served has ended. */
static void served(void)
{
    pthread_mutex_lock(&g_srv_lock);
    g_srv.busy = 0;
    pthread_cond_broadcast(&g_srv_idle);
    pthread_mutex_unlock(&g_srv_lock);
}

static void* server_main(void* arg)
{
    (void)arg;
    for(;;)
    {
        int fd = accept(g_srv.listener, NULL, NULL);
        if(fd < 0)
            return NULL;
        pthread_mutex_lock(&g_srv_lock);
        g_srv.busy = 1;
        struct tls* tls = g_srv.tls;
        pthread_mutex_unlock(&g_srv_lock);
        struct tls_conn* t = NULL;
        if(tls && !(t = tls_accept(tls, fd, 3000)))
        {
            close(fd);
            served();
            continue;
        }
        size_t n = 0;
        g_srv.request[0] = 0;
        while(n + 1 < sizeof(g_srv.request) && !strstr(g_srv.request, "\r\n\r\n"))
        {
            long got = t ? tls_read(t, g_srv.request + n, sizeof(g_srv.request) - 1 - n, 3000)
                         : recv(fd, g_srv.request + n, sizeof(g_srv.request) - 1 - n, 0);
            if(got <= 0)
                break;
            n += (size_t)got;
            g_srv.request[n] = 0;
        }
        g_srv.requests++;
        answer(t, fd);
        if(t)
            tls_end(t);
        close(fd);
        served();
    }
}

static int start_server(void)
{
    g_srv.listener = inet_listen(0, 8);
    struct inet_addr4 a;
    socklen_t n = sizeof(a);
    if(g_srv.listener < 0 || getsockname(g_srv.listener, (struct sockaddr*)&a, &n) != 0)
        return -1;
    g_srv.port = inet_order16(a.sin_port);
    pthread_t th;
    return pthread_create(&th, NULL, server_main, NULL) == 0 ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* HTTP                                                                */

struct sink
{
    char data[64 * 1024];
    size_t len;
    size_t total;
    uint32_t sum;
    size_t stop_after; /* 0: never */
};

static int collect(void* ctx, const void* p, size_t n)
{
    struct sink* s = ctx;
    for(size_t i = 0; i < n; i++)
        s->sum = s->sum * 31 + ((const unsigned char*)p)[i];
    size_t room = sizeof(s->data) - 1 - s->len;
    size_t k = n < room ? n : room;
    memcpy(s->data + s->len, p, k);
    s->len += k;
    s->data[s->len] = 0;
    s->total += n;
    return s->stop_after && s->total >= s->stop_after;
}

static int get(const char* scheme, enum script script, const char* path, int64_t from, int64_t to,
               const char* etag, struct sink* s, struct http_response* rs, int timeout_ms, struct conn_slot* slot)
{
    char url[256];
    snprintf(url, sizeof(url), "%s://127.0.0.1:%d%s", scheme, g_srv.port, path);
    g_srv.script = script;
    memset(s, 0, offsetof(struct sink, stop_after));
    struct http_request rq = {url, from, to, etag, NULL, collect, s, slot, timeout_ms};
    return http_get(&rq, rs);
}

static struct conn_slot g_slot;

static void* abort_later(void* arg)
{
    (void)arg;
    usleep(300000);
    conn_abort(&g_slot);
    return NULL;
}

static void test_http(const char* scheme)
{
    static struct sink s;
    struct http_response rs;
    s.stop_after = 0;

    CHECK_EQ_INT(get(scheme, S_LENGTH, "/a.mp3", -1, -1, NULL, &s, &rs, 3000, NULL), HTTP_OK);
    CHECK(!strcmp(s.data, "hello") && rs.status == 200 && rs.total == 5 && rs.length == 5 && rs.from == 0);
    CHECK(!strcmp(rs.etag, "\"v1\"") && !strcmp(rs.type, "audio/mpeg"));
    CHECK(strstr(g_srv.request, "GET /a.mp3 HTTP/1.1\r\n") && strstr(g_srv.request, "\r\nHost: 127.0.0.1:"));
    CHECK(!strstr(g_srv.request, "Range:"));

    CHECK_EQ_INT(get(scheme, S_CHUNKED, "/", -1, -1, NULL, &s, &rs, 3000, NULL), HTTP_OK);
    CHECK(!strcmp(s.data, "Wikipedia") && rs.length == -1 && rs.total == -1);

    CHECK_EQ_INT(get(scheme, S_RANGE, "/r", 10, 19, NULL, &s, &rs, 3000, NULL), HTTP_OK);
    CHECK(!strcmp(s.data, "0123456789") && rs.status == 206 && rs.from == 10 && rs.total == 100);

    int before = g_srv.requests;
    CHECK_EQ_INT(get(scheme, S_REDIRECT, "/start", -1, -1, NULL, &s, &rs, 3000, NULL), HTTP_OK);
    CHECK(!strcmp(s.data, "ok") && g_srv.requests == before + 2 && strstr(rs.url, "/final"));

    before = g_srv.requests;
    CHECK_EQ_INT(get(scheme, S_LOOP, "/", -1, -1, NULL, &s, &rs, 3000, NULL), HTTP_ERR_REDIRECTS);
    CHECK_EQ_INT(g_srv.requests - before, HTTP_MAX_REDIRECT + 1);

    CHECK_EQ_INT(get(scheme, S_NOT_MODIFIED, "/c.json", -1, -1, "\"v1\"", &s, &rs, 3000, NULL), HTTP_OK);
    CHECK(rs.status == 304 && s.total == 0);

    CHECK_EQ_INT(get(scheme, S_NOT_FOUND, "/none", -1, -1, NULL, &s, &rs, 3000, NULL), HTTP_ERR_STATUS);
    CHECK(rs.status == 404 && s.total == 0);

    CHECK_EQ_INT(get(scheme, S_LONG_HEADER, "/", -1, -1, NULL, &s, &rs, 3000, NULL), HTTP_OK);
    CHECK(!strcmp(s.data, "abc"));

    CHECK_EQ_INT(get(scheme, S_CUT_SHORT, "/", -1, -1, NULL, &s, &rs, 3000, NULL), HTTP_ERR_PROTOCOL);
    CHECK(!strcmp(s.data, "12345"));

    long long t0 = clock_now_ms();
    CHECK_EQ_INT(get(scheme, S_SILENT, "/", -1, -1, NULL, &s, &rs, 400, NULL), HTTP_ERR_TIMEOUT);
    long long took = clock_now_ms() - t0;
    CHECK(took >= 350 && took < 1400);

    /* Stopped from another thread while the server is silent. */
    conn_slot_reset(&g_slot);
    pthread_t th;
    pthread_create(&th, NULL, abort_later, NULL);
    t0 = clock_now_ms();
    CHECK_EQ_INT(get(scheme, S_SILENT, "/", -1, -1, NULL, &s, &rs, 5000, &g_slot), HTTP_ERR_STOPPED);
    took = clock_now_ms() - t0;
    CHECK(took >= 250 && took < 1200);
    pthread_join(th, NULL);
    /* Still stopped until reset: a new request does not start. */
    CHECK_EQ_INT(get(scheme, S_LENGTH, "/", -1, -1, NULL, &s, &rs, 3000, &g_slot), HTTP_ERR_STOPPED);
    conn_slot_reset(&g_slot);
    CHECK_EQ_INT(get(scheme, S_LENGTH, "/", -1, -1, NULL, &s, &rs, 3000, &g_slot), HTTP_OK);

    /* A large body arrives whole and in order; the callback can stop it. */
    CHECK_EQ_INT(get(scheme, S_BIG, "/big", -1, -1, NULL, &s, &rs, 5000, NULL), HTTP_OK);
    uint32_t sum = 0;
    for(size_t i = 0; i < BIG_BYTES; i++)
        sum = sum * 31 + (unsigned char)big_byte(i);
    CHECK(s.total == BIG_BYTES && s.sum == sum);
    s.stop_after = 100000;
    CHECK_EQ_INT(get(scheme, S_BIG, "/big", -1, -1, NULL, &s, &rs, 5000, NULL), HTTP_ERR_STOPPED);
    CHECK(s.total >= 100000 && s.total < BIG_BYTES);
    s.stop_after = 0;
}

/* The DER certificate as PEM, into out: 0 or -1. */
static int pem_of(const unsigned char* der, size_t len, char* out, size_t cap)
{
    char b64[4096];
    size_t n;
    if(mbedtls_base64_encode((unsigned char*)b64, sizeof(b64), &n, der, len) != 0)
        return -1;
    size_t at = (size_t)snprintf(out, cap, "-----BEGIN CERTIFICATE-----\n");
    for(size_t i = 0; i < n; i += 64)
        at += (size_t)snprintf(out + at, cap - at, "%.*s\n", (int)(n - i < 64 ? n - i : 64), b64 + i);
    at += (size_t)snprintf(out + at, cap - at, "-----END CERTIFICATE-----\n");
    return at < cap ? 0 : -1;
}

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    /* The server answers requests whose client has gone. */
    signal(SIGPIPE, SIG_IGN);
    test_urls();
    test_dns();
    conn_slot_init(&g_slot);
    if(start_server() != 0)
    {
        printf("no test server\n");
        return 1;
    }
    test_http("http");

    /* TLS: the server's certificate as the only trusted root. A second
       certificate, made in another folder, is not trusted. */
    char dir[64], other[80], pem[8192];
    snprintf(dir, sizeof(dir), "/tmp/quran_http_%d", (int)getpid());
    snprintf(other, sizeof(other), "%s_other", dir);
    mkdir(dir, 0700);
    mkdir(other, 0700);
    struct tls *trusted = NULL, *stranger = NULL;
    CHECK_EQ_INT(tls_open(&trusted, dir, "127.0.0.1"), 0);
    CHECK_EQ_INT(tls_open(&stranger, other, "127.0.0.1"), 0);
    size_t len;
    const unsigned char* der = tls_certificate(trusted, &len);
    CHECK_EQ_INT(pem_of(der, len, pem, sizeof(pem)), 0);
    CHECK_EQ_INT(conn_global_init(pem, strlen(pem)), 0);
    serve_with(trusted);
    test_http("https");

    struct sink* s = calloc(1, sizeof(*s));
    struct http_response rs;
    serve_with(stranger);
    CHECK_EQ_INT(get("https", S_LENGTH, "/", -1, -1, NULL, s, &rs, 3000, NULL), HTTP_ERR_CONNECT);
    CHECK(s->total == 0);
    /* The right certificate for another name. */
    serve_with(trusted);
    char url[128];
    snprintf(url, sizeof(url), "https://localhost:%d/", g_srv.port);
    struct http_request rq = {url, -1, -1, NULL, NULL, collect, s, NULL, 3000};
    CHECK_EQ_INT(http_get(&rq, &rs), HTTP_ERR_CONNECT);
    free(s);
    /* The server may still be in the handshake the client gave up: freed
       once it is done with it. The server thread then waits in accept()
       until the end. */
    serve_with(NULL);
    tls_close(trusted);
    tls_close(stranger);

    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf %s %s", dir, other);
    CHECK(system(cmd) == 0);
    return check_report("test_http");
}
