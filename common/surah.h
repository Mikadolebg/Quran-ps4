#ifndef QURAN_SURAH_H
#define QURAN_SURAH_H

#include <stdint.h>

#define SURAH_COUNT 114

/* One surah of the Quran (common/surah_data.c, written by tools/surahs.py). */
struct surah
{
    uint16_t ayahs;
    uint8_t medinan;      /* 1: revealed in Medina, 0: in Mecca */
    const char* name_ar;  /* Arabic, UTF-8 */
    const char* name;     /* transliterated, e.g. "Al-Fatihah" */
    const char* meaning;  /* English, e.g. "The Opener" */
};

/* surahs[1] to surahs[SURAH_COUNT]; surahs[0] is empty. */
extern const struct surah surahs[SURAH_COUNT + 1];

#endif
