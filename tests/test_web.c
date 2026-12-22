/* The remote control page's server, over real sockets: the page and its
   texts, the status with the service's part, the commands and their
   guards, the playback settings both ways, the live status and which news reach it (none twice, and a page
   that joins costs the others nothing), the app's lists (refused while
   they are off, the catalog kept and answered 304, the events of the
   lists, the commands and the checks of their arguments), the pages
   listening at most, and a stop with a page still listening. The player
   runs with the fake decoder and output over a queue of two tracks; the
   lists are the test's.

   usage: test_web DATA_DIR */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "check.h"
#include "clock.h"
#include "fake.h"
#include "helpers.h"
#include "i18n.h"
#include "inet.h"
#include "jbuf.h"
#include "net.h"
#include "web.h"

/* Away from 18080, where a browser left on a page served there by another
   test or project keeps reconnecting: it would join as a page. Each
   sanitizer's build takes a range of its own (build/build.sh), so that
   both run at once. */
#ifndef QR_TEST_WEB_PORT
#define QR_TEST_WEB_PORT 18180
#endif
#define FIRST_PORT QR_TEST_WEB_PORT
#define LAST_PORT  (QR_TEST_WEB_PORT + 19)
#define STEP_US      5000
#define TIMEOUT_US   5000000
#define QUEUE_LENGTH 2
/* The surah of the queue's first track; the second's follows it. */
#define FIRST_SURAH  18
/* The pages a server keeps listening (MAX_LISTENERS in daemon/web.c). */
#define LISTENERS    8

static char g_track[QUEUE_LENGTH][512];
static int g_track_fd = -1;
static int g_port;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct player_settings g_saved;
static int g_saves;
static int g_waiting;
static struct web* g_web;

/* The lists (under g_lock): their JSON and numbers, and what the commands
   asked for. */
static const char* g_list[WEB_LISTS];
static uint32_t g_list_seq[WEB_LISTS];
static int g_catalog_builds;
static int g_builds[WEB_LISTS]; /* list_json() calls */
static char g_queue[2048];
static char g_downloaded[64], g_cancelled[64], g_favoured[64];

/* ------------------------------------------------------------------ */
/* The service's side                                                  */

static int queue_count(void* ctx)
{
    (void)ctx;
    return QUEUE_LENGTH;
}

static int queue_open(void* ctx, int i, int* fd, uint32_t* site)
{
    (void)ctx;
    g_track_fd = i >= 0 && i < QUEUE_LENGTH ? open(g_track[i], O_RDONLY) : -1;
    *fd = g_track_fd;
    if(g_track_fd >= 0)
        return 0;
    *site = QR_ERR_OPEN;
    return -1;
}

static void queue_close(void* ctx)
{
    (void)ctx;
    close(g_track_fd);
    g_track_fd = -1;
}

static void nothing_to_interrupt(void* ctx)
{
    (void)ctx;
}

static void on_settings(const struct player_settings* s)
{
    pthread_mutex_lock(&g_lock);
    g_saved = *s;
    g_saves++;
    pthread_mutex_unlock(&g_lock);
}

/* The session's part: the queue, its surahs, and whether playback waits
   for the network (set by the test). */
static void on_status(struct qr_status* st)
{
    st->queue_length = QUEUE_LENGTH;
    int i = st->queue_index;
    st->surah = i >= 0 && i < QUEUE_LENGTH ? FIRST_SURAH + (uint32_t)i : 0;
    snprintf(st->recitation, sizeof(st->recitation), "%s", st->surah ? "test-b" : "");
    pthread_mutex_lock(&g_lock);
    st->waiting = (uint32_t)g_waiting;
    pthread_mutex_unlock(&g_lock);
}

/* A reciter's name with characters JSON and a page's script escape, and
   a riwaya the texts name and a style they do not. */
static int titles(int i, char* title, size_t tcap, char* artist, size_t acap, char* album, size_t bcap)
{
    if(i < 0 || i >= QUEUE_LENGTH)
        return -1;
    snprintf(title, tcap, "%d", FIRST_SURAH + i);
    snprintf(artist, acap, "Reciter \"%d\" <%c>", i, 'a' + i);
    snprintf(album, bcap, "%s", i == 0 ? "hafs, murattal" : "duri-abu-amr, new-style");
    return 0;
}

/* The lists' hooks. */
static uint32_t list_seq(int list)
{
    pthread_mutex_lock(&g_lock);
    uint32_t seq = g_list_seq[list];
    pthread_mutex_unlock(&g_lock);
    return seq;
}

static void list_json(int list, struct jbuf* b)
{
    pthread_mutex_lock(&g_lock);
    jb_raw(b, g_list[list]);
    g_builds[list]++;
    if(list == WEB_LIST_CATALOG)
        g_catalog_builds++;
    pthread_mutex_unlock(&g_lock);
}

/* test-a has surahs 1 to 3, test-b every one. */
static int known(const char* id, int surah)
{
    return (!strcmp(id, "test-a") && surah <= 3) || !strcmp(id, "test-b");
}

static int set_queue(const char* text)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_queue, sizeof(g_queue), "%s", text);
    pthread_mutex_unlock(&g_lock);
    int n = 0;
    for(const char* c = text; *c; c++)
        n += *c == '\n';
    return n + 1;
}

static void download(const char* track)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_downloaded, sizeof(g_downloaded), "%s", track);
    pthread_mutex_unlock(&g_lock);
}

static void cancel(const char* track)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_cancelled, sizeof(g_cancelled), "%s", track);
    pthread_mutex_unlock(&g_lock);
}

static int favourite(const char* id, int surah, int on)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_favoured, sizeof(g_favoured), "%s:%d=%d", id, surah, on);
    pthread_mutex_unlock(&g_lock);
    return 1;
}

/* A list changed: its text and its number. */
static void set_list(int list, const char* json)
{
    pthread_mutex_lock(&g_lock);
    g_list[list] = json;
    g_list_seq[list]++;
    pthread_mutex_unlock(&g_lock);
}

/* What a command of the lists asked for: 1 when the string is want. */
static int asked(const char* got, const char* want)
{
    pthread_mutex_lock(&g_lock);
    int same = !strcmp(got, want);
    pthread_mutex_unlock(&g_lock);
    return same;
}

static void set_waiting(int on)
{
    pthread_mutex_lock(&g_lock);
    g_waiting = on;
    pthread_mutex_unlock(&g_lock);
}

/* player_notify_fn, as the service's: the pages are told. */
static void on_change(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    web_push(g_web);
    pthread_mutex_unlock(&g_lock);
}

