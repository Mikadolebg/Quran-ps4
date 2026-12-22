#ifndef QURAN_SESSION_H
#define QURAN_SESSION_H

#include <stddef.h>
#include <stdint.h>

#include "paths.h"
#include "player.h"
#include "protocol.h"

/* What the service plays and downloads. The catalog comes from the
   repositories (common/repos.h); the queue from the app (QR_QUEUE); each
   track plays from a file (daemon/media.h) asked from the downloader
   (daemon/fetch.h) while it plays, the next track of the queue after it.
   A track downloaded, or downloading, plays from its own file in QR_DATA;
   any other streams into QR_STREAMS, deleted once it no longer plays.
   Downloads the app asks for are kept in QR_WANTED, so that they go on
   after a restart, and listed for the app in QR_DOWNLOADS; a download
   cancelled loses what it got. */

#define SESSION_QUEUE_MAX 1024
/* The downloads asked for and not yet whole. */
#define QR_WANTED QR_HOME "/wanted"

/* Reads the catalog (the package's, builtin, len bytes) and the wanted
   downloads, and starts asking for them. notify() is called when the
   downloads or the catalog changed. 0, or -1. */
int session_start(const char* builtin, size_t len, void (*notify)(void));
void session_stop(void);

/* The queue as the player reads it. */
const struct player_tracks* session_tracks(void);

/* Reads the queue file again: its length. */
int session_read_queue(void);

/* The repositories' copies changed: the catalog is read again. */
void session_catalog_changed(void);

/* "id:surah" downloaded, or every surah of id for "id:0", a track a line
   (the list saved and told once); and the same not wanted any more (what
   they got is deleted, whole files stay), or every download for "*". */
void session_download(const char* track);
void session_cancel(const char* track);

/* Fills the status's queue, track, waiting, downloads and catalog
   fields. */
void session_status(struct qr_status* st);

/* The titles of track i for the quick menu: the surah, the reciter, the
   recitation's riwaya and style. 0, or -1 when there is no track i. */
int session_track_titles(int i, char* title, size_t tcap, char* artist, size_t acap, char* album, size_t bcap);

/* The path of a track's file into out: 0, or -1. */
int session_track_path(const char* id, int surah, char* out, size_t cap);

/* The path a track streams into when it plays without being downloaded
   (QR_STREAMS): 0, or -1. */
int session_stream_path(const char* id, int surah, char* out, size_t cap);

/* Parses "id:surah" (surah 0 allowed): 0, or -1. */
int session_parse_track(const char* text, char id[QR_ID_MAX], int* surah);

/* For the remote control page (daemon/web.h). */

/* 1 when the catalog has recitation id, and its surah (any for 0). */
int session_known(const char* id, int surah);

/* The queue from text, "id:surah" a line, in place of the queue file's:
   its length. */
int session_set_queue(const char* text);

/* Deletes the whole file of each "id:surah" line of text, telling once:
   0, or -1 when one could not be. */
int session_delete(const char* text);

/* Numbers that change with the catalog, the downloads (with each step of
   their progress) and the files whole on disk. */
void session_seqs(uint32_t* catalog, uint32_t* downloads, uint32_t* wholes);

/* As JSON arrays: the recitations ({"id", "reciter", "reciter_ar",
   "riwaya", "style", "surahs": 15 bytes in hex, bit n - 1 for surah n,
   "mirrors"}), the files whole on disk (["id", surah, size]) and the
   downloads as QR_DOWNLOADS lists them (["id", surah, enum fetch_state,
   held, size or -1]). */
struct jbuf;
void session_recitations_json(struct jbuf* b);
void session_files_json(struct jbuf* b);
void session_jobs_json(struct jbuf* b);

#endif
