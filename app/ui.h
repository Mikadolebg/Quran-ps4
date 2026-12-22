#ifndef QURAN_UI_H
#define QURAN_UI_H

#include <stddef.h>
#include <stdint.h>

#include "canvas.h"
#include "data.h"
#include "protocol.h"
#include "search.h"
#include "surah.h"

/* The app's screens: what they show (ui_draw) and what the buttons do
   (ui_key). Nothing here touches the console or a file: the same code
   draws the host renders (tools/render). */

enum ui_key
{
    KEY_UP = 1,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_CROSS,
    KEY_CIRCLE,
    KEY_TRIANGLE,
    KEY_SQUARE,
    KEY_L1,
    KEY_R1,
    KEY_L2,
    KEY_R2,
    KEY_OPTIONS,
    KEY_RSTICK_UP,   /* right stick up: in the OPTIONS menu a larger text, else a page up */
    KEY_RSTICK_DOWN, /* right stick down: a smaller text, or a page down */
    KEY_R3,          /* right stick pressed */
    KEY_LSTICK_LEFT,  /* left stick sideways: a jump back on the lists (a scrub while held), ← in a menu */
    KEY_LSTICK_RIGHT, /* a jump forward, or → */
    KEY_RSTICK_LEFT,  /* right stick sideways: the volume on the lists, as ←/→ */
    KEY_RSTICK_RIGHT
};

enum ui_screen
{
    UI_STARTING, /* message: what is being started */
    UI_BROWSE,
    UI_FAILED    /* message and detail say what failed */
};

/* The lists, L1/R1 going from one to the next. */
enum ui_tab
{
    TAB_SURAHS,     /* the surahs of the reciter chosen */
    TAB_RECITERS,
    TAB_FAVOURITES,
    TAB_DOWNLOADS,
    TAB_RECENT,     /* the tracks played last, the latest first (data.recent) */
    TAB_COUNT
};

/* The tracks played last: the first ones, then a line before the others. */
#define UI_RECENT_FIRST 5

/* The favourites shown (MENU_FILTER). */
enum fav_filter
{
    FAV_SHOW_ALL,
    FAV_SHOW_DOWNLOADED,     /* their file whole on the console */
    FAV_SHOW_NOT_DOWNLOADED, /* the others, downloads under way or failed among them */
    FAV_FILTER_COUNT
};

/* A question asked before an action (app/confirm.c). */
enum ui_confirm
{
    CONFIRM_NONE,
    CONFIRM_DELETE,        /* the file of confirm_track */
    CONFIRM_SEL_DELETE,    /* the files of the rows chosen */
    CONFIRM_SEL_FAVOURITE, /* every row chosen a favourite */
    CONFIRM_SEL_UNFAVOURITE
};

enum ui_action_kind
{
    UA_NONE,
    UA_REDRAW,        /* only the screen changed */
    UA_COMMAND,       /* send command, arg, text to the service */
    UA_PLAY,          /* play the focused list from the focused track (ui_queue) */
    UA_FAVOURITES,    /* the favourites changed or their order did: to save */
    UA_RECITATION,    /* the reciter chosen changed: to save */
    UA_DELETE,        /* delete the file of text ("id:surah") */
    UA_STOP_SERVICE,
    UA_RETRY,         /* from UI_FAILED */
    UA_TEXT_SIZE,     /* arg: the new text size, to save */
    UA_LANGUAGE,      /* the language picked changed (ui_set_language), to save */
    UA_THEME,         /* arg: the theme now in use (app/theme.h), to save */
    UA_NOTICE_LATER,  /* the notice read: shown again at the next launch */
    UA_NOTICE_NEVER,  /* the notice read and kept in mind: not shown again for this install */
    UA_SEARCH,        /* the system's keyboard, for the search of the list shown (ui_search) */
    UA_SELECTION      /* arg: enum qr_selection, for the tracks of batch (app/select.c) */
};

struct ui_action
{
    enum ui_action_kind kind;
    uint32_t command;
    int32_t arg;
    char text[QR_ARG_MAX];
};

/* Text sizes offered with the right stick, in pixels. */
#define UI_TEXT_MIN     30
#define UI_TEXT_DEFAULT 30

/* The OPTIONS menu: what can be done with the focused row. */
#define UI_MENU_MAX 10

/* What the OPTIONS menu offers, by the focused row. */
enum menu_item
{
    MENU_FAVOURITE,    /* add or remove */
    MENU_DOWNLOAD,     /* the focused track */
    MENU_CANCEL,       /* its download under way */
    MENU_DELETE,       /* its file */
    MENU_DOWNLOAD_ALL, /* every surah of the reciter */
    MENU_CANCEL_ALL,   /* every download not whole */
    MENU_RIWAYA,       /* ←/→: the reciters shown */
    MENU_ORDER,        /* ←/→: the favourites' order */
    MENU_SEARCH,       /* the system's keyboard, to find a surah or a reciter (UA_SEARCH) */
    MENU_SEARCH_CLEAR, /* the list again without its search */
    MENU_SELECT,       /* rows chosen one by one, for an action on them all (app/select.c) */
    MENU_FILTER,       /* ←/→: the favourites shown (enum fav_filter) */
    MENU_SETTINGS,
    /* While rows are chosen, what is done with them. */
    MENU_SEL_ALL,
    MENU_SEL_NONE,
    MENU_SEL_FAVOURITE,   /* each one a favourite */
    MENU_SEL_UNFAVOURITE, /* none a favourite */
    MENU_SEL_DOWNLOAD,
    MENU_SEL_CANCEL,      /* their downloads under way */
    MENU_SEL_DELETE,      /* their files */
    MENU_SEL_END
};

