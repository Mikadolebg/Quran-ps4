#ifndef QURAN_LIBRARY_H
#define QURAN_LIBRARY_H

#include <stdint.h>

/* The recitations' whole files, QR_DATA/<id>/NNN.mp3 (common/paths.h), as
   both programs find them: those the service downloaded, and those copied
   there over FTP under the id of a recitation. A folder whose name is no
   recitation id (common/catalog.h) is skipped. */

/* Calls fn for each whole file, with its recitation's id, its surah and
   its size in bytes. */
void library_scan(void (*fn)(void* ctx, const char* id, int surah, uint64_t size), void* ctx);

#endif
