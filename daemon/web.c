#include "web.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clock.h"
#include "httpd.h"
#include "i18n.h"
#include "inet.h"
#include "jbuf.h"
#include "net.h"
#include "surah.h"
#include "trace.h"
#include "weblists.h"

/* web/index.html, embedded by tools/embed.py (a 0 follows it). */
extern const char web_page[];
extern const size_t web_page_size;
/* Where the page takes its texts. */
#define TEXTS_MARK "/*QURAN_TEXTS*/null"

#define LISTEN_BACKLOG  8
#define MAX_CONNECTIONS 8    /* requests handled at once */
#define MAX_LISTENERS   8    /* pages receiving the live status */
#define SEND_TIMEOUT_MS 5000 /* per send: a page that stops reading is let go */
/* web_stop() wakes accept() with a connection; tried again while
   descriptors run short (requests ending free theirs). */
#define WAKE_TRIES      50
#define WAKE_RETRY_US   20000
/* A request holds its head on the heap, and a status with its titles. */
#define THREAD_STACK    (64 * 1024)
/* A seek moves by less than a day. */
#define MAX_SEEK_MS     (24 * 3600 * 1000L)
/* A title, a reciter's name or a reading. */
#define TITLE_MAX       256
/* A riwaya's or a style's slug. */
#define WORD_MAX        64

/* What the pusher owes the pages. */
#define PUSH_SHOWN  1u /* the status, when what the pages show changed (the position aside) */
#define PUSH_PLAYER 2u /* the status, when anything in it changed, the position included */
#define PUSH_LISTS  4u /* with the lists, each list whose number changed */

/* A page receiving the live status, and what it was sent last: each page
   is sent only what is new to it, so that a page that comes, or comes
   back, costs the others nothing. */
struct listener
{
    int fd;
    uint64_t view, whole; /* digests of its last status, without its position and whole */
    long long sent_ms;    /* when it was last sent the status or a ping (clock_now_ms()) */
    struct weblists_seen lists;
};

struct web
{
    int fd;
    int port;
    pthread_t thread; /* accepts the connections */
    pthread_t pusher; /* sends the live status */
    struct player* player;
    struct web_hooks hooks;
    struct weblists_events lists; /* the pusher's own */
    struct weblists_cache cache;  /* under its own lock */

    pthread_mutex_t lock; /* the fields below */
    pthread_cond_t idle;  /* connections reached 0 */
    pthread_cond_t wake;  /* due set, or quitting */
    int connections;
    /* The requests' sockets (-1: free), shut down by web_stop(); a number
       leaves the table before its socket is closed. */
    int conn_fd[MAX_CONNECTIONS];
    int quitting;
    struct listener listener[MAX_LISTENERS]; /* oldest first */
    int nlisteners;
    unsigned due; /* PUSH_*, from the pusher */
    int advanced; /* the app's lists are on (web_set_advanced()); read without the lock too */
    int ping_ms;  /* web_hooks.ping_ms, or WEB_PING_MS */
};

struct conn
{
    struct web* w;
    int fd;
    int slot;    /* in conn_fd */
    char ip[16]; /* the client's address, for the trace */
};

/* ------------------------------------------------------------------ */
/* JSON                                                                */

/* A riwaya's or a style's label in language lang: its text, else the
   slug with a capital, as the app shows it (ui_word() in app/ui.c). Keys
   have no hyphen: "duri-kisai" is "riwaya.duri_kisai". */
static const char* word(int lang, const char* prefix, const char* slug, char* buf, size_t n)
{
    char key[WORD_MAX + 16];
    snprintf(key, sizeof(key), "%s.%s", prefix, slug);
    for(char* c = key; *c; c++)
        if(*c == '-')
            *c = '_';
    const char* text = i18n_text(lang, key);
    if(strcmp(text, key) != 0)
        return text;
    snprintf(buf, n, "%s", slug);
    if(buf[0] >= 'a' && buf[0] <= 'z')
        buf[0] = (char)(buf[0] - 'a' + 'A');
    for(char* c = buf; *c; c++)
        if(*c == '-')
            *c = ' ';
    return buf;
}

