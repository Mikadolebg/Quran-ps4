#ifndef QURAN_CATALOG_H
#define QURAN_CATALOG_H

#include <stddef.h>
#include <stdint.h>

#include "surah.h"

/* The recitations the app offers, read from repositories: JSON files in
   the format "quran-repo/1" (tools/catalog.py writes the default one,
   docs/repositories.md describes it):

   {"format": "quran-repo/1", "name": "...", "recitations": [
     {"id": "mishary-alafasy-hafs-murattal", "reciter": "Mishary Rashid Alafasy",
      "reciter_ar": "...", "riwaya": "hafs", "style": "murattal", "surahs": "1-114",
      "urls": ["https://.../{sss}.mp3", "https://.../{s}.mp3"]}]}

   {sss} is the surah's number on three digits, {s} without padding. The
   urls are mirrors of the same files, tried in order. Fields unknown here
   are skipped, so that the format can grow. */

#define CATALOG_ID_MAX     64
#define CATALOG_NAME_MAX   96
#define CATALOG_NAME_AR    192
#define CATALOG_WORD_MAX   32
#define CATALOG_URL_MAX    256
#define CATALOG_MIRRORS    4
#define CATALOG_MAX        4096 /* recitations, all repositories together */
#define CATALOG_REPO_BYTES (4 * 1024 * 1024)

struct recitation
{
    char id[CATALOG_ID_MAX];       /* [a-z0-9-]: names its folder and its favourites */
    char reciter[CATALOG_NAME_MAX]; /* English */
    char reciter_ar[CATALOG_NAME_AR];
    char riwaya[CATALOG_WORD_MAX];  /* "hafs", "warsh"... */
    char style[CATALOG_WORD_MAX];   /* "murattal", "mujawwad", "muallim", "other" */
    uint8_t surahs[(SURAH_COUNT + 7) / 8]; /* bit n - 1: surah n is there */
    uint8_t mirrors;
    uint8_t repo; /* the repository it came from first */
    char urls[CATALOG_MIRRORS][CATALOG_URL_MAX];
};

struct catalog
{
    struct recitation* list;
    size_t count;
    size_t cap;
};

/* Adds a repository's recitations (text, len bytes), from repository
   number repo. A recitation already there by its id gains the new
   mirrors after its own. The number of recitations read, or -1 when the
   text is not a quran-repo/1 file. Recitations with a field out of bounds
   are skipped. */
int catalog_add(struct catalog* c, const char* text, size_t len, int repo);

void catalog_free(struct catalog* c);

/* By reciter, then riwaya, then style. */
void catalog_sort(struct catalog* c);

/* 1 when id can name a recitation: [a-z0-9-], 1 to CATALOG_ID_MAX - 1
   characters. Such an id is safe in a path (its folder) and in a line of
   the favourites. */
int catalog_valid_id(const char* id);

/* The recitation of id, or NULL. */
const struct recitation* catalog_find(const struct catalog* c, const char* id);

/* 1 when the recitation has surah n. */
int recitation_has(const struct recitation* r, int surah);

/* How many of the 114 surahs it has. */
int recitation_count(const struct recitation* r);

/* Mirror i's URL of surah n into out: 0, or -1 when there is no such
   mirror or it does not fit. */
int recitation_url(const struct recitation* r, int mirror, int surah, char* out, size_t cap);

/* Parses a list of surahs ("1-114", "1,2,5-9") into bits: 0, or -1. */
int catalog_parse_surahs(const char* spec, uint8_t bits[(SURAH_COUNT + 7) / 8]);

#endif
