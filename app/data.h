#ifndef QURAN_DATA_H
#define QURAN_DATA_H

#include <stddef.h>
#include <stdint.h>

#include "catalog.h"
#include "protocol.h"

/* What the app shows besides the service's status: the catalog of the
   repositories (common/repos.h), the favourites (QR_FAVOURITES and
   QR_FAV_RECITERS, which the service writes while it runs: daemon/
   favourites.h), and the recitations' files: whole on disk (QR_DATA), or
   downloading as the service writes them in QR_DOWNLOADS. Nothing here
   draws. */

enum favourite_order
{
    FAV_BY_SURAH,    /* then by reciter */
    FAV_BY_RECITER,  /* then by surah */
    FAV_BY_ADDED,    /* the newest first */
    FAV_ORDER_COUNT
};

/* A track by its recitation and surah; a reciter has surah 0. */
struct track_ref
{
    char id[QR_ID_MAX];
    int surah;
};

/* A track played last (QR_POSITIONS), and where it was left. */
struct recent
{
    char id[QR_ID_MAX];
    int surah;
    int64_t ms;          /* 0: from its start */
    int64_t duration_ms; /* 0 when unknown */
};

struct favourite
{
    char id[QR_ID_MAX];
    int surah;
    int64_t added; /* seconds since 1970 */
};

enum file_state
{
    FILE_WHOLE,
    FILE_WAITING,
    FILE_ACTIVE,
    FILE_FAILED
};

struct file_item
{
    char id[QR_ID_MAX];
    int surah;
    int state;    /* enum file_state */
    uint64_t held; /* bytes on disk */
    int64_t size;  /* -1 while unknown */
};

struct data
{
    struct catalog catalog;
    struct favourite* fav;
    size_t nfav;
    int fav_order; /* enum favourite_order */
    char (*fav_reciters)[QR_ID_MAX]; /* recitation ids, in the order added */
    size_t nfav_reciters;
    struct file_item* files; /* by reciter (the catalog's order), then surah */
    size_t nfiles;
    uint64_t disk_bytes; /* of the whole files */
    struct recent recent[QR_RECENT_MAX]; /* the tracks played last, the latest first */
    size_t nrecent;
};

void data_free(struct data* d);

/* The catalog: the copies of the repositories, then the package's
   (builtin, len bytes, may be NULL). The number of recitations. */
size_t data_load_catalog(struct data* d, const char* builtin, size_t len);

/* The index of id in the catalog, or -1. */
long data_recitation(const struct data* d, const char* id);

void data_load_favourites(struct data* d);
int data_save_favourites(const struct data* d);
int data_is_favourite(const struct data* d, const char* id, int surah);

/* Adds the track (added: now), or removes it when there: 1 when it is a
   favourite now, 0 when it is not. */
int data_toggle_favourite(struct data* d, const char* id, int surah, int64_t now);

/* Makes the track a favourite (on; added: now) or not: 1 when that changed
   it, 0 when it was so already, -1 when there was no memory to add it. */
int data_set_favourite(struct data* d, const char* id, int surah, int on, int64_t now);

/* Sorts the favourites in order (enum favourite_order). */
void data_sort_favourites(struct data* d, int order);

/* The favourite reciters (QR_FAV_RECITERS): recitations, by id. */
void data_load_fav_reciters(struct data* d);
int data_save_fav_reciters(const struct data* d);
int data_is_fav_reciter(const struct data* d, const char* id);

/* Adds the recitation, or removes it when there: 1 when it is a favourite
   now, 0 when it is not, -1 when there was no memory to add it. */
int data_toggle_fav_reciter(struct data* d, const char* id);

/* Makes the recitation a favourite reciter (on) or not: 1 when that
   changed it, 0 when it was so already, -1 without memory. */
int data_set_fav_reciter(struct data* d, const char* id, int on);

/* The tracks played last (QR_POSITIONS), the latest first: QR_RECENT_MAX
   at most. */
void data_load_recent(struct data* d);

/* The files of QR_DATA and the downloads of QR_DOWNLOADS. */
void data_load_files(struct data* d);

/* The file of a track, or NULL. */
const struct file_item* data_file(const struct data* d, const char* id, int surah);

/* Deletes a track's whole file, and its row: 0, or -1. */
int data_delete_file(struct data* d, const char* id, int surah);

/* Takes a track's row out of the files, its file left to the service to
   delete (QR_CMD_DELETE). */
void data_forget_file(struct data* d, const char* id, int surah);

/* Writes the queue file from n tracks: 0, or -1. */
int data_write_queue(const char (*ids)[QR_ID_MAX], const int* surahs, size_t n);

/* Writes the selection's file (QR_SELECTION) from n tracks: 0, or -1. */
int data_write_selection(const struct track_ref* t, size_t n);

#endif
