#ifndef QURAN_FAVOURITES_H
#define QURAN_FAVOURITES_H

#include <stdint.h>

/* The favourites, which the service keeps for the app and for the remote
   control page: the surahs (QR_FAVOURITES, "id:surah added" a line, added
   in seconds since 1970) and the reciters (QR_FAV_RECITERS, a recitation
   id a line, in the order added). The service alone writes them while it
   runs: the app and the page ask for a change (QR_CMD_FAVOURITE, POST
   /api/favourite) and read them again when favourites_seq changes, so
   that a change made on one never overwrites one made on the other. */

/* Reads both files. */
void favourites_load(void);
void favourites_free(void);

/* Adds (on) or removes the favourite surah of recitation id, or the
   reciter for surah 0, and writes its file. 1 when that changed it, 0
   when it was so already, -1 when id is no recitation id (common/
   catalog.h), surah is out of range, or the file could not be written
   (the change is then undone). Whether the recitation is known is the
   caller's to check: a favourite of a recitation that left the
   repositories can still be removed. */
int favourites_set(const char* id, int surah, int on, int64_t now);

/* Adds (on) or removes every favourite of text, "id:surah" a line,
   "id:0" for a reciter, writing each file once: the number that changed
   (lines that are no track are passed over), or -1 when a file could not
   be written, its list then read again from it. */
int favourites_set_list(const char* text, int on, int64_t now);

/* Puts the classic reciters among the favourite ones, kept with those
   there: what a first run offers, each of them taken out as any other.
   The number added. */
int favourites_add_classics(void);

/* Changes with every change. */
uint32_t favourites_seq(void);

/* {"surahs":[["id",surah,added],...],"reciters":["id",...]}, in the
   files' order. */
struct jbuf;
void favourites_json(struct jbuf* b);

#endif