/* "Hafs, Murattal" in language lang, of the album "hafs, murattal"; the
   album as it is when it is not two slugs. */
static void reading(int lang, const char* album, char* out, size_t n)
{
    const char* comma = strstr(album, ", ");
    char riwaya[WORD_MAX], a[WORD_MAX], b[WORD_MAX];
    size_t len = comma ? (size_t)(comma - album) : 0;
    if(!comma || len >= sizeof(riwaya))
    {
        snprintf(out, n, "%s", album);
        return;
    }
    memcpy(riwaya, album, len);
    riwaya[len] = 0;
    snprintf(out, n, i18n_text(lang, "reciter.reading"), word(lang, "riwaya", riwaya, a, sizeof(a)),
             word(lang, "style", comma + 2, b, sizeof(b)));
}

/* What plays, as the page reads it, the position last: the length before
   the position, which web_push_changes() compares. */
static size_t status_json(struct web* w, struct jbuf* b)
{
    struct qr_status st;
    memset(&st, 0, sizeof(st));
    player_status(w->player, &st);
    if(w->hooks.on_status)
        w->hooks.on_status(&st);
    int lang = i18n_in_use();
    static const char* const kState[] = {"stopped", "playing", "paused", "opening"};
    jb_fmt(b, "{\"state\":\"%s\",\"waiting\":%u", st.state < 4 ? kState[st.state] : "stopped", st.waiting ? 1u : 0u);
    unsigned surah = st.surah <= SURAH_COUNT ? st.surah : 0;
    char title[TITLE_MAX], reciter[TITLE_MAX], album[TITLE_MAX], read[TITLE_MAX];
    reciter[0] = read[0] = 0;
    if(surah && w->hooks.titles &&
       w->hooks.titles(st.queue_index, title, sizeof(title), reciter, sizeof(reciter), album, sizeof(album)) == 0)
        reading(lang, album, read, sizeof(read));
    jb_fmt(b, ",\"surah\":%u,\"name\":", surah);
    jb_str(b, surah ? surahs[surah].name : "");
    jb_raw(b, ",\"name_ar\":");
    jb_str(b, surah ? surahs[surah].name_ar : "");
    jb_raw(b, ",\"reciter\":");
    jb_str(b, reciter);
    jb_raw(b, ",\"reading\":");
    jb_str(b, read);
    jb_fmt(b, ",\"index\":%d,\"count\":%u,\"duration_ms\":%lld,\"volume\":%u,\"repeat\":%u,\"error_site\":%u",
           st.queue_index, st.queue_length, (long long)st.duration_ms, st.volume, st.repeat, st.error_site);
    jb_fmt(b, ",\"seek_back_s\":%u,\"seek_forward_s\":%u,\"resume\":%u,\"volume_step\":%u,\"scrub_sound\":%u", st.seek_back_s,
           st.seek_forward_s, st.resume, st.volume_step, st.scrub_sound);
    jb_fmt(b, ",\"lang\":\"%s\",\"recitation\":", i18n_langs[lang].code);
    jb_str(b, surah ? st.recitation : "");
    jb_fmt(b, ",\"advanced\":%d", __atomic_load_n(&w->advanced, __ATOMIC_RELAXED));
    size_t view = b->n;
    jb_fmt(b, ",\"position_ms\":%lld}", (long long)st.position_ms);
    return view;
}

/* The keys of the page's texts: its own, and the app's it shows the lists
   with. */
static const char* const kTextPrefixes[] = {"page.",  "tab.",  "riwaya.", "style.", "reciter.", "surahs.", "state.",
                                            "menu.",  "unit.", "list.",   "order.", "empty.",   "recent.", "filter."};

static int page_text(const char* key)
{
    for(size_t k = 0; k < sizeof(kTextPrefixes) / sizeof(kTextPrefixes[0]); k++)
        if(!strncmp(key, kTextPrefixes[k], strlen(kTextPrefixes[k])))
            return 1;
    return 0;
}

