#include "weblists.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog.h"
#include "clock.h"
#include "httpd.h"
#include "jbuf.h"
#include "net.h"
#include "session.h"
#include "surah.h"
#include "trace.h"

static const struct
{
    const char* event;
    int carried; /* the event carries the list, else only its number */
} kLists[WEB_LISTS] = {
    [WEB_LIST_CATALOG] = {"catalog", 0},
    [WEB_LIST_FAVOURITES] = {"favourites", 1},
    [WEB_LIST_FILES] = {"files", 0},
    [WEB_LIST_JOBS] = {"jobs", 1},
    [WEB_LIST_RECENT] = {"recent", 1},
};

void weblists_cache_init(struct weblists_cache* c)
{
    memset(c, 0, sizeof(*c));
    pthread_mutex_init(&c->lock, NULL);
}

void weblists_cache_free(struct weblists_cache* c)
{
    free(c->body);
    c->body = NULL;
    pthread_mutex_destroy(&c->lock);
}

/* ------------------------------------------------------------------ */
/* Lists                                                               */

/* {"surahs":[[name, Arabic name, meaning, verses, medinan]...] (surah 1
   first), "recitations":[...]}. */
static void catalog_json(const struct web_hooks* h, struct jbuf* b)
{
    jb_raw(b, "{\"surahs\":[");
    for(int n = 1; n <= SURAH_COUNT; n++)
    {
        const struct surah* s = &surahs[n];
        jb_raw(b, n > 1 ? ",[" : "[");
        jb_str(b, s->name);
        jb_raw(b, ",");
        jb_str(b, s->name_ar);
        jb_raw(b, ",");
        jb_str(b, s->meaning);
        jb_fmt(b, ",%u,%u]", s->ayahs, s->medinan);
    }
    jb_raw(b, "],\"recitations\":");
    h->list_json(WEB_LIST_CATALOG, b);
    jb_raw(b, "}");
}

/* Under c->lock: the answer of the catalog numbered seq, built when it is
   not the one kept. 0, or -1. */
static int ensure_catalog(struct weblists_cache* c, const struct web_hooks* h, uint32_t seq)
{
    if(c->body && c->seq == seq)
        return 0;
    long long cpu = clock_thread_cpu_us();
    struct jbuf b = {0};
    catalog_json(h, &b);
    if(b.failed)
    {
        free(b.p);
        return -1;
    }
    free(c->body);
    c->body = b.p;
    c->len = b.n;
    c->seq = seq;
    snprintf(c->etag, sizeof(c->etag), "\"%016llx\"", (unsigned long long)jb_digest(b.p, b.n));
    /* What it costs, once per catalog: the system's audio server ends a
       service that takes more than half a core. */
    trace("web: catalog for the page, %zu bytes in %lld us of CPU", b.n, cpu >= 0 ? clock_thread_cpu_us() - cpu : -1);
    return 0;
}

int weblists_get(struct weblists_cache* c, const struct web_hooks* h, int fd, const char* head, const char* target)
{
    if(!strcmp(target, "/api/catalog"))
    {
        /* Sent from a copy: a page slow to read holds no other. */
        uint32_t seq = h->list_seq(WEB_LIST_CATALOG);
        char etag[sizeof(c->etag)];
        struct jbuf b = {0};
        pthread_mutex_lock(&c->lock);
        if(ensure_catalog(c, h, seq) == 0)
        {
            jb_put(&b, c->body, c->len);
            memcpy(etag, c->etag, sizeof(etag));
        }
        else
            b.failed = 1;
        pthread_mutex_unlock(&c->lock);
        if(b.failed)
            httpd_respond_code(fd, 500);
        else
            httpd_respond_tagged(fd, head, "application/json", etag, b.p, b.n);
        free(b.p);
        return 1;
    }
    if(!strcmp(target, "/api/files"))
    {
        struct jbuf b = {0};
        jb_fmt(&b, "{\"seq\":%u,\"files\":", h->list_seq(WEB_LIST_FILES));
        h->list_json(WEB_LIST_FILES, &b);
        jb_raw(&b, "}");
        httpd_respond_jbuf(fd, 200, "application/json", &b);
        return 1;
    }
    return 0;
}

void weblists_event(const struct web_hooks* h, int list, uint32_t seq, struct jbuf* b)
{
    jb_fmt(b, "event: %s\ndata: ", kLists[list].event);
    if(kLists[list].carried)
        h->list_json(list, b);
    else
        jb_fmt(b, "{\"seq\":%u}", seq);
    jb_raw(b, "\n\n");
}

void weblists_refresh(struct weblists_events* e, const struct web_hooks* h)
{
    for(int i = 0; i < WEB_LISTS; i++)
    {
        uint32_t seq = h->list_seq(i);
        if(e->built[i] && e->seq[i] == seq)
            continue;
        if(!e->text[i])
            e->text[i] = calloc(1, sizeof(*e->text[i]));
        struct jbuf* t = e->text[i];
        e->built[i] = 0;
        if(!t)
            continue;
        t->n = 0;
        t->failed = 0;
        weblists_event(h, i, seq, t);
        /* One that could not be built is tried again at the next push. */
        e->built[i] = !t->failed;
        e->seq[i] = seq;
        e->digest[i] = e->built[i] ? jb_digest(t->p, t->n) : 0;
    }
}

