#ifndef QURAN_UPDATE_H
#define QURAN_UPDATE_H

/* Keeps the copies of the online repositories (common/repos.h) fresh: a
   copy older than UPDATE_EVERY_S, or missing, is fetched again (with its
   ETag, so that an unchanged one costs a short answer), at start and then
   every hour's check; and at once when the app asks. A copy is replaced
   only by a text that reads as a repository. */

#define UPDATE_EVERY_S (24 * 3600)

/* Starts the thread; changed() is called after a copy changed. 0, or -1. */
int update_start(void (*changed)(void));

/* The list changed (force 0: the copies missing are fetched), or every
   copy is fetched again now (force 1). */
void update_now(int force);

void update_stop(void);

#endif