/* The page's texts in the language in use, English where it lacks one. */
static void strings_json(struct jbuf* b)
{
    int lang = i18n_in_use();
    jb_fmt(b, "{\"lang\":\"%s\",\"rtl\":%d,\"texts\":{", i18n_langs[lang].code, i18n_langs[lang].rtl);
    const char* sep = "";
    for(size_t i = 0; i < i18n_key_count; i++)
    {
        if(!page_text(i18n_keys[i]))
            continue;
        jb_raw(b, sep);
        jb_str(b, i18n_keys[i]);
        jb_raw(b, ":");
        jb_str(b, i18n_text(lang, i18n_keys[i]));
        sep = ",";
    }
    jb_raw(b, "}}");
}

/* The page, its texts in the language in use in place of TEXTS_MARK: it
   shows in that language from the start. */
static void page_html(struct jbuf* b)
{
    const char* mark = strstr(web_page, TEXTS_MARK);
    if(!mark)
    {
        jb_put(b, web_page, web_page_size);
        return;
    }
    jb_put(b, web_page, (size_t)(mark - web_page));
    strings_json(b);
    const char* rest = mark + strlen(TEXTS_MARK);
    jb_put(b, rest, web_page_size - (size_t)(rest - web_page));
}

/* ------------------------------------------------------------------ */
/* Live status                                                         */

static void drop_listener(struct web* w, int i)
{
    close(w->listener[i].fd);
    memmove(&w->listener[i], &w->listener[i + 1], sizeof(w->listener[0]) * (size_t)(w->nlisteners - i - 1));
    w->nlisteners--;
}

/* Sends one event to a page without waiting: 0, or -1 when it is gone or
   behind (it reconnects). */
static int send_event(int fd, const struct jbuf* b)
{
    return send(fd, b->p, b->n, NET_MSG_DONTWAIT | NET_MSG_NOSIGNAL) == (ssize_t)b->n ? 0 : -1;
}

/* The status as an event into b, with the digests of its part before the
   position and of the whole. 0, or -1 when it could not be built. */
static int status_event(struct web* w, struct jbuf* b, uint64_t* view, uint64_t* whole)
{
    size_t from = b->n;
    jb_raw(b, "data: ");
    size_t before = status_json(w, b);
    jb_raw(b, "\n\n");
    if(b->failed)
        return -1;
    *view = jb_digest(b->p + from, before - from);
    *whole = jb_digest(b->p + from, b->n - from);
    return 0;
}

/* Under lock: what page l lacks of the status (when built) and of the
   lists (with lists), sent; -1 when it is gone. */
static int bring_up_to_date(struct web* w, struct listener* l, const struct jbuf* status, int player,
                            uint64_t view, uint64_t whole, int lists)
{
    if(status && (player ? whole != l->whole : view != l->view))
    {
        if(send_event(l->fd, status) != 0)
            return -1;
        l->view = view;
        l->whole = whole;
        l->sent_ms = clock_now_ms();
    }
    return lists ? weblists_send_new(&w->lists, &l->lists, l->fd) : 0;
}

/* Builds and sends what is due, away from the threads that ask for it
   (the audio thread among them). Pushes asked for meanwhile make one.
   Each page is sent the status when it differs from the last one it was
   sent: as a whole for the player's news (a moving position makes it new
   once a second), without the position for the downloads' news; so a
   push asked for twice while nothing changed sends nothing the second
   time, and a page that joins does not make the others be sent what they
   have. */
/* Under lock: a "ping" to each page sent nothing for ping_ms; those gone
   are let go. */
static void ping_quiet_pages(struct web* w)
{
    static char ping[] = "event: ping\ndata: 1\n\n";
    static const struct jbuf kPing = {ping, sizeof(ping) - 1, sizeof(ping), 0};
    long long now = clock_now_ms();
    for(int i = 0; i < w->nlisteners;)
    {
        struct listener* l = &w->listener[i];
        if(now - l->sent_ms < w->ping_ms)
            i++;
        else if(send_event(l->fd, &kPing) == 0)
        {
            l->sent_ms = now;
            i++;
        }
        else
            drop_listener(w, i);
    }
}

