#ifndef QURAN_PLAYER_H
#define QURAN_PLAYER_H

#include <stdint.h>

#include "protocol.h"

/* The playback engine: one audio thread reads the tracks of a queue the
   service keeps (daemon/session.h), has them decoded, converts them to
   48 kHz and feeds the output port, paced by the port itself. It sleeps
   on a condition variable while nothing plays. A track may still be
   downloading: its reads wait for the network, and a command ends that
   wait at once. */

struct player_settings
{
    uint32_t volume; /* 0 to 100 */
    uint32_t repeat; /* enum qr_repeat */
    uint32_t seek_back_s, seek_forward_s; /* the app's jumps, kept for it */
    uint32_t resume;      /* 1: a track starts again where it was left (player_tracks.resume_at) */
    uint32_t volume_step; /* the app's step for ←/→, kept for it and for the page */
    uint32_t scrub_sound; /* enum qr_scrub_sound: what plays while a jump is held */
};

/* Called after a command changed a setting, to save it. */
typedef void (*player_settings_fn)(const struct player_settings* s);

/* Called after every change of the status (state, track, settings,
   error) and once per second of playback, from the audio thread or from
   player_request()'s caller, with no player lock held. */
typedef void (*player_notify_fn)(void* ctx);

/* The queue, as the player reads it. Every function is required but
   resume_at and left_at, which may be NULL. */
struct player_tracks
{
    /* How many tracks it holds. */
    int (*count)(void* ctx);
    /* Opens track i: 0 with the descriptor to read in *fd (the queue's,
       never closed by the player), or -1 with *site set (enum
       qr_error_site). */
    int (*open)(void* ctx, int i, int* fd, uint32_t* site);
    /* The player no longer reads the track it opened last. */
    void (*close)(void* ctx);
    /* A command waits: a read waiting for the network gives up at once.
       Each queued command calls interrupt() when it comes and resume()
       when the player takes it: reads wait again once every interrupt()
       has its resume(), whichever track is open by then. */
    void (*interrupt)(void* ctx);
    void (*resume)(void* ctx);
    /* Where the track just opened was left, in ms, to start there while
       the resume setting is on; 0 for its start. */
    int64_t (*resume_at)(void* ctx);
    /* The track open was played up to ms of duration_ms (0 when unknown):
       every second of playback (urgent 0), and when it pauses, stops,
       ends or gives way to another (urgent 1). Never for a track that did
       not start playing: its place stays as it was. */
    void (*left_at)(void* ctx, int64_t ms, int64_t duration_ms, int urgent);
    void* ctx;
};

struct player;

int player_create(struct player** out, const struct player_settings* s, const struct player_tracks* tracks,
                  player_notify_fn notify, void* ctx);

/* Stops playback, closes the port and joins the audio thread. */
void player_destroy(struct player* p);

/* Hands a command (enum qr_command: PLAY_QUEUE to REPEAT, SEEK_STEPS,
   RESUME, VOLUME_STEP, SCRUB, SCRUB_SOUND, PLAY or PAUSE) to the audio thread and
   returns at once; the settings take effect at once. A SCRUB, a jump
   repeated while its key is held, moves the place without reading the
   track: the scrub sound plays until PLAYER_SCRUB_HOLD_MS pass without
   another, then the track plays from the place reached. */
#define PLAYER_SCRUB_HOLD_MS 300
void player_request(struct player* p, uint32_t command, int32_t arg);

/* Current state; magic, version, seq, pid and the queue's fields other
   than queue_index are left to the caller. */
void player_status(struct player* p, struct qr_status* st);

void player_get_settings(struct player* p, struct player_settings* s);

#endif
