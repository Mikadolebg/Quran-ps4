#ifndef QURAN_SEARCH_H
#define QURAN_SEARCH_H

#include <stddef.h>

/* Finding a surah or a reciter as one types it, on the console (app/ui.c)
   and on the remote control page (web/index.html, the same rules in
   JavaScript). Both texts are folded, then the query must be found in the
   text: letters in lower case without their accents, Arabic without its
   vowel marks, its alif forms as one, ta marbuta as ha, alif maqsura as
   ya; spaces, hyphens and apostrophes left out; and a little of the ways
   the names are spelt: "ou" as "u", "ee" as "i", a letter doubled as one,
   a word's last mute "e" left out ("Yassine" finds "Ya-Sin", "Youssouf"
   "Yusuf"). */

#define SEARCH_MAX 64 /* bytes of a query */

/* text folded into out (cap bytes, cut there): the form compared. */
void search_fold(const char* text, char* out, size_t cap);

/* 1 when query, folded, is in text, folded; an empty query is in every
   text. */
int search_in(const char* text, const char* query);

/* The surah number a query names when it is one (1 to 114, spaces
   around it allowed), else 0. */
int search_number(const char* query);

#endif