static void* push_main(void* arg)
{
    struct web* w = arg;
    pthread_mutex_lock(&w->lock);
    for(;;)
    {
        /* Woken by a push, or to ping the quiet pages. */
        while(!w->quitting && !w->due)
        {
            struct timespec until;
            clock_deadline_in(&until, w->ping_ms);
            if(pthread_cond_timedwait(&w->wake, &w->lock, &until) == ETIMEDOUT)
                break;
        }
        if(w->quitting)
            break;
        ping_quiet_pages(w);
        if(!w->due)
            continue;
        unsigned due = w->due;
        w->due = 0;
        int lists = w->advanced && (due & PUSH_LISTS);
        pthread_mutex_unlock(&w->lock);
        struct jbuf b = {0};
        uint64_t view = 0, whole = 0;
        int built = (due & (PUSH_SHOWN | PUSH_PLAYER)) && status_event(w, &b, &view, &whole) == 0;
        if(lists)
            weblists_refresh(&w->lists, &w->hooks);
        pthread_mutex_lock(&w->lock);
        for(int i = 0; i < w->nlisteners;)
        {
            if(bring_up_to_date(w, &w->listener[i], built ? &b : NULL, (due & PUSH_PLAYER) != 0, view, whole,
                                lists) == 0)
                i++;
            else
                drop_listener(w, i);
        }
        free(b.p);
    }
    pthread_mutex_unlock(&w->lock);
    return NULL;
}

/* Under lock. */
static void ask_push_locked(struct web* w, unsigned what)
{
    if(w->nlisteners && (what & ~w->due))
    {
        w->due |= what;
        pthread_cond_signal(&w->wake);
    }
}

static void ask_push(struct web* w, unsigned what)
{
    if(!w)
        return;
    pthread_mutex_lock(&w->lock);
    ask_push_locked(w, what);
    pthread_mutex_unlock(&w->lock);
}

void web_push(struct web* w)
{
    ask_push(w, PUSH_PLAYER);
}

void web_push_changes(struct web* w)
{
    ask_push(w, PUSH_SHOWN | PUSH_LISTS);
}

void web_set_advanced(struct web* w, int on)
{
    if(!w)
        return;
    pthread_mutex_lock(&w->lock);
    __atomic_store_n(&w->advanced, on != 0, __ATOMIC_RELAXED);
    /* Turned on again, every list goes out again. */
    for(int i = 0; i < w->nlisteners; i++)
        w->listener[i].lists.known = 0;
    ask_push_locked(w, PUSH_SHOWN | PUSH_LISTS);
    pthread_mutex_unlock(&w->lock);
}

/* GET /api/events: the stream stays open; the connection's thread ends
   and the connection is kept as a listener, its socket leaving conn_fd
   (slot) as it joins the listeners, which may close it. It is sent the
   status and, with the lists, every list at once; what changed between
   them and now goes out at the next push, asked for here. Returns 1 when
   kept. */
static int start_listener(struct web* w, int fd, int slot)
{
    static const char kHead[] = "HTTP/1.1 200 OK\r\n"
                                "Content-Type: text/event-stream\r\n"
                                "Cache-Control: no-store\r\n"
                                "X-Content-Type-Options: nosniff\r\n"
                                "Connection: keep-alive\r\n\r\n"
                                "retry: 2000\n\n";
    struct listener l;
    memset(&l, 0, sizeof(l));
    l.fd = fd;
    l.sent_ms = clock_now_ms();
    struct jbuf b = {0};
    jb_put(&b, kHead, sizeof(kHead) - 1);
    int kept = 0;
    int built = status_event(w, &b, &l.view, &l.whole) == 0;
    if(built && __atomic_load_n(&w->advanced, __ATOMIC_RELAXED))
        weblists_first(&w->hooks, &b, &l.lists);
    if(built && !b.failed && net_send_all(fd, b.p, b.n) == 0)
    {
        pthread_mutex_lock(&w->lock);
        if(!w->quitting)
        {
            if(w->nlisteners == MAX_LISTENERS)
                drop_listener(w, 0); /* the oldest page */
            w->listener[w->nlisteners++] = l;
            w->conn_fd[slot] = -1;
            ask_push_locked(w, PUSH_PLAYER | PUSH_LISTS);
            kept = 1;
        }
        pthread_mutex_unlock(&w->lock);
    }
    free(b.p);
    return kept;
}

