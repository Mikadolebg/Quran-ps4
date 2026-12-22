#ifndef QURAN_MEDIA_H
#define QURAN_MEDIA_H

#include <stddef.h>
#include <stdint.h>

/* A recitation's file on disk, whole or still downloading. A partial
   file is path.part, its bytes written in blocks of MEDIA_BLOCK in any
   order, with path.map listing the blocks held, its size and the mirror
   it comes from, so that a download stopped midway goes on later. Once
   every block is held it is renamed path: whole files are what plays
   without Internet.

   The player reads a partial file as any other: common/file.h's reads of
   its descriptor first wait here until the bytes are held, and ask the
   downloader (daemon/fetch.h) for them meanwhile. */

#define MEDIA_BLOCK (64 * 1024)

struct media;

/* Opens path, whole, or partial (made when absent): 0, or -1 (traced). */
int media_open(struct media** out, const char* path);

/* Saves what a partial file holds, and closes. */
void media_close(struct media* m);

/* The descriptor to read; whole: every read is held. */
int media_fd(const struct media* m);
int media_whole(struct media* m);

/* The size, -1 until a mirror answered. */
int64_t media_size(struct media* m);

/* Bytes held, for the progress of a download. */
uint64_t media_held(struct media* m);

/* --- For the downloader -------------------------------------------- */

/* The first missing run of bytes from `from` on (from the start when
   there is none after it), at most max_len long: 0 with its bounds in
   [*start, *end), or -1 when the file is whole or its size unknown. */
int media_gap(struct media* m, uint64_t from, uint64_t max_len, uint64_t* start, uint64_t* end);

/* The first answer of a mirror: its URL, the file's size and its ETag
   (may be empty). 0; -1 when the file already comes from a mirror whose
   size differs, which media_reset() alone can change. */
int media_begin(struct media* m, const char* url, int64_t size, const char* etag);

/* The mirror the file comes from, into out ("" when none yet). */
void media_source(struct media* m, char* out, size_t cap);

/* len bytes at offset at, of a request that started at the block boundary
   start: the blocks it has now filled whole are held. 0, or -1 on a write
   error. A file whose last block arrives is renamed whole. */
int media_write(struct media* m, uint64_t start, uint64_t at, const void* data, size_t len);

/* Where a read waits, or -1. */
int64_t media_wanted(struct media* m);

/* No mirror can give the file now: the reads waiting fail, and those
   after until media_retry(). */
void media_fail(struct media* m);
void media_retry(struct media* m);

/* Drops everything held, to take the file from another mirror. */
int media_reset(struct media* m);

/* Which 64ths of the file are held: bit i for bytes [i * size / 64,
   (i + 1) * size / 64). Every bit once whole, none while the size is
   unknown. */
uint64_t media_segments(struct media* m);

/* Deletes the files of path: its .part and .map, and the whole file too
   when whole_too. A file open now goes at its last media_close(), unless
   it is opened again before. */
void media_remove(const char* path, int whole_too);

/* --- For the player ------------------------------------------------ */

/* Ends the waits of reads at once: they fail, until media_resume(). */
void media_interrupt(struct media* m);
void media_resume(struct media* m);

/* The downloader's wake-up, called with the file when a read starts
   waiting (no media lock held). */
void media_set_waker(void (*wake)(struct media* m));

/* The path the file was opened with. */
const char* media_path(const struct media* m);

/* How long a read waits for a block before failing. */
#define MEDIA_WAIT_MS 30000

#endif