/* ------------------------------------------------------------------ */
/* Requests                                                            */

static int code_of(const char* answer)
{
    int code = 0;
    sscanf(answer, "HTTP/1.1 %d", &code);
    return code;
}

/* Sends raw and reads the whole answer (the server closes); its length. */
static size_t exchange(const char* raw, char* out, size_t cap)
{
    int fd = inet_connect_local(g_port);
    if(fd < 0)
        return 0;
    net_send_all(fd, raw, strlen(raw));
    size_t n = 0;
    ssize_t got;
    while(n + 1 < cap && (got = recv(fd, out + n, cap - 1 - n, 0)) > 0)
        n += (size_t)got;
    out[n] = 0;
    close(fd);
    return n;
}

/* A request naming the console by an address of its network; the HTTP
   code, the answer in out. */
static int request(const char* method, const char* target, const char* extra, char* out, size_t cap)
{
    char raw[1024];
    snprintf(raw, sizeof(raw), "%s %s HTTP/1.1\r\nHost: 192.0.2.10:%d\r\n%s\r\n", method, target, g_port,
             extra ? extra : "");
    exchange(raw, out, cap);
    return code_of(out);
}

static int command(const char* target)
{
    char out[1024];
    return request("POST", target, "X-Quran: 1\r\n", out, sizeof(out));
}

/* Waits until the player's status satisfies pred. */
static int wait_for(struct player* p, int (*pred)(const struct qr_status*))
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        struct qr_status st;
        player_status(p, &st);
        if(pred(&st))
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static int playing(const struct qr_status* st)
{
    return st->state == QR_STATE_PLAYING;
}

static int paused(const struct qr_status* st)
{
    return st->state == QR_STATE_PAUSED;
}

static int stopped(const struct qr_status* st)
{
    return st->state == QR_STATE_STOPPED;
}

static int moved_on(const struct qr_status* st)
{
    return st->queue_index == 1 && st->position_ms >= 500;
}

/* ------------------------------------------------------------------ */
/* The live status                                                     */

/* What the listener received; events after g_from are not matched yet. */
static char g_events[1 << 18];
static size_t g_events_n, g_from;

/* Reads what the listener sent until ms milliseconds passed or the stream
   ended: 1 when it ended. */
static int listen_for(int fd, long long ms)
{
    long long until = clock_now_ms() + ms;
    while(clock_now_ms() < until && g_events_n + 1 < sizeof(g_events))
    {
        ssize_t got = recv(fd, g_events + g_events_n, sizeof(g_events) - 1 - g_events_n, MSG_DONTWAIT);
        if(got == 0)
            return 1;
        if(got > 0)
        {
            g_events_n += (size_t)got;
            g_events[g_events_n] = 0;
        }
        else
            usleep(STEP_US);
    }
    return 0;
}

/* Reads until text arrives after the previous match (one read may carry
   several events); 1 when it did. */
static int wait_event(int fd, const char* text)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        const char* hit = strstr(g_events + g_from, text);
        if(hit)
        {
            g_from = (size_t)(hit - g_events) + strlen(text);
            return 1;
        }
        if(listen_for(fd, STEP_US / 1000))
            return 0;
    }
    return 0;
}

/* The events that came within ms after the previous match, all matched
   then. */
static int events_within(int fd, long long ms)
{
    listen_for(fd, ms);
    int n = 0;
    for(const char* p = g_events + g_from; (p = strstr(p, "data: ")) != NULL; p++)
        n++;
    g_from = g_events_n;
    return n;
}

/* A page listening: its socket once the answer's head came, what follows
   it (the stream, its first events with it) left to read; or -1. */
static int open_listener(void)
{
    int fd = inet_connect_local(g_port);
    if(fd < 0)
        return -1;
    char raw[256], head[512];
    snprintf(raw, sizeof(raw), "GET /api/events HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n", g_port);
    net_send_all(fd, raw, strlen(raw));
    inet_recv_timeout(fd, 2000);
    size_t n = 0;
    head[0] = 0;
    while(n + 1 < sizeof(head) && !strstr(head, "\r\n\r\n") && recv(fd, head + n, 1, 0) == 1)
        head[++n] = 0;
    if(!strstr(head, "text/event-stream"))
    {
        close(fd);
        return -1;
    }
    return fd;
}

/* ------------------------------------------------------------------ */
/* Checks                                                              */

/* The texts of key in lang, as the page's JSON has them. */
static void json_text(char* out, size_t len, int lang, const char* key)
{
    snprintf(out, len, "\"%s\":\"%s\"", key, i18n_text(lang, key));
}

/* The page comes with its texts in the language in use, every key of the
   page there; the status names that language, and /api/strings gives its
   texts again when it changes. */
static void page_language(void)
{
    static char out[65536];
    char want[512];
    int ar = find_language("ar");
    CHECK(ar > 0);
    CHECK_EQ_INT(request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "QURAN_TEXTS") == NULL);
    CHECK(strstr(out, "let strings = {\"lang\":\"en\",\"rtl\":0,\"texts\":{") != NULL);
    int keys = 0;
    for(size_t k = 0; k < i18n_key_count; k++)
    {
        if(strncmp(i18n_keys[k], "page.", 5) != 0)
            continue;
        json_text(want, sizeof(want), 0, i18n_keys[k]);
        CHECK(strstr(out, want) != NULL);
        keys++;
    }
    CHECK(keys >= 30);
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"lang\":\"en\"") != NULL);

    i18n_use(ar);
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"lang\":\"ar\"") != NULL);
    CHECK_EQ_INT(request("GET", "/api/strings", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "Content-Type: application/json") != NULL);
    CHECK(strstr(out, "{\"lang\":\"ar\",\"rtl\":1,\"texts\":{") != NULL);
    json_text(want, sizeof(want), ar, "page.next");
    CHECK(strstr(out, want) != NULL);
    CHECK(strstr(out, "\"settings.") == NULL); /* the page's texts only */
    CHECK(strstr(out, "\"hint.") == NULL);
    /* And the app's it shows the lists with. */
    json_text(want, sizeof(want), ar, "tab.reciters");
    CHECK(strstr(out, want) != NULL);
    json_text(want, sizeof(want), ar, "riwaya.warsh");
    CHECK(strstr(out, want) != NULL);
    /* The tracks played lately and the favourites shown. */
    json_text(want, sizeof(want), ar, "recent.resume_at");
    CHECK(strstr(out, want) != NULL);
    json_text(want, sizeof(want), ar, "filter.not_downloaded");
    CHECK(strstr(out, want) != NULL);
    CHECK_EQ_INT(request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "let strings = {\"lang\":\"ar\",\"rtl\":1,") != NULL);
    i18n_use(0);
}