/* ------------------------------------------------------------------ */
/* Requests                                                            */

static void save_settings(struct web* w)
{
    struct player_settings set;
    player_get_settings(w->player, &set);
    if(w->hooks.on_settings)
        w->hooks.on_settings(&set);
}

/* A setting of the player: value of name in query, from min to max, set
   by command and saved. The HTTP code. */
static int setting(struct web* w, uint32_t command, const char* query, const char* name, long min, long max)
{
    long v;
    if(httpd_query_long(query, name, &v) != 0 || v < min || v > max)
        return 400;
    player_request(w->player, command, (int32_t)v);
    save_settings(w);
    return 204;
}

/* One jump of seek_steps: *s keeps its value when the query does not name
   it. 0, or -1 when it does with a value out of range. */
static int seek_step(const char* query, const char* name, uint32_t* s)
{
    long v;
    if(!httpd_query_has(query, name))
        return 0;
    if(httpd_query_long(query, name, &v) != 0 || v < QR_SEEK_STEP_MIN || v > QR_SEEK_STEP_MAX)
        return -1;
    *s = (uint32_t)v;
    return 0;
}

/* POST /api/seek_steps?back=N&forward=N, either or both. */
static int seek_steps(struct web* w, const char* query)
{
    struct qr_status st;
    player_status(w->player, &st);
    uint32_t back = st.seek_back_s, forward = st.seek_forward_s;
    if(!httpd_query_has(query, "back") && !httpd_query_has(query, "forward"))
        return 400;
    if(seek_step(query, "back", &back) != 0 || seek_step(query, "forward", &forward) != 0)
        return 400;
    player_request(w->player, QR_CMD_SEEK_STEPS, (int32_t)(back | forward << 16));
    save_settings(w);
    return 204;
}

/* POST /api/<name>?<query>: the HTTP code. */
static int command(struct web* w, const char* name, const char* query)
{
    long v;
    if(!strcmp(name, "toggle"))
        player_request(w->player, QR_CMD_TOGGLE_PAUSE, 0);
    else if(!strcmp(name, "pause"))
    {
        /* What the page's button showed: on=1 pauses, on=0 plays on. */
        if(httpd_query_long(query, "on", &v) != 0 || (v != 0 && v != 1))
            return 400;
        player_request(w->player, v ? QR_CMD_PAUSE : QR_CMD_PLAY, 0);
    }
    else if(!strcmp(name, "stop"))
        player_request(w->player, QR_CMD_STOP, 0);
    else if(!strcmp(name, "skip"))
    {
        if(httpd_query_long(query, "d", &v) != 0 || (v != 1 && v != -1))
            return 400;
        player_request(w->player, QR_CMD_SKIP, (int32_t)v);
    }
    else if(!strcmp(name, "seek"))
    {
        if(httpd_query_long(query, "ms", &v) != 0 || v < -MAX_SEEK_MS || v > MAX_SEEK_MS)
            return 400;
        player_request(w->player, QR_CMD_SEEK, (int32_t)v);
    }
    else if(!strcmp(name, "volume"))
        return setting(w, QR_CMD_VOLUME, query, "v", 0, 100);
    else if(!strcmp(name, "repeat"))
        return setting(w, QR_CMD_REPEAT, query, "r", QR_REPEAT_OFF, QR_REPEAT_QUEUE);
    else if(!strcmp(name, "resume"))
        return setting(w, QR_CMD_RESUME, query, "on", 0, 1);
    else if(!strcmp(name, "seek_steps"))
        return seek_steps(w, query);
    else if(!strcmp(name, "volume_step"))
        return setting(w, QR_CMD_VOLUME_STEP, query, "v", QR_VOLUME_STEP_MIN, QR_VOLUME_STEP_MAX);
    else if(!strcmp(name, "scrub_sound"))
        return setting(w, QR_CMD_SCRUB_SOUND, query, "s", QR_SCRUB_SILENCE, QR_SCRUB_COUNT - 1);
    else
        return 404;
    return 204;
}