struct ui
{
    enum ui_screen screen;
    int text_px;
    int enter_cross; /* 1: cross confirms and circle goes back; 0: the reverse */
    struct data* data;
    int tab;
    size_t focus[TAB_COUNT];
    size_t top[TAB_COUNT]; /* first row shown; kept by ui_draw so that focus shows */
    char recitation[QR_ID_MAX]; /* the reciter TAB_SURAHS shows */
    char riwaya[CATALOG_WORD_MAX]; /* the reciters shown: of this riwaya, every one when empty */
    size_t* reciters;   /* catalog indices of the reciters' rows (ui_data_changed): */
    size_t nreciters;
    size_t reciters_favs; /* the first rows, the favourite reciters, then every reciter again */
    int notice_open;   /* the notice on how to listen (app/notice.c) covers the screen */
    int menu_open;
    int menu_focus;
    int menu[UI_MENU_MAX]; /* enum menu_item */
    int menu_count;
    int options_open;
    int options_tab;   /* the settings' tab shown, L1/R1 going through them (app/settings.c) */
    int options_focus;
    int options_top;   /* first settings row shown when they scroll; kept by ui_draw */
    int options_shown; /* the settings rows shown when the panel last drew or took a key */
    int page_rows;     /* the rows the list showed when last drawn: a page of the right stick */
    /* The searches of the surahs and of the reciters ("" for none), and
       the surahs the first one finds. */
    char query[TAB_COUNT][SEARCH_MAX];
    uint8_t found[SURAH_COUNT];
    size_t nfound;
    /* The favourites shown (enum fav_filter), and their rows: indices of
       data->fav (ui_data_changed). */
    int fav_filter;
    size_t* favs;
    size_t nfavs;
    /* Rows chosen with the confirm button for the menu to act on them
       all (app/select.c): their tracks, a reciter with surah 0. */
    int selecting;
    struct track_ref* picks;
    size_t npicks, picks_cap;
    /* The tracks of the last UA_SELECTION, for app/main.c. */
    struct track_ref* batch;
    size_t nbatch, batch_cap;
    /* The question asked before an action (enum ui_confirm), its focused
       answer (0 the action, 1 cancel) and what it is about. */
    int confirm;
    int confirm_focus;
    struct track_ref confirm_track;
    int service_up;
    int have_status;
    struct qr_status st;
    int volume_target; /* last volume asked and not yet in st, or -1 */
    /* The playback settings the service keeps (QR_CMD_VOLUME_STEP,
       QR_CMD_SEEK_STEPS), as its status last said or as just asked. */
    int volume_step;   /* QR_VOLUME_STEP_MIN to QR_VOLUME_STEP_MAX */
    int seek_back_s;   /* how far the right stick jumps, QR_SEEK_STEP_MIN to QR_SEEK_STEP_MAX */
    int seek_forward_s;
    long long held_ms; /* how long the key that repeats has been held, 0 for a press */
    char message[160];
    char detail[200];
    char address[48];  /* the console's address on the network, for the remote control page, or "" */
    int lang_choice;   /* the language picked: an index of i18n_langs, or -1 for the system's */
    int lang_system;   /* the system's language, an index of i18n_langs */
};

/* The system's language is taken to be the one in use (common/i18n.h). */
void ui_init(struct ui* u, struct data* d, int text_px, int enter_cross);
void ui_free(struct ui* u);

/* The language picked (an index of i18n_langs, or -1 for the system's)
   and the system's: the app shows in the language that results. */
void ui_set_language(struct ui* u, int choice, int system);

/* The language shown: an index of i18n_langs. */
int ui_language(const struct ui* u);

/* 1 when px is one of the offered text sizes. */
int ui_text_size_valid(int px);

/* The catalog, the favourites or the files changed: the lists follow,
   their focus kept in range. */
void ui_data_changed(struct ui* u);

/* The search of the list shown (TAB_SURAHS or TAB_RECITERS): what it
   finds shows, from its first row; "", or a query of only spaces and
   marks, shows the whole list again. */
void ui_search(struct ui* u, const char* query);

/* Chooses the reciter of TAB_SURAHS: id, or the default one when id is
   not in the catalog. */
void ui_choose_recitation(struct ui* u, const char* id);

struct ui_action ui_key(struct ui* u, enum ui_key key);

/* A status from the service. */
void ui_status(struct ui* u, const struct qr_status* st);

/* The volume shown: the last one asked while the service catches up. */
int ui_volume(const struct ui* u);

/* The tracks of the focused list, in order, for UA_PLAY: their count
   (max at most), with the index to start from in *start. */
size_t ui_queue(const struct ui* u, char (*ids)[QR_ID_MAX], int* surahs, size_t max, size_t* start);

/* A length of time in seconds as the app writes it: "45 s", "2 min",
   "1 min 30 s", in the language shown. */
void ui_duration(char* out, size_t n, int seconds);

/* The labels of the footer hints shown now (at most max); their count. */
size_t ui_hint_labels(const struct ui* u, const char** out, size_t max);

void ui_draw(struct ui* u, struct canvas* c);

#endif