/* Only an address of the console, or localhost, names it: a page reaching
   it through a borrowed name is turned away. */
static void hosts(void)
{
    static char out[65536];
    char raw[1024];
    snprintf(raw, sizeof(raw), "GET /api/status HTTP/1.1\r\nHost: evil.example:%d\r\n\r\n", g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
    exchange("GET /api/status HTTP/1.1\r\n\r\n", out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
    snprintf(raw, sizeof(raw), "GET /api/status HTTP/1.1\r\nHost: localhost:%d\r\n\r\n", g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 200);
    /* A host name too long to keep is refused, not cut to its digits. */
    char host[300] = "";
    for(int i = 0; i < 70; i++)
        strcat(host, "1.");
    strcat(host, "rebind.example");
    snprintf(raw, sizeof(raw), "GET /api/status HTTP/1.1\r\nHost: %s\r\n\r\n", host);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
}

/* Commands need the header and the console's own page; bad values and
   malformed requests are refused. */
static void guards(struct player* p)
{
    static char out[65536];
    CHECK_EQ_INT(request("POST", "/api/volume?v=40", NULL, out, sizeof(out)), 403);
    CHECK_EQ_INT(request("POST", "/api/volume?v=40", "X-Quran: 2\r\n", out, sizeof(out)), 403);
    CHECK_EQ_INT(command("/api/volume?v=140"), 400);
    CHECK_EQ_INT(command("/api/volume?v=4x"), 400);
    CHECK_EQ_INT(command("/api/volume"), 400);
    CHECK_EQ_INT(command("/api/skip?d=3"), 400);
    CHECK_EQ_INT(command("/api/repeat?r=3"), 400);
    static const char* const kBadSettings[] = {
        "/api/resume?on=2",           "/api/resume",
        "/api/resume?on=-1",          "/api/seek_steps",
        "/api/seek_steps?back=0",     "/api/seek_steps?forward=601",
        "/api/seek_steps?back=10&forward=x", "/api/seek_steps?back=&forward=10",
        "/api/seek_steps?back=5&forward=0",  "/api/volume_step?v=0",
        "/api/volume_step?v=101",     "/api/volume_step",
        "/api/scrub_sound?s=4",       "/api/scrub_sound?s=-1",
        "/api/scrub_sound",
    };
    for(size_t i = 0; i < sizeof(kBadSettings) / sizeof(kBadSettings[0]); i++)
    {
        int code = command(kBadSettings[i]);
        if(code != 400)
            fprintf(stderr, "setting taken: %s\n", kBadSettings[i]);
        CHECK_EQ_INT(code, 400);
    }
    CHECK_EQ_INT(request("POST", "/api/resume?on=0", NULL, out, sizeof(out)), 403);
    struct qr_status before;
    player_status(p, &before);
    CHECK(before.resume == 1 && before.seek_back_s == 15 && before.seek_forward_s == 90 && before.volume_step == 5 &&
          before.scrub_sound == QR_SCRUB_STREAM);
    CHECK_EQ_INT(command("/api/seek?ms=99999999999"), 400);
    CHECK_EQ_INT(command("/api/nope"), 404);
    CHECK_EQ_INT(command("/status"), 404);
    CHECK_EQ_INT(request("GET", "/api/toggle", NULL, out, sizeof(out)), 404);
    CHECK_EQ_INT(command("/api/volume?v=40"), 204);
    struct qr_status st;
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 40);
    pthread_mutex_lock(&g_lock);
    CHECK(g_saves >= 1);
    CHECK_EQ_INT(g_saved.volume, 40);
    pthread_mutex_unlock(&g_lock);

    /* A header in the body is not a header: a page of another site can
       send a text body to the console without a preflight. */
    char raw[512];
    snprintf(raw, sizeof(raw),
             "POST /api/volume?v=10 HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Type: text/plain\r\n"
             "Content-Length: 12\r\n\r\nX-Quran: 1\r\n",
             g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
    /* A browser names the page's site in Origin: only the console's own. */
    CHECK_EQ_INT(request("POST", "/api/volume?v=50", "X-Quran: 1\r\nOrigin: http://evil.example\r\n", out,
                         sizeof(out)),
                 403);
    char extra[256];
    snprintf(extra, sizeof(extra), "X-Quran: 1\r\nOrigin: https://192.0.2.10:%d\r\n", g_port);
    CHECK_EQ_INT(request("POST", "/api/volume?v=50", extra, out, sizeof(out)), 403);
    snprintf(extra, sizeof(extra), "X-Quran: 1\r\nOrigin: http://192.0.2.10:%d\r\n", g_port);
    CHECK_EQ_INT(request("POST", "/api/volume?v=50", extra, out, sizeof(out)), 204);
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 50);

    /* The request line is one line, its target whole. */
    snprintf(raw, sizeof(raw), "POST\r\n/api/stop HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-Quran: 1\r\n\r\n", g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 400);
    char target[700] = "/";
    memset(target + 1, 'a', 600);
    target[601] = 0;
    CHECK_EQ_INT(request("GET", target, NULL, out, sizeof(out)), 414);
    /* No Content-Length on a 204. */
    CHECK_EQ_INT(request("POST", "/api/volume?v=40", "X-Quran: 1\r\n", out, sizeof(out)), 204);
    CHECK(strstr(out, "Content-Length") == NULL);
    /* Request headers past the limit. */
    char* big = malloc(12000);
    memset(big, 'a', 11999);
    big[11999] = 0;
    memcpy(big, "GET / HTTP/1.1\r\nX: ", 19);
    exchange(big, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 431);
    free(big);
}

/* A client that sends its request a byte at a time is let go once the
   whole request took too long, not only when one read does; a browser
   trying https:// gets a TLS alert at once, and is let go after a while
   even when it keeps sending. */
static void slow_clients(void)
{
    static char out[4096];
    int slow = inet_connect_local(g_port);
    CHECK(slow >= 0);
    net_send_all(slow, "GET / HTTP/1.1\r\n", 16);
    long long t0 = clock_now_ms(), closed_at = 0;
    while(!closed_at && clock_now_ms() - t0 < 15000)
    {
        usleep(400000);
        if(send(slow, "X: y\r\n", 6, MSG_NOSIGNAL) != 6)
            closed_at = clock_now_ms();
        else if(recv(slow, out, sizeof(out) - 1, MSG_DONTWAIT) >= 0)
            closed_at = clock_now_ms(); /* an answer, or the end of the stream */
    }
    CHECK(closed_at && closed_at - t0 >= 4000 && closed_at - t0 <= 7000);
    close(slow);

    /* The hello in two parts, as a large one arrives in two segments. */
    int tls = inet_connect_local(g_port);
    CHECK(tls >= 0);
    unsigned char hello[1800];
    memset(hello, 0x41, sizeof(hello));
    memcpy(hello, "\x16\x03\x01\x07\x03\x01\x00\x06\xff\x03\x03", 11);
    net_send_all(tls, hello, 1000);
    long long tls_from = clock_now_ms();
    unsigned char alert[16];
    ssize_t got = recv(tls, alert, sizeof(alert), 0);
    CHECK(clock_now_ms() - tls_from < 1000);
    CHECK_EQ_INT(got, 7);
    CHECK(!memcmp(alert, "\x15\x03\x01\x00\x02\x02\x28", 7));
    net_send_all(tls, hello + 1000, sizeof(hello) - 1000);
    CHECK_EQ_INT(recv(tls, alert, sizeof(alert), 0), 0);
    close(tls);

    /* The server half-closes after the alert: only a failing write tells
       that it closed for good. */
    tls = inet_connect_local(g_port);
    net_send_all(tls, hello, 16);
    CHECK_EQ_INT(recv(tls, alert, sizeof(alert), 0), 7);
    long long drip_from = clock_now_ms(), ended = 0;
    while(!ended && clock_now_ms() - drip_from < 6000)
    {
        usleep(300000);
        if(send(tls, "A", 1, MSG_NOSIGNAL) != 1)
            ended = clock_now_ms();
    }
    CHECK(ended && ended - drip_from < 2500);
    close(tls);
}

/* What plays, and the commands, as a page listening sees them. */
static void live(struct player* p, int listener)
{
    static char out[65536];
    char want[512];
    CHECK(wait_event(listener, "\"volume\":40"));
    CHECK_EQ_INT(command("/api/volume?v=45"), 204);
    CHECK(wait_event(listener, "\"volume\":45"));

    /* A play from the app: the surah, its Arabic name, the reciter
       escaped, the reading in words, the place in the queue. */
    player_request(p, QR_CMD_PLAY_QUEUE, 0);
    CHECK(wait_for(p, playing));
    CHECK(wait_event(listener, "\"state\":\"playing\",\"waiting\":0,\"surah\":18,\"name\":\"Al-Kahf\",\"name_ar\":"
                               "\"\xd8\xa7\xd9\x84\xd9\x83\xd9\x87\xd9\x81\",\"reciter\":\"Reciter \\\"0\\\" "
                               "\\u003ca>\",\"reading\":\"Hafs, Murattal\",\"index\":0,\"count\":2,"));
    CHECK_EQ_INT(command("/api/toggle"), 204);
    CHECK(wait_for(p, paused));
    CHECK(wait_event(listener, "\"state\":\"paused\""));
    CHECK_EQ_INT(command("/api/skip?d=1"), 204);
    CHECK(wait_event(listener, "\"surah\":19,\"name\":\"Maryam\""));
    CHECK(strstr(g_events + g_from, "\"reading\":\"Ad-Duri (Abu Amr), New style\"") != NULL);
    CHECK(wait_for(p, paused));
    CHECK_EQ_INT(command("/api/seek?ms=600"), 204);
    CHECK(wait_for(p, moved_on));
    CHECK_EQ_INT(command("/api/repeat?r=2"), 204);
    CHECK(wait_event(listener, "\"repeat\":2"));
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_saved.repeat, QR_REPEAT_QUEUE);
    pthread_mutex_unlock(&g_lock);
    CHECK_EQ_INT(command("/api/stop"), 204);
    CHECK(wait_for(p, stopped));
    /* Stopped, the surah stays known: the play button plays it again. */
    CHECK(wait_event(listener, "\"state\":\"stopped\",\"waiting\":0,\"surah\":19,"));
    CHECK_EQ_INT(command("/api/skip?d=-1"), 204);
    CHECK(wait_event(listener, "\"surah\":18,"));
    CHECK(wait_for(p, playing));
    CHECK_EQ_INT(command("/api/stop"), 204);
    CHECK(wait_for(p, stopped));
    CHECK(wait_event(listener, "\"state\":\"stopped\""));

    /* The reading follows the language. */
    int ar = find_language("ar");
    char riwaya_style[256];
    snprintf(riwaya_style, sizeof(riwaya_style), i18n_text(ar, "reciter.reading"), i18n_text(ar, "riwaya.hafs"),
             i18n_text(ar, "style.murattal"));
    i18n_use(ar);
    web_push(g_web);
    snprintf(want, sizeof(want), "\"reading\":\"%s\"", riwaya_style);
    CHECK(wait_event(listener, want));
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, want) != NULL);
    i18n_use(0);
    web_push(g_web);
    CHECK(wait_event(listener, "\"lang\":\"en\""));
}