void weblists_events_free(struct weblists_events* e)
{
    for(int i = 0; i < WEB_LISTS; i++)
        if(e->text[i])
        {
            free(e->text[i]->p);
            free(e->text[i]);
            e->text[i] = NULL;
        }
}

void weblists_first(const struct web_hooks* h, struct jbuf* b, struct weblists_seen* seen)
{
    for(int i = 0; i < WEB_LISTS; i++)
    {
        size_t from = b->n;
        weblists_event(h, i, h->list_seq(i), b);
        seen->digest[i] = jb_digest(b->p + from, b->n - from);
    }
    seen->known = 1;
}

int weblists_send_new(const struct weblists_events* e, struct weblists_seen* seen, int fd)
{
    int all = 1;
    for(int i = 0; i < WEB_LISTS; i++)
    {
        all &= e->built[i];
        if(!e->built[i] || (seen->known && seen->digest[i] == e->digest[i]))
            continue;
        const struct jbuf* t = e->text[i];
        if(send(fd, t->p, t->n, NET_MSG_DONTWAIT | NET_MSG_NOSIGNAL) != (ssize_t)t->n)
            return -1;
        seen->digest[i] = e->digest[i];
    }
    seen->known = all;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Commands                                                            */

int weblists_is_command(const char* name)
{
    return !strcmp(name, "play") || !strcmp(name, "download") || !strcmp(name, "cancel") ||
           !strcmp(name, "favourite");
}

/* "id=X&s=N" of a query: 0 with a recitation id and a surah from 0 to
   SURAH_COUNT, or -1. */
static int query_track(const char* query, char id[QR_ID_MAX], int* surah)
{
    long s;
    if(httpd_query_text(query, "id", id, QR_ID_MAX) != 0 || !catalog_valid_id(id) ||
       httpd_query_long(query, "s", &s) != 0 || s < 0 || s > SURAH_COUNT)
        return -1;
    *surah = (int)s;
    return 0;
}

/* The queue of a play: every line "id:surah", of a recitation id and a
   surah from 1 to SURAH_COUNT, SESSION_QUEUE_MAX lines at most. Their
   count, or -1. */
static int queue_lines(const char* body)
{
    int n = 0;
    for(const char* line = body; *line;)
    {
        size_t len = strcspn(line, "\n");
        const char* colon = memchr(line, ':', len);
        char id[QR_ID_MAX];
        size_t idlen = colon ? (size_t)(colon - line) : len;
        if(!colon || idlen >= sizeof(id) || ++n > SESSION_QUEUE_MAX)
            return -1;
        memcpy(id, line, idlen);
        id[idlen] = 0;
        const char* num = colon + 1;
        size_t digits = len - idlen - 1;
        int surah = digits >= 1 && digits <= 3 ? 0 : -1;
        for(size_t k = 0; k < digits && surah >= 0; k++)
            surah = num[k] >= '0' && num[k] <= '9' ? surah * 10 + (num[k] - '0') : -1;
        if(!catalog_valid_id(id) || surah < 1 || surah > SURAH_COUNT)
            return -1;
        line += len;
        if(*line == '\n')
            line++;
    }
    return n;
}

static int play(const struct web_hooks* h, struct player* p, const char* query, const char* body)
{
    long start;
    int n = body ? queue_lines(body) : -1;
    if(n <= 0 || httpd_query_long(query, "start", &start) != 0 || start < 0 || start >= n)
        return 400;
    if(h->set_queue(body) != n)
        return 500;
    player_request(p, QR_CMD_PLAY_QUEUE, (int32_t)start);
    return 204;
}

int weblists_command(const struct web_hooks* h, struct player* p, const char* name, const char* query,
                     const char* body)
{
    if(!strcmp(name, "play"))
        return play(h, p, query, body);
    long all;
    if(!strcmp(name, "cancel") && httpd_query_long(query, "all", &all) == 0)
    {
        if(all != 1)
            return 400;
        h->cancel("*");
        return 204;
    }
    char id[QR_ID_MAX], track[QR_ID_MAX + 16];
    int surah;
    if(query_track(query, id, &surah) != 0)
        return 400;
    snprintf(track, sizeof(track), "%s:%d", id, surah);
    if(!strcmp(name, "download"))
    {
        if(!h->known(id, surah))
            return 404;
        h->download(track);
        return 204;
    }
    if(!strcmp(name, "cancel"))
    {
        /* A download of a recitation that left the repositories can still
           be stopped. */
        h->cancel(track);
        return 204;
    }
    long on;
    if(httpd_query_long(query, "on", &on) != 0 || (on != 0 && on != 1))
        return 400;
    /* A favourite of a recitation that left them can still go. */
    if(on && !h->known(id, surah))
        return 404;
    return h->favourite(id, surah, (int)on) < 0 ? 500 : 204;
}
