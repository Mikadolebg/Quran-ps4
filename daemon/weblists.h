#ifndef QURAN_WEBLISTS_H
#define QURAN_WEBLISTS_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "web.h"

/* The app's lists on the remote control page (daemon/web.h): the catalog
   answered from a cache, the events that tell the pages what changed, and
   the commands that play from the lists and change them. daemon/web.c
   serves them while the lists are on.

   The events: "favourites" and "jobs" carry their list; "catalog" and
   "files" only a number, the page then asking for GET /api/catalog or
   /api/files: those lists can be long, and an event must fit the socket's
   buffer at once. */

/* The last event built of each list, kept by the server's pusher between
   pushes and built again when the list's number changes. */
struct weblists_events
{
    int built[WEB_LISTS];
    uint32_t seq[WEB_LISTS];
    uint64_t digest[WEB_LISTS];
    struct jbuf* text[WEB_LISTS];
};

/* What a page was sent of the lists. */
struct weblists_seen
{
    uint64_t digest[WEB_LISTS];
    int known; /* every list */
};

/* The answer to GET /api/catalog, built once per catalog. */
struct weblists_cache
{
    pthread_mutex_t lock;
    char* body;
    size_t len;
    uint32_t seq;
    char etag[24];
};

void weblists_cache_init(struct weblists_cache* c);
void weblists_cache_free(struct weblists_cache* c);

/* GET /api/catalog and GET /api/files: 1 when target is one of them,
   answered. */
int weblists_get(struct weblists_cache* c, const struct web_hooks* h, int fd, const char* head, const char* target);

/* The event of list, numbered seq, appended to b. */
struct jbuf;
void weblists_event(const struct web_hooks* h, int list, uint32_t seq, struct jbuf* b);

/* Builds again the events whose list's number changed. */
void weblists_refresh(struct weblists_events* e, const struct web_hooks* h);
void weblists_events_free(struct weblists_events* e);

/* A page that just came, sent every list into b: what it was sent. */
void weblists_first(const struct web_hooks* h, struct jbuf* b, struct weblists_seen* seen);

/* Sends a page the events it lacks, without waiting: 0, or -1 when it is
   gone or behind. */
int weblists_send_new(const struct weblists_events* e, struct weblists_seen* seen, int fd);

/* 1 when POST /api/<name> is a command of the lists. */
int weblists_is_command(const char* name);

/* The largest body of a command: a queue of SESSION_QUEUE_MAX tracks. */
#define WEBLISTS_BODY_MAX (72 * 1024)

/* POST /api/<name>?<query>, body the request's (NULL but for "play"),
   every argument checked: the HTTP code. */
int weblists_command(const struct web_hooks* h, struct player* p, const char* name, const char* query,
                     const char* body);

#endif