/* The playback settings from the page: set, saved, and sent to the pages;
   a jump alone keeps the other; and the app's changes reach the page. */
static void playback_settings(struct player* p, int listener)
{
    CHECK_EQ_INT(command("/api/resume?on=0"), 204);
    CHECK(wait_event(listener, "\"resume\":0,"));
    CHECK_EQ_INT(command("/api/seek_steps?back=5&forward=600"), 204);
    CHECK(wait_event(listener, "\"seek_back_s\":5,\"seek_forward_s\":600,"));
    CHECK_EQ_INT(command("/api/seek_steps?forward=45"), 204);
    CHECK(wait_event(listener, "\"seek_back_s\":5,\"seek_forward_s\":45,"));
    CHECK_EQ_INT(command("/api/volume_step?v=100"), 204);
    CHECK(wait_event(listener, "\"volume_step\":100,"));
    CHECK_EQ_INT(command("/api/scrub_sound?s=3"), 204);
    CHECK(wait_event(listener, "\"scrub_sound\":3,"));
    struct qr_status st;
    player_status(p, &st);
    CHECK(st.resume == 0 && st.seek_back_s == 5 && st.seek_forward_s == 45 && st.volume_step == 100 &&
          st.scrub_sound == QR_SCRUB_WAVES);
    pthread_mutex_lock(&g_lock);
    CHECK(g_saved.resume == 0 && g_saved.seek_back_s == 5 && g_saved.seek_forward_s == 45 &&
          g_saved.volume_step == 100 && g_saved.scrub_sound == QR_SCRUB_WAVES);
    pthread_mutex_unlock(&g_lock);

    player_request(p, QR_CMD_RESUME, 1);
    CHECK(wait_event(listener, "\"resume\":1,"));
    player_request(p, QR_CMD_VOLUME_STEP, 5);
    CHECK(wait_event(listener, "\"volume_step\":5,"));
    player_request(p, QR_CMD_SEEK_STEPS, 15 | 90 << 16);
    CHECK(wait_event(listener, "\"seek_back_s\":15,\"seek_forward_s\":90,"));
    player_request(p, QR_CMD_SCRUB_SOUND, QR_SCRUB_STREAM);
    CHECK(wait_event(listener, "\"scrub_sound\":1,"));
}

