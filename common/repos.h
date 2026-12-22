#ifndef QURAN_REPOS_H
#define QURAN_REPOS_H

#include <stddef.h>

#include "catalog.h"

/* The repositories, as both programs read them: the catalog shipped in
   the package (repository 0), then the online ones in order: the default
   one (QR_DEFAULT_REPO) and those the user added (QR_REPOS, one URL a
   line). The service keeps a copy of each online one in QR_REPOS_DIR,
   named after its URL's digest (daemon/update.h). */

#define REPOS_MAX 16 /* online repositories */

/* The online repositories' URLs into urls: their count. Lines that are
   not http(s) URLs, or repeat one, are skipped. */
int repos_list(char urls[REPOS_MAX][CATALOG_URL_MAX]);

/* The copy of url's repository with extension ext (".json", ".etag"),
   into out. */
void repos_copy_path(const char* url, const char* ext, char* out, size_t cap);

/* The catalog: the copies of the online repositories at hand, then
   builtin (the package's catalog, len bytes, may be NULL) for what they
   lack, sorted. The number of repositories read. */
int repos_load(struct catalog* c, const char* builtin, size_t len);

/* Reads a whole file of at most CATALOG_REPO_BYTES: its text (NUL ended,
   to free), or NULL. */
char* repos_read_file(const char* path, size_t* len);

#endif
