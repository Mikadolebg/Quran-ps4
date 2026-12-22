#ifndef QURAN_FETCH_H
#define QURAN_FETCH_H

#include <stdint.h>

/* The downloader: fills recitations' files (daemon/media.h) from their
   mirrors, each tried in order. FETCH_WORKERS threads take the files by
   priority: the one playing, from where it is read; the next one; then
   the downloads asked for, in their order. A file playing preempts a
   download under way. A mirror that keeps failing gives way to the next;
   when every one fails, the file waits and is tried again later. */

#define FETCH_WORKERS     2
#define FETCH_MAX_MIRRORS 4
#define FETCH_MAX_JOBS    256

enum fetch_priority
{
    FETCH_PLAYING,
    FETCH_NEXT,
    FETCH_DOWNLOAD
};

enum fetch_state
{
    FETCH_WAITING,
    FETCH_ACTIVE,
    FETCH_DONE,   /* whole on disk */
    FETCH_FAILED  /* every mirror failed: tried again at FETCH_RETRY_MS */
};

#define FETCH_RETRY_MS 60000

struct fetch_progress
{
    char path[512];
    uint8_t priority;
    uint8_t state;
    int64_t size; /* -1 while unknown */
    uint64_t held;
};

/* Starts the workers: 0, or -1. */
int fetch_start(void);

/* Stops every request and joins the workers. */
void fetch_stop(void);

/* Asks for the file at path, from urls (n of them, at most
   FETCH_MAX_MIRRORS), at priority. Asked again, the priority becomes the
   new one, mirrors included. 0, or -1 when the list is full. */
int fetch_want(const char* path, const char* const* urls, int n, int priority);

/* No longer wanted: stopped if under way; its partial file stays, to go
   on from later. */
void fetch_forget(const char* path);

/* The jobs, up to max of them, into out: their count. */
int fetch_list(struct fetch_progress* out, int max);

/* Called after each job's state changes or every second of progress, from
   a worker, with no lock held. */
void fetch_set_notify(void (*notify)(void));

#endif