/* The downloads' news reach the pages only when what they show changed,
   the player's when anything did; nothing goes out twice, and a page that
   joins is sent the status alone: the others are not sent it again (a
   browser left open on the port once made this test see an event more). */
/* Play and pause as a button showing them asks: either one twice does
   nothing the second time, where a toggle would undo the first (two pages
   a moment apart). */
static void play_and_pause(struct player* p)
{
    CHECK(wait_for(p, stopped));
    CHECK_EQ_INT(command("/api/pause?on=1"), 204);
    usleep(100000);
    CHECK(wait_for(p, stopped));
    CHECK_EQ_INT(command("/api/pause?on=0"), 204);
    CHECK(wait_for(p, playing));
    CHECK_EQ_INT(command("/api/pause?on=0"), 204);
    usleep(100000);
    CHECK(wait_for(p, playing));
    CHECK_EQ_INT(command("/api/pause?on=1"), 204);
    CHECK(wait_for(p, paused));
    CHECK_EQ_INT(command("/api/pause?on=1"), 204);
    usleep(100000);
    CHECK(wait_for(p, paused));
    CHECK_EQ_INT(command("/api/pause?on=0"), 204);
    CHECK(wait_for(p, playing));
    CHECK_EQ_INT(command("/api/pause?on=2"), 400);
    CHECK_EQ_INT(command("/api/pause"), 400);
    CHECK_EQ_INT(command("/api/stop"), 204);
    CHECK(wait_for(p, stopped));
}

/* A page the service had nothing to send hears a "ping" every ping_ms,
   so that a connection gone without a word shows to both ends. */
static void pings(struct player* p, const struct web_hooks* hooks)
{
    struct web_hooks quick = *hooks;
    quick.ping_ms = 200;
    struct web* q;
    CHECK_EQ_INT(web_start(&q, p, g_port + 2, LAST_PORT, &quick), 0);
    int port = web_port(q);
    int fd = inet_connect_local(port);
    CHECK(fd >= 0);
    if(fd < 0)
    {
        web_stop(q);
        return;
    }
    char raw[160], got[4096];
    snprintf(raw, sizeof(raw), "GET /api/events HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n", port);
    net_send_all(fd, raw, strlen(raw));
    inet_recv_timeout(fd, 300);
    size_t n = 0;
    got[0] = 0;
    for(long long end = clock_now_ms() + 2000; clock_now_ms() < end && !strstr(got, "event: ping");)
    {
        ssize_t r = recv(fd, got + n, sizeof(got) - 1 - n, 0);
        if(r > 0)
            got[n += (size_t)r] = 0;
    }
    CHECK(strstr(got, "text/event-stream") != NULL);
    CHECK(strstr(got, "event: ping\ndata: 1\n\n") != NULL);
    close(fd);
    web_stop(q);
}

static void downloads_news(struct player* p, struct web* w, int listener)
{
    CHECK_EQ_INT(events_within(listener, 300), 0); /* stopped: nothing comes */
    web_push_changes(w);
    web_push_changes(w);
    CHECK_EQ_INT(events_within(listener, 300), 0);
    set_waiting(1);
    web_push_changes(w);
    CHECK(wait_event(listener, "\"waiting\":1"));
    for(int i = 0; i < 5; i++)
        web_push_changes(w);
    CHECK_EQ_INT(events_within(listener, 300), 0);
    int other = open_listener();
    CHECK(other >= 0);
    web_push(w);
    web_push_changes(w);
    CHECK_EQ_INT(events_within(listener, 300), 0);
    close(other);
    set_waiting(0);
    web_push_changes(w);
    CHECK(wait_event(listener, "\"waiting\":0"));
    /* The player's news: only when the status changed, its position
       included. */
    web_push(w);
    CHECK_EQ_INT(events_within(listener, 300), 0);
    player_request(p, QR_CMD_VOLUME, 41);
    CHECK_EQ_INT(events_within(listener, 300), 1);
    web_push(NULL);
    web_push_changes(NULL);
    web_set_advanced(NULL, 1);
}

/* A command of the lists with a body; the HTTP code, the answer in out. */
static int post_body(const char* target, const char* body, char* out, size_t cap)
{
    size_t len = strlen(body);
    char* raw = malloc(len + 512);
    if(!raw)
        return 0;
    snprintf(raw, len + 512,
             "POST %s HTTP/1.1\r\nHost: 192.0.2.10:%d\r\nX-Quran: 1\r\nContent-Type: text/plain\r\n"
             "Content-Length: %zu\r\n\r\n%s",
             target, g_port, len, body);
    exchange(raw, out, cap);
    free(raw);
    return code_of(out);
}

static int queue_is(const char* want)
{
    return asked(g_queue, want);
}

/* Off, the lists' routes are refused, whatever they ask, after the checks
   every command passes. */
static void lists_off(void)
{
    static char out[65536];
    CHECK_EQ_INT(request("GET", "/api/catalog", NULL, out, sizeof(out)), 403);
    CHECK_EQ_INT(request("GET", "/api/files", NULL, out, sizeof(out)), 403);
    CHECK_EQ_INT(post_body("/api/play?start=0", "test-a:1", out, sizeof(out)), 403);
    CHECK(queue_is(""));
    CHECK_EQ_INT(command("/api/download?id=test-a&s=1"), 403);
    CHECK_EQ_INT(command("/api/cancel?all=1"), 403);
    CHECK_EQ_INT(command("/api/favourite?id=test-a&s=1&on=1"), 403);
    CHECK(asked(g_downloaded, "") && asked(g_cancelled, "") && asked(g_favoured, ""));
    CHECK_EQ_INT(request("POST", "/api/favourite?id=test-a&s=1&on=1", NULL, out, sizeof(out)), 403);
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"advanced\":0,") != NULL);
}

