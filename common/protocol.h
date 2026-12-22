#ifndef QURAN_PROTOCOL_H
#define QURAN_PROTOCOL_H

#include <stdint.h>

/* Messages between the app and the service over a local stream socket
   (QR_SOCKET). Both programs are built from these sources, so the
   structures travel as they are; magic and version reject anything else.
   The app sends qr_request; the service answers QR_CMD_STATUS and pushes
   a qr_status whenever its state changes, and once per second of
   playback. Lists too long for a message go through files of QR_HOME
   (common/paths.h): the queue the app writes before QR_CMD_PLAY_QUEUE,
   the downloads and the favourites the service writes, each announced by
   a number of the status that changes with it. */
#define QR_MAGIC    0x4e415251u /* "QRAN" */
#define QR_VERSION  1u
#define QR_ARG_MAX  256

/* How far a jump back or forward goes, in seconds: two settings of the
   app. */
#define QR_SEEK_STEP_MIN     1
#define QR_SEEK_STEP_MAX     600
#define QR_SEEK_STEP_DEFAULT 10

/* How far ←/→ move the volume, in percent: a setting of the app, kept by
   the service with the other playback settings. */
#define QR_VOLUME_STEP_MIN     1
#define QR_VOLUME_STEP_MAX     100
#define QR_VOLUME_STEP_DEFAULT 5

/* A track: a recitation's id (common/catalog.h) and a surah, written
   "id:surah" in text (the queue file, text arguments). */
#define QR_ID_MAX 64

enum qr_command
{
    QR_CMD_PLAY_QUEUE = 1, /* the queue file is read again; arg: the index to play */
    QR_CMD_TOGGLE_PAUSE,   /* pause, resume, or play again the last track */
    QR_CMD_STOP,
    QR_CMD_SEEK,           /* arg: relative move in ms */
    QR_CMD_SKIP,           /* arg: +1 next track of the queue, -1 previous */
    QR_CMD_VOLUME,         /* arg: 0 to 100 */
    QR_CMD_REPEAT,         /* arg: enum qr_repeat */
    QR_CMD_STATUS,         /* asks for a status at once */
    QR_CMD_QUIT,           /* stops playback and downloads and ends the service */
    QR_CMD_SEEK_STEPS,     /* arg: the jump back in seconds in the low 16 bits, forward in the high 16 */
    QR_CMD_DOWNLOAD,       /* text: "id:surah", or "id:0" for every surah of the recitation */
    QR_CMD_CANCEL,         /* text: "id:surah", "id:0", or "*" for every one: downloads not wanted any more */
    QR_CMD_REPOSITORIES,   /* the repositories' list changed, or arg 1: fetch them all again now */
    QR_CMD_WEB,            /* arg: 1 starts the remote control page (daemon/web.h), 0 stops it */
    QR_CMD_LANG,           /* arg: the console's number of the page's language (common/i18n.h) */
    QR_CMD_WEB_ADVANCED,   /* arg: 1 gives the page the app's lists (daemon/web.h), 0 takes them away */
    QR_CMD_FAVOURITE,      /* text: "id:surah", or "id:0" for the reciter; arg: 1 adds it, 0 removes it */
    QR_CMD_DELETE,         /* text: "id:surah": its downloaded file is deleted */
    QR_CMD_RESUME,         /* arg: 1, each track starts again where it was left (daemon/positions.h); 0, from its start */
    QR_CMD_VOLUME_STEP,    /* arg: QR_VOLUME_STEP_MIN to QR_VOLUME_STEP_MAX */
    QR_CMD_SCRUB,          /* arg: relative move in ms, a jump repeated while held: the scrub sound plays meanwhile */
    QR_CMD_SCRUB_SOUND,    /* arg: enum qr_scrub_sound */
    QR_CMD_PLAY,           /* what a button showing "play" asks: resume, or play again the last track; else nothing */
    QR_CMD_PAUSE,          /* what a button showing "pause" asks: pause while playing; else nothing */
    QR_CMD_SELECTION       /* arg: enum qr_selection, done to every track of the file QR_SELECTION */
};

/* What QR_CMD_SELECTION does to the tracks the app selected: one command
   and one write of each file for them all. */
