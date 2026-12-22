#ifndef QURAN_WEB_H
#define QURAN_WEB_H

#include <stddef.h>

#include "player.h"
#include "protocol.h"

/* The remote control page: an HTTP server in the service, for a phone or a
   computer on the console's network, that works while a game runs and the
   app is closed. It shows what plays and sends the player's commands; with
   the app's lists (web_set_advanced(), a setting of the app), it also
   browses the surahs, the reciters, the favourites and the downloads as the
   app does, plays from them, downloads to the console and sets the
   favourites.

   GET  /                the page (web/index.html), its texts in the
                         language in use (common/i18n.h)
   GET  /api/status      what plays, JSON, with the language of the page
   GET  /api/strings     the page's texts in that language, JSON
   GET  /api/events      the status at once, then at each change
                         (Server-Sent Events): the page never polls. With
                         the lists, events "favourites", "files", "jobs"
                         and "catalog" too, each at once and at each change
   POST /api/toggle, /api/stop, /api/skip?d=±1, /api/seek?ms=±N,
        /api/volume?v=0..100
   The playback settings, saved (on_settings), 400 out of range:
   POST /api/repeat?r=0..2, /api/resume?on=0|1,
        /api/seek_steps?back=N&forward=N   seconds, either or both
        /api/volume_step?v=N, /api/scrub_sound?s=N   (enum qr_scrub_sound)
   With the lists only (403 without):
   GET  /api/catalog     the surahs and the recitations, JSON, built once
                         per catalog and answered 304 to its ETag
   POST /api/play?start=N           the queue in the body, "id:surah" a
                                    line, played from its track N
        /api/download?id=X&s=N      surah N of recitation X, every one for 0
        /api/cancel?id=X&s=N, /api/cancel?all=1
        /api/favourite?id=X&s=N&on=1|0   s=0: the reciter

   Commands need the header "X-Quran: 1", which a page of another site
   cannot send without a preflight this server never grants, and every
   request must name the console by its address (Host), which turns away
   pages reaching it through a borrowed name (DNS rebinding). There is no
   password and no TLS: the page is meant for the home network, and is
   off until the user turns it on. */

struct web;
struct jbuf;

/* The lists of the page, as JSON values. */
enum web_list
{
    WEB_LIST_CATALOG,    /* the recitations: an array (session_recitations_json()) */
    WEB_LIST_FAVOURITES, /* {"surahs":[...],"reciters":[...]} (favourites_json()) */
    WEB_LIST_FILES,      /* the files whole on disk: an array */
    WEB_LIST_JOBS,       /* the downloads not whole: an array */
    WEB_LIST_RECENT,     /* the tracks played last, the latest first: an array (positions_recent_json()) */
    WEB_LISTS
};

/* What the page shows beside the player's status. */
struct web_hooks
{
    /* A command changed a setting (volume, the playback settings): to
       save. */
    player_settings_fn on_settings;
    /* Fills the status's queue, surah, recitation and waiting fields
       (session_status()). */
    void (*on_status)(struct qr_status* st);
    /* The titles of track i of the queue as session_track_titles() writes
       them: the artist is the reciter, the album "riwaya, style". 0, or
       -1 when there is no track i. */
    int (*titles)(int i, char* title, size_t tcap, char* artist, size_t acap, char* album, size_t bcap);

    /* The lists (enum web_list): a number that changes with each, the
       jobs' with their progress; each as JSON into b. */
    uint32_t (*list_seq)(int list);
    void (*list_json)(int list, struct jbuf* b);
    /* 1 when the catalog has recitation id, and its surah (any for 0). */
    int (*known)(const char* id, int surah);
    /* The queue from text, "id:surah" a line: its length. */
    int (*set_queue)(const char* text);
    /* "id:surah", "id:0" for every surah of the recitation, and "*" for
       every download (cancel only), checked already. */
    void (*download)(const char* track);
    void (*cancel)(const char* track);
    /* Surah 0: the reciter. 1 changed, 0 already so, -1 failed. */
    int (*favourite)(const char* id, int surah, int on);

    /* How often a page that was sent nothing hears from the service (a
       "ping" event), in ms: 0 for WEB_PING_MS. */
    int ping_ms;
};

/* A page sent nothing for this long is sent a "ping": a connection
   gone without a word (a phone's Wi-Fi) shows, to the page, which then
   connects again (web/index.html), and to the service, which lets it go. */
#define WEB_PING_MS 15000

/* Listens on the first free port from first_port to last_port. 0, or -1
   (traced). */
int web_start(struct web** out, struct player* p, int first_port, int last_port, const struct web_hooks* hooks);
int web_port(const struct web* w);

/* Gives the page the app's lists, or takes them away: its routes then
   answer 403. The pages are told at once. */
void web_set_advanced(struct web* w, int on);

/* Closes the pages' connections and waits for the requests under way. */
void web_stop(struct web* w);

/* The player's status changed, or the language: the pages listening are
   sent the status. Returns at once: a thread of the page's builds and
   sends it, never blocking (a page that does not read is dropped and
   reconnects). */
void web_push(struct web* w);

/* The downloads, the favourites or the catalog moved: the pages are sent
   the status only when what they show changed (playback waiting for the
   network, or no longer), not at each block received, and with the lists,
   each list whose number changed. */
void web_push_changes(struct web* w);

#endif