static int advanced(struct web* w)
{
    return __atomic_load_n(&w->advanced, __ATOMIC_RELAXED);
}

/* Returns 1 when the connection became a listener. */
static int get(struct web* w, int fd, int slot, const char* ip, const char* head, const char* target)
{
    struct jbuf b = {0};
    if(!strcmp(target, "/api/catalog") || !strcmp(target, "/api/files"))
    {
        if(!advanced(w))
            httpd_refuse(fd, 403, ip, "the page's lists are off");
        else
            weblists_get(&w->cache, &w->hooks, fd, head, target);
    }
    else if(!strcmp(target, "/"))
    {
        char agent[256];
        int rc = httpd_header(head, "User-Agent", agent, sizeof(agent));
        trace("web: page sent to %s (%s)", ip, rc == 0 ? agent : rc == -1 ? "no user agent" : "long user agent");
        page_html(&b);
        httpd_respond_jbuf(fd, 200, "text/html; charset=utf-8", &b);
    }
    else if(!strcmp(target, "/api/status"))
    {
        status_json(w, &b);
        httpd_respond_jbuf(fd, 200, "application/json", &b);
    }
    else if(!strcmp(target, "/api/strings"))
    {
        strings_json(&b);
        httpd_respond_jbuf(fd, 200, "application/json", &b);
    }
    else if(!strcmp(target, "/api/events"))
        return start_listener(w, fd, slot);
    else
        httpd_respond_code(fd, 404);
    return 0;
}

/* A command of the lists; the queue of a play comes in the body. */
static void list_command(struct web* w, int fd, const char* ip, const char* head, int head_len, size_t got,
                         const char* name, const char* query)
{
    if(!advanced(w))
    {
        httpd_refuse(fd, 403, ip, "the page's lists are off");
        return;
    }
    char* body = NULL;
    if(!strcmp(name, "play"))
    {
        size_t len;
        int code;
        body = httpd_read_body(fd, head, head_len, got, WEBLISTS_BODY_MAX, &len, &code);
        if(!body)
        {
            if(code)
                httpd_refuse(fd, code, ip, "queue not received");
            return;
        }
    }
    httpd_respond_code(fd, weblists_command(&w->hooks, w->player, name, query, body));
    free(body);
}

static void post(struct web* w, int fd, const char* ip, const char* head, int head_len, size_t got, const char* host,
                 const char* target, const char* query)
{
    char mark[8];
    if(strncmp(target, "/api/", 5) != 0)
        httpd_respond_code(fd, 404);
    else if(httpd_header(head, "X-Quran", mark, sizeof(mark)) != 0 || strcmp(mark, "1") != 0)
        httpd_refuse(fd, 403, ip, "command without the X-Quran header");
    else if(!httpd_origin_allowed(head, host))
        httpd_refuse(fd, 403, ip, "command from the page of another site");
    else if(weblists_is_command(target + 5))
        list_command(w, fd, ip, head, head_len, got, target + 5, query);
    else
        httpd_respond_code(fd, command(w, target + 5, query));
}

