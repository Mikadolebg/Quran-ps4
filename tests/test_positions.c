/* Where each track was left (daemon/positions.c): each recitation of a
   surah keeps its own place; near the start or the end, none; the places
   survive a restart through QR_POSITIONS, which the writer thread writes
   at once for a pause, a stop or a track that comes to the top, and every
   POSITIONS_SAVE_MS of playback otherwise; the tracks played longest ago
   make room for new ones. The tracks played last, the latest first, with
   those heard to the end.

   usage: test_positions */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "file.h"
#include "jbuf.h"
#include "paths.h"
#include "positions.h"
#include "repos.h"

#define MAHER   "maher-al-muaiqly-hafs-murattal"
#define HUSARY  "husary-hafs-murattal"
#define MINUTES (60 * 1000)

static void make_home(void)
{
    const char* dirs[] = {QR_ROOT, QR_ROOT "/user", QR_ROOT "/user/home", QR_HOME};
    for(size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        mkdir(dirs[i], 0755);
    unlink(QR_POSITIONS);
}

/* The user's example: Al-Baqarah left at 23 s with one reciter, at
   53 min with another; each starts again at its own place. */
static void own_places(void)
{
    make_home();
    CHECK_EQ_INT(positions_start(), 0);
    CHECK_EQ_INT(positions_get(MAHER, 2), 0);
    positions_note(MAHER, 2, 23000, 120 * MINUTES, 0, 1000);
    positions_note(HUSARY, 2, 53 * MINUTES, 120 * MINUTES, 1, 2000);
    CHECK_EQ_INT(positions_get(MAHER, 2), 23000);
    CHECK_EQ_INT(positions_get(HUSARY, 2), 53 * MINUTES);
    CHECK_EQ_INT(positions_get(MAHER, 3), 0);
    /* Near the start: from the start. Near the end: heard to the end,
       from the start too. Length unknown: kept. */
    positions_note(MAHER, 2, POSITIONS_MIN_MS - 1, 120 * MINUTES, 0, 3000);
    CHECK_EQ_INT(positions_get(MAHER, 2), 0);
    positions_note(MAHER, 2, 30000, 120 * MINUTES, 0, 3000);
    positions_note(MAHER, 2, 120 * MINUTES - POSITIONS_END_MS + 1, 120 * MINUTES, 1, 3000);
    CHECK_EQ_INT(positions_get(MAHER, 2), 0);
    positions_note(MAHER, 2, 45000, 0, 0, 3000);
    CHECK_EQ_INT(positions_get(MAHER, 2), 45000);
    CHECK_EQ_INT(positions_get(HUSARY, 2), 53 * MINUTES);
    positions_stop();
}

/* What a restart finds: the file holds the places, and only sound lines
   are read from it. */
static void kept_on_disk(void)
{
    make_home();
    CHECK_EQ_INT(positions_start(), 0);
    positions_note(MAHER, 18, 61000, 30 * MINUTES, 1, 1000);
    positions_flush(2000);
    positions_stop();
    size_t len;
    char* text = repos_read_file(QR_POSITIONS, &len);
    CHECK(text && strstr(text, MAHER ":18 61000 ") != NULL);
    free(text);
    CHECK_EQ_INT(positions_start(), 0);
    CHECK_EQ_INT(positions_get(MAHER, 18), 61000);
    positions_stop();
    const char* lines = MAHER ":19 70000 4\n"
                        "not an id:19 70000 5\n"
                        MAHER ":115 70000 6\n"
                        MAHER ":20 100 7\n"
                        MAHER ":21\n"
                        HUSARY ":1 9000 8\n";
    CHECK_EQ_INT(file_replace(QR_POSITIONS, lines, strlen(lines), 0644), 0);
    CHECK_EQ_INT(positions_start(), 0);
    CHECK_EQ_INT(positions_get(MAHER, 19), 70000);
    CHECK_EQ_INT(positions_get(MAHER, 20), 0);
    CHECK_EQ_INT(positions_get(MAHER, 21), 0);
    CHECK_EQ_INT(positions_get(HUSARY, 1), 9000);
    positions_stop();
}

/* Waits up to 2 s for the writes to reach n. */
static int writes_reach(unsigned n)
{
    for(int i = 0; i < 400 && positions_writes() < n; i++)
        usleep(5000);
    return positions_writes() >= n;
}

/* Playback writes now and then, a pause or a stop at once, and a track
   that comes to the top of those played; nothing changed, nothing
   written. */
static void written_when_due(void)
{
    make_home();
    CHECK_EQ_INT(positions_start(), 0);
    unsigned w = positions_writes();
    positions_note(MAHER, 1, 10000, 0, 0, 1000);
    CHECK(writes_reach(w + 1)); /* new at the top */
    w++;
    positions_note(MAHER, 1, 11000, 0, 0, 2000);
    usleep(50000);
    CHECK_EQ_INT(positions_writes(), w);
    positions_note(MAHER, 1, 12000, 0, 0, 1000 + POSITIONS_SAVE_MS);
    CHECK(writes_reach(w + 1));
    positions_note(MAHER, 1, 13000, 0, 0, 2000 + POSITIONS_SAVE_MS);
    usleep(50000);
    CHECK_EQ_INT(positions_writes(), w + 1);
    positions_note(MAHER, 1, 13000, 0, 1, 2100 + POSITIONS_SAVE_MS);
    CHECK(writes_reach(w + 2));
    /* The same place again, a pause: nothing new to write. */
    positions_note(MAHER, 1, 13000, 0, 1, 2200 + POSITIONS_SAVE_MS);
    usleep(50000);
    CHECK_EQ_INT(positions_writes(), w + 2);
    positions_flush(500); /* nothing waits: returns at once */
    positions_stop();
}

/* The tracks played last as the page gets them: the latest first, each
   once; one heard to the end stays, from its start, and so does a short
   one; a track not heard POSITIONS_MIN_MS is not among them. */
static void recent_list(void)
{
    make_home();
    CHECK_EQ_INT(positions_start(), 0);
    positions_note(MAHER, 2, 23000, 120 * MINUTES, 0, 1000);
    positions_note(HUSARY, 2, 53 * MINUTES, 120 * MINUTES, 1, 2000);
    positions_note(MAHER, 108, 9000, 12000, 1, 3000);  /* shorter than the end's margin */
    positions_note(MAHER, 1, 3000, 50000, 1, 4000);    /* heard 3 s: not yet */
    positions_note(MAHER, 2, 24000, 120 * MINUTES, 0, 5000); /* again: the latest */
    struct jbuf b = {0};
    positions_recent_json(&b, 10);
    CHECK(!b.failed && b.p);
    if(b.p)
        CHECK(!strcmp(b.p, "[[\"" MAHER "\",2,24000,7200000],[\"" MAHER "\",108,0,12000],[\"" HUSARY
                           "\",2,3180000,7200000]]"));
    free(b.p);
    /* Heard to the end: kept, from its start. */
    positions_note(HUSARY, 2, 120 * MINUTES - 1000, 120 * MINUTES, 1, 6000);
    CHECK_EQ_INT(positions_get(HUSARY, 2), 0);
    memset(&b, 0, sizeof(b));
    positions_recent_json(&b, 2);
    if(b.p)
        CHECK(!strcmp(b.p, "[[\"" HUSARY "\",2,0,7200000],[\"" MAHER "\",2,24000,7200000]]"));
    free(b.p);
    /* The list and its durations survive a restart. */
    positions_flush(2000);
    positions_stop();
    CHECK_EQ_INT(positions_start(), 0);
    memset(&b, 0, sizeof(b));
    positions_recent_json(&b, 1);
    if(b.p)
        CHECK(!strcmp(b.p, "[[\"" HUSARY "\",2,0,7200000]]"));
    free(b.p);
    positions_stop();
}

/* Each write is told, out of the writer's lock. */
static unsigned g_told;
static void told(void)
{
    __atomic_add_fetch(&g_told, 1, __ATOMIC_RELAXED);
}

static void write_told(void)
{
    make_home();
    CHECK_EQ_INT(positions_start(), 0);
    positions_on_write(told);
    unsigned w = positions_writes();
    positions_note(MAHER, 5, 10000, 0, 1, 1000);
    CHECK(writes_reach(w + 1));
    for(int i = 0; i < 400 && !__atomic_load_n(&g_told, __ATOMIC_RELAXED); i++)
        usleep(5000);
    CHECK_EQ_INT(__atomic_load_n(&g_told, __ATOMIC_RELAXED), 1);
    positions_on_write(NULL);
    positions_stop();
}

/* POSITIONS_MAX tracks at most: the one played longest ago goes. */
static void room_for_the_latest(void)
{
    make_home();
    CHECK_EQ_INT(positions_start(), 0);
    char id[32];
    for(int i = 0; i < POSITIONS_MAX; i++)
    {
        snprintf(id, sizeof(id), "reciter-%d", i);
        positions_note(id, 1, 10000, 0, 0, 1000 + i);
    }
    positions_note("reciter-0", 1, 20000, 0, 0, 5000); /* played again: the latest */
    positions_note("newest", 1, 30000, 0, 0, 6000);
    CHECK_EQ_INT(positions_get("newest", 1), 30000);
    CHECK_EQ_INT(positions_get("reciter-0", 1), 20000);
    CHECK_EQ_INT(positions_get("reciter-1", 1), 0);
    CHECK_EQ_INT(positions_get("reciter-2", 1), 10000);
    positions_stop();
}

int main(void)
{
    own_places();
    kept_on_disk();
    written_when_due();
    recent_list();
    write_told();
    room_for_the_latest();
    CHECK(system("rm -rf " QR_ROOT) == 0);
    return check_report("test_positions");
}
