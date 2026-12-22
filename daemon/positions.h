#ifndef QURAN_POSITIONS_H
#define QURAN_POSITIONS_H

#include <stddef.h>
#include <stdint.h>

/* Where each track was left: a surah of a recitation starts again there
   (QR_CMD_RESUME), whatever was played in between, each recitation of a
   surah with its own place. Kept in QR_POSITIONS for the POSITIONS_MAX
   tracks played last, which is also the list of the tracks played last
   (QR_RECENT_MAX of them for the app and the page): a track enters it
   once heard POSITIONS_MIN_MS, and stays, its place back to its start
   once heard to the end. The file is written by a thread of its own, away
   from the audio thread: at once when a track pauses, stops, gives way to
   another or comes to the top of the list, and every POSITIONS_SAVE_MS
   while one plays, so that a service ended by the system loses that much
   at most. */

#define POSITIONS_MAX     1000
#define POSITIONS_SAVE_MS 30000
/* Nearer its start than this, a track starts from its start; nearer its
   end, it was heard to the end, and starts again from its start too. */
#define POSITIONS_MIN_MS 5000
#define POSITIONS_END_MS 15000

/* Reads the file and starts the writer. 0, or -1 when the thread could
   not start (the places are then kept for this run only). */
int positions_start(void);

/* Writes what changed and ends the writer. */
void positions_stop(void);

/* Waits up to ms for what changed to be on disk: before the system ends
   the process, 3 s after it says so at most (daemon/core.c). */
#define POSITIONS_FLUSH_MS 800
void positions_flush(long ms);

/* Where track id:surah was left, in ms; 0 for its start. */
int64_t positions_get(const char* id, int surah);

/* Track id:surah is at ms of duration_ms (0 when unknown). urgent: it
   paused, stopped or gave way, and the file is written now; otherwise
   within POSITIONS_SAVE_MS. now_ms: clock_now_ms(). */
void positions_note(const char* id, int surah, int64_t ms, int64_t duration_ms, int urgent, long long now_ms);

/* The file was written that many times: the status's recent_seq. */
unsigned positions_writes(void);

/* fn is called after each write of the file, from the writer's thread
   with no lock held: the app and the page read the tracks played last
   again. NULL for none. */
void positions_on_write(void (*fn)(void));

/* The max tracks played last, the latest first, as JSON:
   [["id",surah,ms,duration_ms],...], ms 0 for a track that starts from
   its start. */
struct jbuf;
void positions_recent_json(struct jbuf* b, size_t max);

#endif