/* Handles one request; returns 1 when the connection became a listener. */
static int serve(struct web* w, int fd, int slot, const char* ip)
{
    int first = httpd_peek_first(fd);
    if(first == HTTPD_HEAD_LATE)
        httpd_refuse(fd, 408, ip, "request not received in time");
    if(first < 0)
        return 0;
    if(first == HTTPD_TLS_HANDSHAKE)
    {
        httpd_refuse_tls(fd, ip);
        return 0;
    }
    char* head = malloc(HTTPD_MAX_REQUEST);
    if(!head)
        return 0;
    int kept = 0;
    size_t got = 0;
    int n = httpd_read_head(fd, head, HTTPD_MAX_REQUEST, &got);
    if(n == HTTPD_HEAD_TOO_BIG)
        httpd_refuse(fd, 431, ip, "headers too long");
    else if(n == HTTPD_HEAD_LATE)
        httpd_refuse(fd, 408, ip, "request not received in time");
    if(n <= 0)
        goto done;
    char method[HTTPD_MAX_METHOD], target[HTTPD_MAX_TARGET], host[128];
    int bad = httpd_request_line(head, method, sizeof(method), target, sizeof(target));
    if(bad)
    {
        httpd_refuse(fd, bad, ip, "malformed request line");
        goto done;
    }
    int rc = httpd_header(head, "Host", host, sizeof(host));
    if(rc != 0 || !httpd_host_allowed(host))
    {
        httpd_refuse(fd, 403, ip, rc == -1 ? "no Host" : rc == -2 ? "Host too long" : "Host is a name, not an address");
        goto done;
    }
    char* query = strchr(target, '?');
    if(query)
        *query++ = 0;
    if(!strcmp(method, "GET"))
        kept = get(w, fd, slot, ip, head, target);
    else if(!strcmp(method, "POST"))
        post(w, fd, ip, head, n, got, host, target, query ? query : "");
    else
        httpd_refuse(fd, 405, ip, "method other than GET and POST");
done:
    free(head);
    return kept;
}

static void* conn_main(void* arg)
{
    struct conn c = *(struct conn*)arg;
    free(arg);
    int kept = serve(c.w, c.fd, c.slot, c.ip);
    pthread_mutex_lock(&c.w->lock);
    /* A kept connection left conn_fd already: its slot may hold another
       connection's socket by now. */
    if(!kept)
    {
        c.w->conn_fd[c.slot] = -1;
        close(c.fd);
    }
    if(--c.w->connections == 0)
        pthread_cond_broadcast(&c.w->idle);
    pthread_mutex_unlock(&c.w->lock);
    return NULL;
}

/* A free slot of conn_fd, under w->lock; -1 when every one is taken. */
static int free_slot(const struct web* w)
{
    for(int i = 0; i < MAX_CONNECTIONS; i++)
        if(w->conn_fd[i] < 0)
            return i;
    return -1;
}

/* A detached thread for the connection fd in slot; -1 when there is
   none, the slot then freed and fd closed. */
static int start_conn(struct web* w, int fd, int slot, const char* ip)
{
    struct conn* c = malloc(sizeof(*c));
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, THREAD_STACK);
    if(c)
    {
        c->w = w;
        c->fd = fd;
        c->slot = slot;
        memcpy(c->ip, ip, sizeof(c->ip));
    }
    int rc = c && pthread_create(&th, &attr, conn_main, c) == 0 ? 0 : -1;
    pthread_attr_destroy(&attr);
    if(rc == 0)
        return 0;
    free(c);
    pthread_mutex_lock(&w->lock);
    w->conn_fd[slot] = -1;
    close(fd);
    if(--w->connections == 0)
        pthread_cond_broadcast(&w->idle);
    pthread_mutex_unlock(&w->lock);
    return -1;
}

static void* accept_main(void* arg)
{
    struct web* w = arg;
    for(;;)
    {
        struct inet_addr4 peer;
        socklen_t peer_len = sizeof(peer);
        int fd = accept(w->fd, (struct sockaddr*)&peer, &peer_len);
        char ip[16] = "?";
        if(fd >= 0)
            inet_ip_text(inet_order32(peer.sin_addr), ip, sizeof(ip));
        pthread_mutex_lock(&w->lock);
        int quitting = w->quitting;
        int slot = free_slot(w);
        int busy = slot < 0;
        if(fd >= 0 && !quitting && !busy)
        {
            w->conn_fd[slot] = fd;
            w->connections++;
        }
        pthread_mutex_unlock(&w->lock);
        if(quitting)
        {
            if(fd >= 0)
                close(fd);
            break;
        }
        if(fd < 0)
        {
            if(errno != EINTR && errno != ECONNABORTED)
                usleep(100000); /* a lasting error must not spin */
            continue;
        }
        if(busy)
        {
            trace("web: %d requests under way, connection from %s closed", MAX_CONNECTIONS, ip);
            close(fd);
            continue;
        }
        inet_send_timeout(fd, SEND_TIMEOUT_MS);
        start_conn(w, fd, slot, ip);
    }
    return NULL;
}