enum qr_selection
{
    QR_SEL_FAVOURITE,   /* each track, or reciter, becomes a favourite */
    QR_SEL_UNFAVOURITE, /* each one is a favourite no more */
    QR_SEL_DOWNLOAD,
    QR_SEL_CANCEL,      /* their downloads not wanted any more */
    QR_SEL_DELETE,      /* their downloaded files deleted */
    QR_SEL_COUNT
};

/* The tracks played last the app lists, the latest first (QR_POSITIONS):
   each recitation of a surah once. */
#define QR_RECENT_MAX 20

/* What plays instead of the recitation while a jump is held (QR_CMD_SCRUB):
   no piece of it is heard cut up, only the sound chosen. */
enum qr_scrub_sound
{
    QR_SCRUB_SILENCE,
    QR_SCRUB_STREAM, /* water running over stones */
    QR_SCRUB_WIND,
    QR_SCRUB_WAVES,
    QR_SCRUB_COUNT
};

enum qr_state
{
    QR_STATE_STOPPED,
    QR_STATE_PLAYING,
    QR_STATE_PAUSED,
    QR_STATE_OPENING /* a track opens: its title is known, its sound not yet */
};

enum qr_repeat
{
    QR_REPEAT_OFF,   /* the rest of the queue, then stop */
    QR_REPEAT_TRACK,
    QR_REPEAT_QUEUE
};

/* Where the last error came from: the app words its message from it. */
enum qr_error_site
{
    QR_ERR_NONE,
    QR_ERR_OPEN,      /* the track could not be opened */
    QR_ERR_FORMAT,    /* not audio the service reads, or at a rate it does not convert */
    QR_ERR_READ,
    QR_ERR_DECODER,   /* the audio coprocessor refused the file */
    QR_ERR_AUDIO_OUT, /* the audio port refused or failed */
    QR_ERR_NETWORK,   /* no mirror of the track answers */
    QR_ERR_UNKNOWN    /* the recitation is in no repository */
};

struct qr_request
{
    uint32_t magic;
    uint32_t version;
    uint32_t command; /* enum qr_command */
    int32_t arg;
    char text[QR_ARG_MAX];
};

struct qr_status
{
    uint32_t magic;
    uint32_t version;
    uint32_t seq;          /* increases with every status sent */
    uint32_t pid;          /* of the service */
    uint32_t state;        /* enum qr_state */
    uint32_t repeat;       /* enum qr_repeat */
    uint32_t volume;       /* 0 to 100 */
    uint32_t sample_rate;  /* of the track */
    uint32_t bitrate_kbps;
    uint32_t channels;
    int64_t position_ms;
    int64_t duration_ms;   /* 0 when unknown */
    int32_t error;         /* code of the last error, 0 if none */
    uint32_t error_site;   /* enum qr_error_site */
    uint32_t waiting;      /* playback waits for the network */
    uint32_t seek_back_s;  /* the jumps, QR_SEEK_STEP_MIN to QR_SEEK_STEP_MAX */
    uint32_t seek_forward_s;
    int32_t queue_index;   /* the track playing or last played, -1 when none */
    uint32_t queue_length;
    uint32_t queue_seq;      /* the queue file the service read */
    uint32_t downloads_seq;  /* changes with the downloads file */
    uint32_t downloads_busy; /* downloads waiting or under way */
    uint32_t catalog_seq;    /* changes when a repository was fetched again */
    uint32_t surah;          /* of the track, 0 when none */
    char recitation[QR_ID_MAX];
    uint64_t buffered;       /* the 64ths of the track's file held (daemon/media.h) */
    uint32_t web_port;       /* of the remote control page, 0 when it is off */
    uint32_t web_advanced;   /* the page has the app's lists (QR_CMD_WEB_ADVANCED), even while it is off */
    uint32_t favourites_seq; /* changes with the favourites' files (daemon/favourites.h) */
    uint32_t resume;         /* QR_CMD_RESUME */
    uint32_t volume_step;    /* QR_CMD_VOLUME_STEP */
    uint32_t scrub_sound;    /* QR_CMD_SCRUB_SOUND */
    uint32_t recent_seq;     /* changes when QR_POSITIONS was written: the tracks played last */
};

#endif