/* The catalog: the surahs and the recitations, built once per catalog,
   answered 304 to its tag. */
static void lists_catalog(void)
{
    static char out[65536];
    char raw[512], etag[64] = "";
    CHECK_EQ_INT(request("GET", "/api/catalog", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "Cache-Control: no-cache\r\n") != NULL);
    const char* tag = strstr(out, "ETag: \"");
    CHECK(tag != NULL);
    if(tag)
        sscanf(tag + 6, "%63s", etag);
    CHECK(strlen(etag) == 18);
    CHECK(strstr(out, "\r\n\r\n{\"surahs\":[[\"Al-Fatihah\",\"\xd8\xa7\xd9\x84\xd9\x81\xd8\xa7\xd8\xaa\xd8\xad\xd8\xa9\","
                      "\"The Opener\",7,0],") != NULL);
    CHECK(strstr(out, ",[\"An-Nas\",") != NULL);
    CHECK(strstr(out, "],\"recitations\":[{\"id\":\"test-a\"}]}") != NULL);
    snprintf(raw, sizeof(raw), "If-None-Match: %s\r\n", etag);
    CHECK_EQ_INT(request("GET", "/api/catalog", raw, out, sizeof(out)), 304);
    CHECK(strstr(out, "recitations") == NULL);
    CHECK(strstr(out, "Content-Length") == NULL);
    CHECK_EQ_INT(request("GET", "/api/catalog", "If-None-Match: \"0000000000000000\"\r\n", out, sizeof(out)), 200);
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_catalog_builds, 1);
    pthread_mutex_unlock(&g_lock);
    /* A new catalog: built again, under another tag. */
    set_list(WEB_LIST_CATALOG, "[{\"id\":\"test-b\"}]");
    CHECK_EQ_INT(request("GET", "/api/catalog", raw, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"recitations\":[{\"id\":\"test-b\"}]}") != NULL);
    CHECK(strstr(out, etag) == NULL);
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_catalog_builds, 2);
    pthread_mutex_unlock(&g_lock);
    CHECK_EQ_INT(request("GET", "/api/files", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\r\n\r\n{\"seq\":1,\"files\":[[\"test-a\",1,5000]]}") != NULL);
}

/* The commands of the lists: each id a recitation's, each surah in range,
   the recitation known where it must be. */
static void lists_commands(struct player* p)
{
    static char out[65536];
    static const char* const kBadIds[] = {"..", "..%2F..", "a/b", "A", "a_b", "", "a%00", "a.mp3"};
    char target[256];
    for(size_t i = 0; i < sizeof(kBadIds) / sizeof(kBadIds[0]); i++)
    {
        snprintf(target, sizeof(target), "/api/download?id=%s&s=1", kBadIds[i]);
        CHECK_EQ_INT(command(target), 400);
        snprintf(target, sizeof(target), "/api/favourite?id=%s&s=1&on=0", kBadIds[i]);
        CHECK_EQ_INT(command(target), 400);
        snprintf(target, sizeof(target), "/api/cancel?id=%s&s=1", kBadIds[i]);
        CHECK_EQ_INT(command(target), 400);
    }
    char longest[80];
    memset(longest, 'a', 64);
    longest[64] = 0;
    snprintf(target, sizeof(target), "/api/download?id=%s&s=1", longest);
    CHECK_EQ_INT(command(target), 400);
    static const char* const kBadSurahs[] = {"115", "-1", "x", "1x", "", "99999999999999999999"};
    for(size_t i = 0; i < sizeof(kBadSurahs) / sizeof(kBadSurahs[0]); i++)
    {
        snprintf(target, sizeof(target), "/api/download?id=test-b&s=%s", kBadSurahs[i]);
        CHECK_EQ_INT(command(target), 400);
    }
    CHECK_EQ_INT(command("/api/download?id=test-b"), 400);
    CHECK_EQ_INT(command("/api/favourite?id=test-b&s=1&on=2"), 400);
    CHECK_EQ_INT(command("/api/favourite?id=test-b&s=1"), 400);
    CHECK_EQ_INT(command("/api/cancel?all=2"), 400);
    CHECK(asked(g_downloaded, "") && asked(g_cancelled, "") && asked(g_favoured, ""));

    /* Downloads: a surah the recitation has, or every one; not one it
       lacks, nor one of a recitation in no repository. */
    CHECK_EQ_INT(command("/api/download?id=test-a&s=4"), 404);
    CHECK_EQ_INT(command("/api/download?id=gone-one&s=1"), 404);
    CHECK_EQ_INT(command("/api/download?id=test-a&s=2"), 204);
    CHECK(asked(g_downloaded, "test-a:2"));
    CHECK_EQ_INT(command("/api/download?id=test-b&s=0"), 204);
    CHECK(asked(g_downloaded, "test-b:0"));
    /* Cancelled: even one of a recitation that left the repositories. */
    CHECK_EQ_INT(command("/api/cancel?id=gone-one&s=3"), 204);
    CHECK(asked(g_cancelled, "gone-one:3"));
    CHECK_EQ_INT(command("/api/cancel?all=1"), 204);
    CHECK(asked(g_cancelled, "*"));
    /* Favourites: added when known, removed always; 0 is the reciter. */
    CHECK_EQ_INT(command("/api/favourite?id=gone-one&s=1&on=1"), 404);
    CHECK_EQ_INT(command("/api/favourite?id=gone-one&s=1&on=0"), 204);
    CHECK(asked(g_favoured, "gone-one:1=0"));
    CHECK_EQ_INT(command("/api/favourite?id=test-a&s=2&on=1"), 204);
    CHECK(asked(g_favoured, "test-a:2=1"));
    CHECK_EQ_INT(command("/api/favourite?s=0&on=1&id=test-b"), 204);
    CHECK(asked(g_favoured, "test-b:0=1"));
    /* Another site's page: refused before anything. */
    CHECK_EQ_INT(request("POST", "/api/favourite?id=test-a&s=3&on=1", "X-Quran: 1\r\nOrigin: http://evil.example\r\n",
                         out, sizeof(out)),
                 403);
    CHECK(asked(g_favoured, "test-b:0=1"));

    /* A play: the queue in the body, every line a track, played from its
       track start. */
    CHECK_EQ_INT(post_body("/api/play?start=3", "test-a:1\ntest-a:2\ntest-b:114", out, sizeof(out)), 400);
    CHECK_EQ_INT(post_body("/api/play?start=-1", "test-a:1", out, sizeof(out)), 400);
    CHECK_EQ_INT(post_body("/api/play", "test-a:1", out, sizeof(out)), 400);
    static const char* const kBadQueues[] = {"",           "test-a:0",       "test-a:115",       "../x:1",
                                             "test-a",     "test-a:1\n\ntest-a:2", "test-a:1\r\ntest-a:2", "test-a:01x",
                                             "Test-A:1",   ":1",             "test-a:1:2",       "test-a:1234"};
    for(size_t i = 0; i < sizeof(kBadQueues) / sizeof(kBadQueues[0]); i++)
    {
        int code = post_body("/api/play?start=0", kBadQueues[i], out, sizeof(out));
        if(code != 400)
            fprintf(stderr, "queue taken: \"%s\"\n", kBadQueues[i]);
        CHECK_EQ_INT(code, 400);
    }
    CHECK(queue_is(""));
    /* A queue of more than SESSION_QUEUE_MAX tracks, and a body past the
       largest one, are refused; one without a length too. */
    char* many = malloc(1025 * 10 + 1);
    many[0] = 0;
    for(int i = 0; i < 1025; i++)
        strcat(many, i ? "\ntest-b:1" : "test-b:1");
    CHECK_EQ_INT(post_body("/api/play?start=0", many, out, sizeof(out)), 400);
    many[strlen(many) - 9] = 0; /* 1024 */
    CHECK_EQ_INT(post_body("/api/play?start=1023", many, out, sizeof(out)), 204);
    free(many);
    char raw[512];
    snprintf(raw, sizeof(raw),
             "POST /api/play?start=0 HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-Quran: 1\r\nContent-Length: 80000\r\n\r\n",
             g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 413);
    snprintf(raw, sizeof(raw), "POST /api/play?start=0 HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-Quran: 1\r\n\r\n", g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 411);

    /* The queue sent in two parts, the second a while after the head. */
    int fd = inet_connect_local(g_port);
    CHECK(fd >= 0);
    snprintf(raw, sizeof(raw),
             "POST /api/play?start=1 HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-Quran: 1\r\nContent-Length: 28\r\n\r\n"
             "test-a:3\n",
             g_port);
    net_send_all(fd, raw, strlen(raw));
    usleep(200000);
    net_send_all(fd, "test-b:18\ntest-b:19", 19);
    inet_recv_timeout(fd, 5000);
    ssize_t got = recv(fd, out, sizeof(out) - 1, 0);
    out[got > 0 ? got : 0] = 0;
    close(fd);
    CHECK_EQ_INT(code_of(out), 204);
    CHECK(queue_is("test-a:3\ntest-b:18\ntest-b:19"));
    /* The player plays the queue from its track 1. */
    CHECK(wait_for(p, playing));
    struct qr_status st;
    player_status(p, &st);
    CHECK_EQ_INT(st.queue_index, 1);
    CHECK_EQ_INT(command("/api/stop"), 204);
    CHECK(wait_for(p, stopped));
}