/* A thread of the page's, joinable, with a small stack: 0, or -1. */
static int start_thread(pthread_t* th, void* (*fn)(void*), struct web* w)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, THREAD_STACK);
    int rc = pthread_create(th, &attr, fn, w);
    pthread_attr_destroy(&attr);
    return rc == 0 ? 0 : -1;
}

static void stop_pusher(struct web* w)
{
    pthread_mutex_lock(&w->lock);
    w->quitting = 1;
    pthread_cond_signal(&w->wake);
    pthread_mutex_unlock(&w->lock);
    pthread_join(w->pusher, NULL);
}

static void destroy(struct web* w)
{
    weblists_cache_free(&w->cache);
    weblists_events_free(&w->lists);
    pthread_cond_destroy(&w->wake);
    pthread_cond_destroy(&w->idle);
    pthread_mutex_destroy(&w->lock);
    free(w);
}

int web_start(struct web** out, struct player* p, int first_port, int last_port, const struct web_hooks* hooks)
{
    struct web* w = calloc(1, sizeof(*w));
    if(!w)
        return -1;
    w->fd = -1;
    for(int i = 0; i < MAX_CONNECTIONS; i++)
        w->conn_fd[i] = -1;
    for(int port = first_port; port <= last_port && w->fd < 0; port++)
    {
        w->fd = inet_listen(port, LISTEN_BACKLOG);
        w->port = port;
    }
    if(w->fd < 0)
    {
        trace("web: no free port from %d to %d (errno %d)", first_port, last_port, errno);
        free(w);
        return -1;
    }
    w->player = p;
    w->hooks = *hooks;
    w->ping_ms = hooks->ping_ms > 0 ? hooks->ping_ms : WEB_PING_MS;
    weblists_cache_init(&w->cache);
    pthread_mutex_init(&w->lock, NULL);
    pthread_cond_init(&w->idle, NULL);
    pthread_cond_init(&w->wake, NULL);
    if(start_thread(&w->pusher, push_main, w) != 0)
    {
        close(w->fd);
        destroy(w);
        return -1;
    }
    if(start_thread(&w->thread, accept_main, w) != 0)
    {
        stop_pusher(w);
        close(w->fd);
        destroy(w);
        return -1;
    }
    trace("web: listening on port %d", w->port);
    *out = w;
    return 0;
}

int web_port(const struct web* w)
{
    return w ? w->port : 0;
}

void web_stop(struct web* w)
{
    if(!w)
        return;
    /* The requests under way see the end of their streams and end now,
       whatever they wait for. */
    pthread_mutex_lock(&w->lock);
    w->quitting = 1;
    for(int i = 0; i < MAX_CONNECTIONS; i++)
        if(w->conn_fd[i] >= 0)
            shutdown(w->conn_fd[i], SHUT_RDWR);
    pthread_mutex_unlock(&w->lock);
    /* accept() returns on this connection, and sees quitting. */
    int fd = inet_connect_local(w->port);
    for(int i = 1; fd < 0 && i < WAKE_TRIES; i++)
    {
        usleep(WAKE_RETRY_US);
        fd = inet_connect_local(w->port);
    }
    if(fd < 0)
        trace("web: cannot wake the listener (errno %d)", errno);
    pthread_join(w->thread, NULL);
    if(fd >= 0)
        close(fd);
    close(w->fd);
    stop_pusher(w);
    pthread_mutex_lock(&w->lock);
    while(w->connections > 0)
        pthread_cond_wait(&w->idle, &w->lock);
    while(w->nlisteners)
        drop_listener(w, 0);
    pthread_mutex_unlock(&w->lock);
    trace("web: stopped");
    destroy(w);
}