/* The lists come on: the pages are told, and sent each list at once; a
   page that comes then gets them all, the others nothing again. */
static void lists_on(struct web* w, int listener)
{
    web_set_advanced(w, 1);
    CHECK(wait_event(listener, "\"advanced\":1"));
    CHECK(wait_event(listener, "event: catalog\ndata: {\"seq\":1}\n\n"));
    CHECK(wait_event(listener, "event: favourites\ndata: {\"surahs\":[],\"reciters\":[]}\n\n"));
    CHECK(wait_event(listener, "event: files\ndata: {\"seq\":1}\n\n"));
    CHECK(wait_event(listener, "event: jobs\ndata: []\n\n"));
    CHECK(wait_event(listener, "event: recent\ndata: []\n\n"));
    CHECK_EQ_INT(events_within(listener, 300), 0);
    int other = open_listener();
    CHECK(other >= 0);
    size_t at = g_events_n;
    g_events_n = 0;
    listen_for(other, 300);
    CHECK(strstr(g_events, "\"advanced\":1") != NULL);
    CHECK(strstr(g_events, "event: favourites\n") != NULL);
    CHECK(strstr(g_events, "event: catalog\n") != NULL);
    g_events_n = at;
    g_events[at] = 0;
    close(other);
    CHECK_EQ_INT(events_within(listener, 300), 0);
}

/* Each list goes out again only when it changed, the long ones by their
   number; the player's news carry none. Off, the pages are told, and the
   lists no longer go out. */
static void lists_changes(struct player* p, struct web* w, int listener)
{
    /* The last play of lists_commands() ended. */
    CHECK(wait_event(listener, "\"state\":\"stopped\""));
    set_list(WEB_LIST_FAVOURITES, "{\"surahs\":[[\"test-a\",2,1700000000]],\"reciters\":[\"test-b\"]}");
    web_push_changes(w);
    /* With the catalog lists_catalog() changed. */
    CHECK(wait_event(listener, "event: catalog\ndata: {\"seq\":2}\n\n"));
    CHECK(wait_event(listener, "event: favourites\ndata: {\"surahs\":[[\"test-a\",2,1700000000]],\"reciters\":"
                               "[\"test-b\"]}\n\n"));
    CHECK_EQ_INT(events_within(listener, 300), 0);
    /* A push while no list changed builds none of them. */
    pthread_mutex_lock(&g_lock);
    int favourites = g_builds[WEB_LIST_FAVOURITES], jobs = g_builds[WEB_LIST_JOBS];
    pthread_mutex_unlock(&g_lock);
    set_waiting(1);
    web_push_changes(w);
    CHECK(wait_event(listener, "\"waiting\":1"));
    set_waiting(0);
    web_push_changes(w);
    CHECK(wait_event(listener, "\"waiting\":0"));
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_builds[WEB_LIST_FAVOURITES], favourites);
    CHECK_EQ_INT(g_builds[WEB_LIST_JOBS], jobs);
    pthread_mutex_unlock(&g_lock);
    /* A new number, the same list: nothing. */
    set_list(WEB_LIST_FAVOURITES, "{\"surahs\":[[\"test-a\",2,1700000000]],\"reciters\":[\"test-b\"]}");
    web_push_changes(w);
    CHECK_EQ_INT(events_within(listener, 300), 0);
    set_list(WEB_LIST_JOBS, "[[\"test-b\",5,1,65536,300000]]");
    web_push_changes(w);
    CHECK(wait_event(listener, "event: jobs\ndata: [[\"test-b\",5,1,65536,300000]]\n\n"));
    set_list(WEB_LIST_FILES, "[[\"test-a\",1,5000],[\"test-b\",5,300000]]");
    web_push_changes(w);
    CHECK(wait_event(listener, "event: files\ndata: {\"seq\":2}\n\n"));
    /* The tracks played last go out whole. */
    set_list(WEB_LIST_RECENT, "[[\"test-b\",5,23000,300000],[\"test-a\",1,0,5000]]");
    web_push_changes(w);
    CHECK(wait_event(listener, "event: recent\ndata: [[\"test-b\",5,23000,300000],[\"test-a\",1,0,5000]]\n\n"));
    set_list(WEB_LIST_CATALOG, "[{\"id\":\"test-a\"}]");
    web_push_changes(w);
    CHECK(wait_event(listener, "event: catalog\ndata: {\"seq\":3}\n\n"));
    CHECK_EQ_INT(events_within(listener, 300), 0);
    size_t from = g_events_n;
    player_request(p, QR_CMD_VOLUME, 42);
    CHECK_EQ_INT(events_within(listener, 300), 1);
    CHECK(strstr(g_events + from, "event:") == NULL);

    web_set_advanced(w, 0);
    CHECK(wait_event(listener, "\"advanced\":0"));
    set_list(WEB_LIST_JOBS, "[]");
    web_push_changes(w);
    CHECK_EQ_INT(events_within(listener, 300), 0);
}

/* A page beyond the last one listening takes the place of the oldest,
   which sees its stream end. */
static void many_pages(int listener)
{
    int fds[LISTENERS];
    for(int i = 0; i < LISTENERS; i++)
    {
        fds[i] = open_listener();
        CHECK(fds[i] >= 0);
    }
    CHECK(listen_for(listener, 3000));
    for(int i = 0; i < LISTENERS; i++)
        close(fds[i]);
}

int main(int argc, char** argv)
{
    const char* data = argc > 1 ? argv[1] : "tests/data";
    snprintf(g_track[0], sizeof(g_track[0]), "%s/cbr44.mp3", data);
    snprintf(g_track[1], sizeof(g_track[1]), "%s/s48.mp3", data);
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 20000); /* about real time */
    struct player_settings set = {
        .volume = 70,
        .repeat = QR_REPEAT_OFF,
        .seek_back_s = 15,
        .seek_forward_s = 90,
        .resume = 1,
        .volume_step = 5,
        .scrub_sound = QR_SCRUB_STREAM,
    };
    struct player_tracks tracks = {
        .count = queue_count,
        .open = queue_open,
        .close = queue_close,
        .interrupt = nothing_to_interrupt,
        .resume = nothing_to_interrupt,
    };
    struct player* p;
    CHECK_EQ_INT(player_create(&p, &set, &tracks, on_change, NULL), 0);
    static const struct web_hooks kHooks = {
        .on_settings = on_settings,
        .on_status = on_status,
        .titles = titles,
        .list_seq = list_seq,
        .list_json = list_json,
        .known = known,
        .set_queue = set_queue,
        .download = download,
        .cancel = cancel,
        .favourite = favourite,
    };
    set_list(WEB_LIST_CATALOG, "[{\"id\":\"test-a\"}]");
    set_list(WEB_LIST_FAVOURITES, "{\"surahs\":[],\"reciters\":[]}");
    set_list(WEB_LIST_FILES, "[[\"test-a\",1,5000]]");
    set_list(WEB_LIST_JOBS, "[]");
    set_list(WEB_LIST_RECENT, "[]");
    struct web* w;
    CHECK_EQ_INT(web_start(&w, p, FIRST_PORT, LAST_PORT, &kHooks), 0);
    pthread_mutex_lock(&g_lock);
    g_web = w;
    pthread_mutex_unlock(&g_lock);
    g_port = web_port(w);
    CHECK(g_port >= FIRST_PORT && g_port <= LAST_PORT);
    /* The next port is taken by another server. */
    struct web* other;
    CHECK_EQ_INT(web_start(&other, p, g_port, g_port + 1, &kHooks), 0);
    CHECK_EQ_INT(web_port(other), g_port + 1);
    web_stop(other);

    static char out[65536];
    /* The page and the status before anything played. */
    CHECK_EQ_INT(request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "Content-Type: text/html; charset=utf-8") != NULL);
    CHECK(strstr(out, "<title>Quran</title>") != NULL);
    CHECK(strstr(out, "BackSound") == NULL);
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "{\"state\":\"stopped\",\"waiting\":0,\"surah\":0,\"name\":\"\",\"name_ar\":\"\",\"reciter\":\"\","
                      "\"reading\":\"\",\"index\":-1,\"count\":2,\"duration_ms\":0,\"volume\":70,\"repeat\":0,"
                      "\"error_site\":0,\"seek_back_s\":15,\"seek_forward_s\":90,\"resume\":1,\"volume_step\":5,"
                      "\"scrub_sound\":1,\"lang\":\"en\",\"recitation\":\"\","
                      "\"advanced\":0,\"position_ms\":0}") !=
          NULL);
    page_language();
    CHECK_EQ_INT(request("GET", "/nope", NULL, out, sizeof(out)), 404);
    CHECK_EQ_INT(request("DELETE", "/", NULL, out, sizeof(out)), 405);
    hosts();
    guards(p);
    lists_off();

    int listener = open_listener();
    CHECK(listener >= 0);
    live(p, listener);
    play_and_pause(p);
    pings(p, &kHooks);
    playback_settings(p, listener);
    downloads_news(p, w, listener);
    lists_on(w, listener);
    lists_catalog();
    lists_commands(p);
    lists_changes(p, w, listener);
    slow_clients();
    many_pages(listener);
    close(listener);

    /* Stop with a page still listening and a request half sent: at once,
       and no push may reach the freed server. */
    listener = open_listener();
    CHECK(listener >= 0);
    int half = inet_connect_local(g_port);
    CHECK(half >= 0);
    net_send_all(half, "GET / HTTP/1.1\r\n", 16);
    usleep(100000); /* its thread is reading */
    pthread_mutex_lock(&g_lock);
    g_web = NULL;
    pthread_mutex_unlock(&g_lock);
    long long stop_from = clock_now_ms();
    web_stop(w);
    CHECK(clock_now_ms() - stop_from < 1000);
    CHECK(listen_for(listener, 1000));
    close(half);
    close(listener);
    CHECK(inet_connect_local(g_port) < 0);
    player_destroy(p);
    return check_report("test_web");
}
