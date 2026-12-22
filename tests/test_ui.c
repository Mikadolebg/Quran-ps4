/* The buttons of app/ui.c over a small catalog: the four lists and their
   focus, playing a list (ui_queue) or choosing a reciter, the favourites,
   the playback keys, the text size, the volume, the OPTIONS menu of each
   list and file state with what its items send, the readings shown and
   the favourites' order, the settings panel (app/settings.c), the lists
   following the data, the footer's labels (app/footer.c), the screens
   before the lists, the drawing, and the language with the texts of
   i18n/. Nothing here reads or writes a file. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "fake.h"
#include "helpers.h"
#include "i18n.h"
#include "paths.h"
#include "theme.h"
#include "ui.h"
#include "ui_parts.h"

#define CHECK_STR(got, want)                                                                              \
    do                                                                                                    \
    {                                                                                                     \
        const char *check_got = (got), *check_want = (want);                                              \
        g_check_count++;                                                                                  \
        if(strcmp(check_got, check_want) != 0)                                                            \
        {                                                                                                 \
            g_check_failures++;                                                                           \
            fprintf(stderr, "%s:%d: %s == \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #got, check_got, \
                    check_want);                                                                          \
        }                                                                                                 \
    } while(0)

/* An action of ui_key, field by field. */
#define CHECK_ACTION(action, kind_, command_, arg_, text_) \
    do                                                     \
    {                                                      \
        struct ui_action check_action = (action);          \
        CHECK_EQ_INT(check_action.kind, kind_);            \
        CHECK_EQ_INT(check_action.command, command_);      \
        CHECK_EQ_INT(check_action.arg, arg_);              \
        CHECK_STR(check_action.text, text_);               \
    } while(0)

/* The recitations. MISHARY is app/ui.c's default one; HUSARY has six
   surahs only. */
#define MISHARY "mishary-rashid-alafasy-hafs-murattal"
#define BASIT   "basit-hafs-mujawwad"
#define HUSARY  "husary-warsh-murattal"
#define YASSIN  "yassin-warsh-murattal"

#define REC(id, name, riwaya, style, surahs)                                                                 \
    "{\"id\":\"" id "\",\"reciter\":\"" name "\",\"riwaya\":\"" riwaya "\",\"style\":\"" style "\",\"surahs\":\"" \
    surahs "\",\"urls\":[\"https://example.com/" id "/{sss}.mp3\"]}"
#define REC_MISHARY REC(MISHARY, "Mishary Rashid Alafasy", "hafs", "murattal", "1-114")
#define REC_BASIT   REC(BASIT, "Abdul Basit", "hafs", "mujawwad", "1-114")
#define REC_HUSARY  REC(HUSARY, "Mahmoud Khalil Al-Husary", "warsh", "murattal", "1-3,112-114")
#define REC_YASSIN  REC(YASSIN, "Yassin Al-Jazairi", "warsh", "murattal", "1-114")
#define REPO(list)  "{\"format\":\"quran-repo/1\",\"name\":\"Test\",\"recitations\":[" list "]}"

/* Out of order: catalog_sort puts them by reciter, BASIT, HUSARY, MISHARY,
   YASSIN. */
static const char kRepo[] = REPO(REC_YASSIN "," REC_MISHARY "," REC_HUSARY "," REC_BASIT);
/* Without the default recitation. */
static const char kWarsh[] = REPO(REC_YASSIN "," REC_HUSARY);
/* The default recitation and one other. */
static const char kTwo[] = REPO(REC_YASSIN "," REC_MISHARY);

/* The settings' rows (app/settings.c), the remote control page running:
   their tab times 16 plus their place in it, top to bottom. */
#define AT(tab, place) ((tab) * 16 + (place))
#define TAB_OF(row)    ((row) / 16)
#define PLACE(row)     ((row) % 16)
enum
{
    ROW_LANG = AT(0, 0),
    ROW_THEME,
    ROW_RESUME = AT(1, 0),
    ROW_REPEAT,
    ROW_SEEK_BACK,
    ROW_SEEK_FORWARD,
    ROW_VOLUME_STEP,
    ROW_SCRUB_SOUND,
    ROW_REPOSITORIES = AT(2, 0),
    ROW_WEB,
    ROW_WEB_ADVANCED,
    ROW_STOP
};
#define SETTINGS_TABS 3
/* Where a row is while the page is off: the advanced page's row is not
   shown, and the rows below it come up one. */
#define OFF(row) ((row) > ROW_WEB_ADVANCED ? (row) - 1 : (row))

#define MINUS "\xe2\x88\x92"

/* ------------------------------------------------------------------ */
/* Data                                                                */

/* Replaces the catalog with the recitations of text, sorted. */
static void load_catalog(struct data* d, const char* text, int count)
{
    catalog_free(&d->catalog);
    CHECK_EQ_INT(catalog_add(&d->catalog, text, strlen(text), 0), count);
    catalog_sort(&d->catalog);
}

/* The catalog of kRepo, without favourites or files. */
static void make_data(struct data* d)
{
    memset(d, 0, sizeof(*d));
    load_catalog(d, kRepo, 4);
}

/* A favourite set by hand, the list then sorted as data_load_favourites()
   leaves it. */
static void put_favourite(struct data* d, const char* id, int surah, int64_t added)
{
    struct favourite* grown = realloc(d->fav, (d->nfav + 1) * sizeof(*grown));
    CHECK(grown != NULL);
    if(!grown)
        return;
    d->fav = grown;
    struct favourite* f = &d->fav[d->nfav++];
    memset(f, 0, sizeof(*f));
    snprintf(f->id, sizeof(f->id), "%s", id);
    f->surah = surah;
    f->added = added;
    data_sort_favourites(d, d->fav_order);
}

/* A file set by hand, at the end: callers keep data_load_files()' order,
   by reciter, then surah. */
static void put_file(struct data* d, const char* id, int surah, int state)
{
    struct file_item* grown = realloc(d->files, (d->nfiles + 1) * sizeof(*grown));
    CHECK(grown != NULL);
    if(!grown)
        return;
    d->files = grown;
    struct file_item* f = &d->files[d->nfiles++];
    memset(f, 0, sizeof(*f));
    snprintf(f->id, sizeof(f->id), "%s", id);
    f->surah = surah;
    f->state = state;
    f->held = state == FILE_WHOLE ? 2000000 : state == FILE_ACTIVE ? 500000 : 0;
    f->size = state == FILE_WHOLE || state == FILE_ACTIVE ? 2000000 : -1;
}

/* HUSARY's surah 112 whole; MISHARY's surah 1 whole, 2 downloading, 3
   waiting, 4 failed. */
static void put_files(struct data* d)
{
    put_file(d, HUSARY, 112, FILE_WHOLE);
    put_file(d, MISHARY, 1, FILE_WHOLE);
    put_file(d, MISHARY, 2, FILE_ACTIVE);
    put_file(d, MISHARY, 3, FILE_WAITING);
    put_file(d, MISHARY, 4, FILE_FAILED);
}

/* ------------------------------------------------------------------ */
/* The UI                                                              */

/* The lists as app/main.c shows them once the data is read, no reciter
   saved: the default one. */
static void browse(struct ui* u, struct data* d, int enter_cross)
{
    ui_init(u, d, UI_TEXT_DEFAULT, enter_cross);
    ui_choose_recitation(u, "");
    ui_data_changed(u);
    u->screen = UI_BROWSE;
}

static void done(struct ui* u, struct data* d)
{
    ui_free(u);
    data_free(d);
}

static enum ui_key confirm_key(const struct ui* u)
{
    return u->enter_cross ? KEY_CROSS : KEY_CIRCLE;
}

static enum ui_key back_key(const struct ui* u)
{
    return u->enter_cross ? KEY_CIRCLE : KEY_CROSS;
}

static void press(struct ui* u, enum ui_key key, int times)
{
    for(int i = 0; i < times; i++)
        ui_key(u, key);
}

/* A status from the service: state, with the track id:surah (surah 0:
   none), the volume at 70, repeat off. */
static void set_status(struct ui* u, uint32_t state, const char* id, int surah)
{
    struct qr_status st;
    memset(&st, 0, sizeof(st));
    st.magic = QR_MAGIC;
    st.version = QR_VERSION;
    st.state = state;
    st.volume = 70;
    st.repeat = QR_REPEAT_OFF;
    st.queue_index = -1;
    st.surah = (uint32_t)surah;
    snprintf(st.recitation, sizeof(st.recitation), "%s", id);
    ui_status(u, &st);
}

/* The same status with another volume, or repeat mode. */
static void set_volume(struct ui* u, uint32_t volume)
{
    struct qr_status st = u->st;
    st.volume = volume;
    ui_status(u, &st);
}

static void set_repeat(struct ui* u, uint32_t repeat)
{
    struct qr_status st = u->st;
    st.repeat = repeat;
    ui_status(u, &st);
}

/* Appends s to out, after sep unless out is empty. */
static void join(char* out, size_t cap, const char* sep, const char* s)
{
    size_t len = strlen(out);
    snprintf(out + len, cap - len, "%s%s", len ? sep : "", s);
}

/* The favourites in their order: "id:surah id:surah". */
static const char* favourites_of(const struct data* d)
{
    static char out[1024];
    out[0] = 0;
    for(size_t i = 0; i < d->nfav; i++)
    {
        char track[QR_ID_MAX + 16];
        snprintf(track, sizeof(track), "%s:%d", d->fav[i].id, d->fav[i].surah);
        join(out, sizeof(out), " ", track);
    }
    return out;
}

/* The Reciters list: "id id". */
static const char* reciters_of(const struct ui* u)
{
    static char out[1024];
    out[0] = 0;
    for(size_t i = 0; i < u->nreciters; i++)
        join(out, sizeof(out), " ", u->data->catalog.list[u->reciters[i]].id);
    return out;
}

/* ui_queue's tracks (max at most): "id:surah id:surah", the index to start
   from in *start. */
static const char* queue_of(const struct ui* u, size_t max, size_t* start)
{
    static char ids[SURAH_COUNT][QR_ID_MAX];
    static int surahs[SURAH_COUNT];
    static char out[SURAH_COUNT * (QR_ID_MAX + 16)];
    size_t n = ui_queue(u, ids, surahs, max < SURAH_COUNT ? max : SURAH_COUNT, start);
    out[0] = 0;
    for(size_t i = 0; i < n; i++)
    {
        char track[QR_ID_MAX + 16];
        snprintf(track, sizeof(track), "%s:%d", ids[i], surahs[i]);
        join(out, sizeof(out), " ", track);
    }
    return out;
}

/* The footer's labels: "Volume|Menu". */
static const char* hints_of(const struct ui* u)
{
    static char out[512];
    const char* labels[16];
    size_t n = ui_hint_labels(u, labels, 16);
    out[0] = 0;
    for(size_t i = 0; i < n; i++)
        join(out, sizeof(out), "|", labels[i]);
    return out;
}

/* Opens the OPTIONS menu: its items, named. The menu stays open. */
static const char* menu_items(struct ui* u)
{
    static const char* const kNames[] = {
        [MENU_FAVOURITE] = "favourite", [MENU_DOWNLOAD] = "download",         [MENU_CANCEL] = "cancel",
        [MENU_DELETE] = "delete",       [MENU_DOWNLOAD_ALL] = "download all", [MENU_RIWAYA] = "riwaya",
        [MENU_ORDER] = "order",         [MENU_SETTINGS] = "settings",         [MENU_CANCEL_ALL] = "cancel all",
        [MENU_SEARCH] = "search",       [MENU_SEARCH_CLEAR] = "whole list",   [MENU_SELECT] = "select",
        [MENU_FILTER] = "filter",       [MENU_SEL_ALL] = "sel all",           [MENU_SEL_NONE] = "sel none",
        [MENU_SEL_FAVOURITE] = "sel favourite", [MENU_SEL_UNFAVOURITE] = "sel unfavourite",
        [MENU_SEL_DOWNLOAD] = "sel download",   [MENU_SEL_CANCEL] = "sel cancel",
        [MENU_SEL_DELETE] = "sel delete",       [MENU_SEL_END] = "sel end",
    };
    static char out[256];
    CHECK_EQ_INT(ui_key(u, KEY_OPTIONS).kind, UA_REDRAW);
    CHECK_EQ_INT(u->menu_open, 1);
    CHECK_EQ_INT(u->menu_focus, 0);
    out[0] = 0;
    for(int i = 0; i < u->menu_count; i++)
        join(out, sizeof(out), ", ", kNames[u->menu[i]]);
    return out;
}

/* Moves the open menu's focus down to item. */
static void menu_go(struct ui* u, enum menu_item item)
{
    while(u->menu[u->menu_focus] != (int)item && u->menu_focus + 1 < u->menu_count)
        ui_key(u, KEY_DOWN);
    CHECK_EQ_INT(u->menu[u->menu_focus], item);
}

/* Opens the menu and confirms item: what that does. */
static struct ui_action menu_pick(struct ui* u, enum menu_item item)
{
    CHECK_EQ_INT(ui_key(u, KEY_OPTIONS).kind, UA_REDRAW);
    menu_go(u, item);
    return ui_key(u, confirm_key(u));
}

/* Opens the settings from the menu, on the tab of row (R1 going round
   from the tab shown last), focused on row. */
static void open_settings(struct ui* u, int row)
{
    CHECK_ACTION(menu_pick(u, MENU_SETTINGS), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u->menu_open, 0);
    CHECK_EQ_INT(u->options_open, 1);
    CHECK_EQ_INT(u->options_focus, 0);
    for(int i = 0; i < SETTINGS_TABS && u->options_tab != TAB_OF(row); i++)
        CHECK_EQ_INT(ui_key(u, KEY_R1).kind, UA_REDRAW);
    CHECK_EQ_INT(u->options_tab, TAB_OF(row));
    press(u, KEY_DOWN, PLACE(row));
    CHECK_EQ_INT(u->options_focus, PLACE(row));
}

/* ------------------------------------------------------------------ */
/* The lists                                                           */

/* L1/R1 go through Surahs, Reciters, Favourites, Downloads, Recent and
   round again; each list keeps its focus. */
static void tabs(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    put_favourite(&d, MISHARY, 1, 0);
    put_files(&d);
    browse(&u, &d, 1);
    CHECK_EQ_INT(u.tab, TAB_SURAHS);
    static const int kNext[] = {TAB_RECITERS, TAB_FAVOURITES, TAB_DOWNLOADS, TAB_RECENT, TAB_SURAHS};
    for(int i = 0; i < 5; i++)
    {
        CHECK_EQ_INT(ui_key(&u, KEY_R1).kind, UA_REDRAW);
        CHECK_EQ_INT(u.tab, kNext[i]);
    }
    /* Recent is one L1 from the first list. */
    CHECK_EQ_INT(ui_key(&u, KEY_L1).kind, UA_REDRAW);
    CHECK_EQ_INT(u.tab, TAB_RECENT);
    ui_key(&u, KEY_L1);
    CHECK_EQ_INT(u.tab, TAB_DOWNLOADS);

    press(&u, KEY_R1, 2);
    press(&u, KEY_DOWN, 3);
    ui_key(&u, KEY_R1);
    press(&u, KEY_DOWN, 2);
    press(&u, KEY_R1, 2);
    press(&u, KEY_DOWN, 4);
    CHECK_EQ_INT(u.tab, TAB_DOWNLOADS);
    press(&u, KEY_R1, 2);
    CHECK_EQ_INT(u.tab, TAB_SURAHS);
    CHECK_EQ_INT(u.focus[TAB_SURAHS], 3);
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 2);
    CHECK_EQ_INT(u.focus[TAB_FAVOURITES], 0);
    CHECK_EQ_INT(u.focus[TAB_DOWNLOADS], 4);
    done(&u, &d);
}

/* Presses key, held for held_ms: the focus it moved to. */
static size_t moved(struct ui* u, enum ui_key key, long long held_ms)
{
    u->held_ms = held_ms;
    CHECK_EQ_INT(ui_key(u, key).kind, UA_REDRAW);
    return u->focus[u->tab];
}

/* ↑/↓ move a row; held 1.5 s, 5 rows; held 4 s, 20 rows. The ends stop
   them. */
static void moving(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_NONE);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 0), 1);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 1499), 2);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 1500), 7);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 3999), 12);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 4000), 32);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 60000), 52);
    press(&u, KEY_DOWN, 3);
    CHECK_EQ_INT(u.focus[TAB_SURAHS], 112);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 4000), 113); /* the last surah */
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(u.focus[TAB_SURAHS], 113);
    CHECK_EQ_INT(moved(&u, KEY_UP, 4000), 93);
    CHECK_EQ_INT(moved(&u, KEY_UP, 0), 92);
    CHECK_EQ_INT(moved(&u, KEY_UP, 1500), 87);
    u.focus[TAB_SURAHS] = 3;
    CHECK_EQ_INT(moved(&u, KEY_UP, 4000), 0);
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_NONE);

    /* Four reciters; no favourites. */
    ui_key(&u, KEY_R1);
    CHECK_EQ_INT(moved(&u, KEY_DOWN, 1500), 3);
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    ui_key(&u, KEY_R1);
    u.held_ms = 0;
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_NONE);
    CHECK_EQ_INT(u.focus[TAB_FAVOURITES], 0);
    done(&u, &d);
}

/* ✕ on a surah plays the reciter's surahs from it (ui_queue), the ones it
   lacks left out; on the track loaded it pauses and resumes it, as □. */
static void play_surahs(void)
{
    static char ids[SURAH_COUNT][QR_ID_MAX];
    static int surahs[SURAH_COUNT];
    struct data d;
    struct ui u;
    size_t start;
    make_data(&d);
    browse(&u, &d, 1);
    CHECK_STR(u.recitation, MISHARY);
    u.focus[TAB_SURAHS] = 4; /* surah 5 */
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_PLAY, 0, 0, "");
    CHECK_EQ_INT(ui_queue(&u, ids, surahs, SURAH_COUNT, &start), SURAH_COUNT);
    CHECK_EQ_INT(start, 4);
    CHECK_STR(ids[0], MISHARY);
    CHECK_EQ_INT(surahs[0], 1);
    CHECK_STR(ids[113], MISHARY);
    CHECK_EQ_INT(surahs[113], 114);
    /* No more than max tracks. */
    u.focus[TAB_SURAHS] = 1;
    CHECK_STR(queue_of(&u, 3, &start), MISHARY ":1 " MISHARY ":2 " MISHARY ":3");
    CHECK_EQ_INT(start, 1);

    /* Six surahs only. */
    ui_choose_recitation(&u, HUSARY);
    u.focus[TAB_SURAHS] = 112; /* surah 113 */
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_PLAY, 0, 0, "");
    CHECK_STR(queue_of(&u, SURAH_COUNT, &start),
              HUSARY ":1 " HUSARY ":2 " HUSARY ":3 " HUSARY ":112 " HUSARY ":113 " HUSARY ":114");
    CHECK_EQ_INT(start, 4);
    u.focus[TAB_SURAHS] = 3; /* surah 4: not there */
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);

    /* The track loaded, playing or paused; another surah, or the same
       one by another reciter, plays. */
    ui_choose_recitation(&u, MISHARY);
    u.focus[TAB_SURAHS] = 4;
    set_status(&u, QR_STATE_PLAYING, MISHARY, 5);
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_TOGGLE_PAUSE, 0, "");
    set_status(&u, QR_STATE_PAUSED, MISHARY, 5);
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_TOGGLE_PAUSE, 0, "");
    /* While it opens, ✕ again changes nothing: it is no pause. */
    set_status(&u, QR_STATE_OPENING, MISHARY, 5);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);
    u.focus[TAB_SURAHS] = 5;
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_PLAY);
    u.focus[TAB_SURAHS] = 4;
    set_status(&u, QR_STATE_PAUSED, MISHARY, 5);
    u.focus[TAB_SURAHS] = 5;
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_PLAY);
    u.focus[TAB_SURAHS] = 4;
    ui_choose_recitation(&u, BASIT);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_PLAY);
    /* Stopped, the last track is not loaded any more. */
    ui_choose_recitation(&u, MISHARY);
    set_status(&u, QR_STATE_STOPPED, MISHARY, 5);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_PLAY);
    done(&u, &d);
}

/* ✕ on Favourites and Downloads plays that list from the focused track;
   tracks the catalog does not have are left out, and do not play. */
static void play_lists(void)
{
    struct data d;
    struct ui u;
    size_t start;
    make_data(&d);
    put_favourite(&d, MISHARY, 2, 0);
    put_favourite(&d, HUSARY, 50, 0);           /* a surah it lacks */
    put_favourite(&d, "gone-recitation", 1, 0); /* in no repository */
    put_favourite(&d, BASIT, 1, 0);
    put_files(&d);
    CHECK_STR(favourites_of(&d), BASIT ":1 gone-recitation:1 " MISHARY ":2 " HUSARY ":50");
    browse(&u, &d, 1);
    press(&u, KEY_R1, 2);
    u.focus[TAB_FAVOURITES] = 2;
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_PLAY, 0, 0, "");
    CHECK_STR(queue_of(&u, SURAH_COUNT, &start), BASIT ":1 " MISHARY ":2");
    CHECK_EQ_INT(start, 1);
    u.focus[TAB_FAVOURITES] = 1;
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);
    u.focus[TAB_FAVOURITES] = 3;
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);

    ui_key(&u, KEY_R1);
    u.focus[TAB_DOWNLOADS] = 2;
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_PLAY, 0, 0, "");
    CHECK_STR(queue_of(&u, SURAH_COUNT, &start),
              HUSARY ":112 " MISHARY ":1 " MISHARY ":2 " MISHARY ":3 " MISHARY ":4");
    CHECK_EQ_INT(start, 2);
    done(&u, &d);
}

/* ✕ on a reciter chooses it (UA_RECITATION: app/main.c saves
   u.recitation) and shows its surahs, the same surah focused. */
static void choose_reciter(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    u.focus[TAB_SURAHS] = 6;
    ui_key(&u, KEY_R1);
    CHECK_STR(reciters_of(&u), BASIT " " HUSARY " " MISHARY " " YASSIN);
    ui_key(&u, KEY_DOWN);
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_RECITATION, 0, 0, "");
    CHECK_STR(u.recitation, HUSARY);
    CHECK_EQ_INT(u.tab, TAB_SURAHS);
    CHECK_EQ_INT(u.focus[TAB_SURAHS], 6);
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 1);
    /* On a reciter, △ marks the reciter, not a surah (favourite_reciters()). */
    ui_key(&u, KEY_R1);
    CHECK_EQ_INT(ui_key(&u, KEY_TRIANGLE).kind, UA_FAVOURITES);
    CHECK_EQ_INT(d.nfav, 0);
    CHECK_EQ_INT(d.nfav_reciters, 1);
    done(&u, &d);
}

/* With ○ to confirm (the system's setting) the two swap: ○ plays,
   chooses and picks; ✕ stops and closes. */
static void circle_confirms(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 0);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE); /* nothing to stop */
    CHECK_EQ_INT(ui_key(&u, KEY_CIRCLE).kind, UA_PLAY);
    set_status(&u, QR_STATE_PLAYING, MISHARY, 1);
    CHECK_ACTION(ui_key(&u, KEY_CIRCLE), UA_COMMAND, QR_CMD_TOGGLE_PAUSE, 0, "");
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_STOP, 0, "");
    ui_key(&u, KEY_OPTIONS);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_REDRAW);
    CHECK_EQ_INT(u.menu_open, 0);
    ui_key(&u, KEY_OPTIONS);
    CHECK_ACTION(ui_key(&u, KEY_CIRCLE), UA_FAVOURITES, 0, 0, MISHARY ":1");
    ui_key(&u, KEY_R1);
    CHECK_EQ_INT(ui_key(&u, KEY_CIRCLE).kind, UA_RECITATION);
    CHECK_STR(u.recitation, BASIT);
    done(&u, &d);
}

/* △ adds the focused track to the favourites or takes it out
   (UA_FAVOURITES with "id:surah"); the Favourites list follows, its
   focus kept in range. */
static void favourites(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    u.focus[TAB_SURAHS] = 2;
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, MISHARY ":3");
    CHECK(data_is_favourite(&d, MISHARY, 3));
    u.focus[TAB_SURAHS] = 0;
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, MISHARY ":1");
    ui_choose_recitation(&u, BASIT);
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, BASIT ":1");
    CHECK_STR(favourites_of(&d), BASIT ":1 " MISHARY ":1 " MISHARY ":3");
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, BASIT ":1");
    CHECK(!data_is_favourite(&d, BASIT, 1));
    CHECK_STR(favourites_of(&d), MISHARY ":1 " MISHARY ":3");
    /* A surah the reciter lacks cannot be one. */
    ui_choose_recitation(&u, HUSARY);
    u.focus[TAB_SURAHS] = 3;
    CHECK_EQ_INT(ui_key(&u, KEY_TRIANGLE).kind, UA_NONE);
    CHECK_EQ_INT(d.nfav, 2);

    /* On Favourites: the last row taken out, the focus goes up. */
    press(&u, KEY_R1, 2);
    ui_key(&u, KEY_DOWN);
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, MISHARY ":3");
    CHECK_EQ_INT(d.nfav, 1);
    CHECK_EQ_INT(u.focus[TAB_FAVOURITES], 0);
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, MISHARY ":1");
    CHECK_EQ_INT(d.nfav, 0);
    CHECK_EQ_INT(ui_key(&u, KEY_TRIANGLE).kind, UA_NONE);
    done(&u, &d);
}

/* □ pauses and resumes, the back button stops, L2/R2 go to the previous
   or next track, the left stick sideways jumps by the seek settings:
   only while a track is loaded, whatever the list shows. */
static void playback_keys(void)
{
    static const enum ui_key kKeys[] = {KEY_SQUARE,    KEY_CIRCLE,       KEY_L2, KEY_R2,
                                        KEY_LSTICK_LEFT, KEY_LSTICK_RIGHT};
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    /* No status, stopped, or no surah: nothing loaded. */
    for(size_t i = 0; i < sizeof(kKeys) / sizeof(kKeys[0]); i++)
    {
        CHECK_EQ_INT(ui_key(&u, kKeys[i]).kind, UA_NONE);
        set_status(&u, QR_STATE_STOPPED, MISHARY, 1);
        CHECK_EQ_INT(ui_key(&u, kKeys[i]).kind, UA_NONE);
        set_status(&u, QR_STATE_PLAYING, "", 0);
        CHECK_EQ_INT(ui_key(&u, kKeys[i]).kind, UA_NONE);
        u.have_status = 0;
    }

    set_status(&u, QR_STATE_PLAYING, MISHARY, 1);
    ui_key(&u, KEY_R1);
    CHECK_ACTION(ui_key(&u, KEY_SQUARE), UA_COMMAND, QR_CMD_TOGGLE_PAUSE, 0, "");
    CHECK_ACTION(ui_key(&u, KEY_CIRCLE), UA_COMMAND, QR_CMD_STOP, 0, "");
    CHECK_ACTION(ui_key(&u, KEY_L2), UA_COMMAND, QR_CMD_SKIP, -1, "");
    CHECK_ACTION(ui_key(&u, KEY_R2), UA_COMMAND, QR_CMD_SKIP, 1, "");
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_LEFT), UA_COMMAND, QR_CMD_SEEK, -10000, "");
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_RIGHT), UA_COMMAND, QR_CMD_SEEK, 10000, "");
    CHECK_ACTION(ui_key(&u, KEY_R3), UA_SEARCH, 0, TAB_RECITERS, ""); /* the list's search */
    u.seek_back_s = 15;
    u.seek_forward_s = 90;
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_LEFT), UA_COMMAND, QR_CMD_SEEK, -15000, "");
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_RIGHT), UA_COMMAND, QR_CMD_SEEK, 90000, "");
    set_status(&u, QR_STATE_PAUSED, MISHARY, 1);
    CHECK_ACTION(ui_key(&u, KEY_SQUARE), UA_COMMAND, QR_CMD_TOGGLE_PAUSE, 0, "");
    done(&u, &d);
}

/* The searches of the surahs and of the reciters (ui_search, typed on the
   system's keyboard): what each finds shows, its count at the top; the
   whole list plays on from a surah found; R3 and the menu open it, the
   menu shows the whole list again. */
static void search_lists(void)
{
    struct data d;
    struct ui u;
    struct canvas c = {malloc((size_t)1920 * 1080 * 4), 1920, 1080, 1920};
    CHECK(c.px != NULL);
    if(!c.px)
        return;
    make_data(&d);
    browse(&u, &d, 1);
    const char* id;
    int surah;
    CHECK_ACTION(ui_key(&u, KEY_R3), UA_SEARCH, 0, TAB_SURAHS, "");
    ui_search(&u, "baqara");
    CHECK(ui_focused_track(&u, &id, &surah) && surah == 2 && !strcmp(id, MISHARY));
    CHECK(!ui_row_track(&u, TAB_SURAHS, 1, &id, &surah));
    fake_font_clear();
    ui_draw(&u, &c);
    CHECK(strstr(fake_font_drawn(), "|“baqara”: 1 found|") != NULL);
    ui_search(&u, "18");
    CHECK(ui_focused_track(&u, &id, &surah) && surah == 18);
    ui_search(&u, "al");
    CHECK(ui_row_track(&u, TAB_SURAHS, 3, &id, &surah) && surah > 4);
    /* A surah found plays with the whole list on from it. */
    ui_search(&u, "kahf");
    size_t start;
    queue_of(&u, SURAH_COUNT, &start);
    CHECK_EQ_INT(start, 17);
    /* Nothing found: said so. */
    ui_search(&u, "xqzw");
    CHECK(!ui_focused_track(&u, &id, &surah));
    fake_font_clear();
    ui_draw(&u, &c);
    CHECK(strstr(fake_font_drawn(), "Nothing matches “xqzw”") != NULL);
    /* The menu: the search, and the whole list again. */
    CHECK_EQ_INT(ui_key(&u, KEY_OPTIONS).kind, UA_REDRAW);
    menu_go(&u, MENU_SEARCH);
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_SEARCH, 0, TAB_SURAHS, "");
    CHECK_EQ_INT(ui_key(&u, KEY_OPTIONS).kind, UA_REDRAW);
    menu_go(&u, MENU_SEARCH_CLEAR);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_REDRAW);
    CHECK(ui_row_track(&u, TAB_SURAHS, 113, &id, &surah) && surah == 114);
    ui_search(&u, "   ");
    CHECK(ui_row_track(&u, TAB_SURAHS, 113, &id, &surah));
    /* The reciters, by a name however spelt, in Latin letters or Arabic;
       none on the favourites. */
    ui_key(&u, KEY_R1);
    CHECK_EQ_INT(u.tab, TAB_RECITERS);
    ui_search(&u, "housary");
    CHECK_EQ_INT((int)u.nreciters, 1);
    CHECK_STR(d.catalog.list[u.reciters[0]].id, HUSARY);
    ui_search(&u, "");
    CHECK_EQ_INT((int)u.nreciters, 4);
    ui_key(&u, KEY_R1);
    CHECK_EQ_INT(ui_key(&u, KEY_R3).kind, UA_NONE);
    ui_search(&u, "x");
    CHECK_EQ_INT(u.tab, TAB_FAVOURITES);
    free(c.px);
    done(&u, &d);
}

/* The right stick up and down in the OPTIONS menu, and there only: the
   text size, 30, 33 or 36. */
static void zoom(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    ui_init(&u, &d, UI_TEXT_DEFAULT, 1); /* the starting screen */
    CHECK_EQ_INT(u.text_px, 30);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_NONE);
    ui_free(&u);
    browse(&u, &d, 1);
    ui_key(&u, KEY_OPTIONS);
    CHECK_ACTION(ui_key(&u, KEY_RSTICK_UP), UA_TEXT_SIZE, 0, 33, "");
    CHECK_ACTION(ui_key(&u, KEY_RSTICK_UP), UA_TEXT_SIZE, 0, 36, "");
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_NONE);
    CHECK_EQ_INT(u.text_px, 36);
    CHECK_ACTION(ui_key(&u, KEY_RSTICK_DOWN), UA_TEXT_SIZE, 0, 33, "");
    CHECK_ACTION(ui_key(&u, KEY_RSTICK_DOWN), UA_TEXT_SIZE, 0, 30, "");
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(u.menu_open, 1);
    /* Not in the settings it opens, nor on the lists. */
    ui_key(&u, KEY_OPTIONS);
    open_settings(&u, ROW_LANG);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_NONE);
    ui_key(&u, KEY_CIRCLE);
    CHECK_EQ_INT(u.options_open, 0);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_NONE); /* a page up from the top */
    CHECK_EQ_INT(u.text_px, 30);
    ui_free(&u);
    /* A size it does not offer: the default. */
    ui_init(&u, &d, 31, 1);
    CHECK_EQ_INT(u.text_px, UI_TEXT_DEFAULT);
    ui_init(&u, &d, 36, 1);
    CHECK_EQ_INT(u.text_px, 36);
    done(&u, &d);
}

/* The right stick up and down on a list: the focus and the view a page,
   the rows the list showed, the focus keeping its place on screen; at
   the ends, the first or the last row. The hint shows on a list longer
   than a page. */
static void pages(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    CHECK_EQ_INT(u.tab, TAB_SURAHS);
    u.page_rows = 8;
    u.focus[TAB_SURAHS] = 2;
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_DOWN).kind, UA_REDRAW);
    CHECK_EQ_INT((int)u.focus[TAB_SURAHS], 10);
    CHECK_EQ_INT((int)u.top[TAB_SURAHS], 8);
    ui_key(&u, KEY_RSTICK_DOWN);
    CHECK_EQ_INT((int)u.focus[TAB_SURAHS], 18);
    CHECK_EQ_INT((int)u.top[TAB_SURAHS], 16);
    ui_key(&u, KEY_RSTICK_UP);
    CHECK_EQ_INT((int)u.focus[TAB_SURAHS], 10);
    CHECK_EQ_INT((int)u.top[TAB_SURAHS], 8);
    ui_key(&u, KEY_RSTICK_UP);
    CHECK_EQ_INT((int)u.focus[TAB_SURAHS], 2);
    CHECK_EQ_INT((int)u.top[TAB_SURAHS], 0);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_REDRAW);
    CHECK_EQ_INT((int)u.focus[TAB_SURAHS], 0);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_NONE);
    u.focus[TAB_SURAHS] = SURAH_COUNT - 3;
    u.top[TAB_SURAHS] = SURAH_COUNT - 8;
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_DOWN).kind, UA_REDRAW);
    CHECK_EQ_INT((int)u.focus[TAB_SURAHS], SURAH_COUNT - 1);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(u.text_px, UI_TEXT_DEFAULT);
    CHECK(strstr(hints_of(&u), "Page by page") != NULL);
    /* A list a page holds: no hint, the stick still goes to its ends. */
    u.page_rows = SURAH_COUNT;
    CHECK(strstr(hints_of(&u), "Page by page") == NULL);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_REDRAW);
    CHECK_EQ_INT((int)u.focus[TAB_SURAHS], 0);
    done(&u, &d);
}

/* ←/→: the volume by its step (5 at first) within 0 to 100, going on
   from the last volume asked while the service has not caught up. */
static void volume(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    CHECK_EQ_INT(ui_volume(&u), 70); /* before any status */
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_VOLUME, 75, "");
    set_status(&u, QR_STATE_PLAYING, MISHARY, 1); /* 70: behind */
    CHECK_EQ_INT(ui_volume(&u), 75);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_VOLUME, 80, "");
    set_volume(&u, 75);
    CHECK_EQ_INT(u.volume_target, 80);
    set_volume(&u, 80); /* caught up */
    CHECK_EQ_INT(u.volume_target, -1);
    CHECK_EQ_INT(ui_volume(&u), 80);
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_VOLUME, 75, "");
    set_volume(&u, 75);
    u.volume_step = 30;
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_VOLUME, 100, "");
    set_volume(&u, 100);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, 70);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, 40);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, 10);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, 0);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    /* The right stick sideways is the volume too. */
    set_volume(&u, 0);
    CHECK_ACTION(ui_key(&u, KEY_RSTICK_RIGHT), UA_COMMAND, QR_CMD_VOLUME, 30, "");
    set_volume(&u, 30);
    CHECK_ACTION(ui_key(&u, KEY_RSTICK_LEFT), UA_COMMAND, QR_CMD_VOLUME, 0, "");
    /* In the settings, the left stick sideways is ←/→ (a value goes
       round), the right one nothing. */
    open_settings(&u, ROW_THEME);
    int theme = theme_in_use();
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_RIGHT).kind, UA_NONE);
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_RIGHT), UA_THEME, 0, (theme + 1) % THEME_COUNT, "");
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_LEFT), UA_THEME, 0, theme, "");
    ui_key(&u, KEY_OPTIONS);
    done(&u, &d);
}

/* ------------------------------------------------------------------ */
/* The menu                                                            */

/* OPTIONS offers what can be done with the focused row: on a track, the
   favourite and what its file's state allows; choosing several rows in a
   list that has some; every surah of the reciter on Surahs and Reciters;
   the readings shown on Reciters; the order and those shown on
   Favourites; the settings everywhere. */
static void menu_offers(void)
{
    static const struct
    {
        size_t row;
        const char* items;
    } kSurahs[] = {
        /* Downloads under way: "cancel all" on every row. */
        {0, "favourite, delete, select, search, download all, cancel all, settings"},           /* 1: whole */
        {1, "favourite, cancel, select, search, download all, cancel all, settings"},           /* 2: downloading */
        {2, "favourite, cancel, select, search, download all, cancel all, settings"},           /* 3: waiting */
        {3, "favourite, download, cancel, select, search, download all, cancel all, settings"}, /* 4: failed */
        {4, "favourite, download, select, search, download all, cancel all, settings"},         /* 5: no file */
    };
    struct data d;
    struct ui u;
    make_data(&d);
    put_files(&d);
    put_favourite(&d, BASIT, 7, 0);
    browse(&u, &d, 1);
    for(size_t i = 0; i < sizeof(kSurahs) / sizeof(kSurahs[0]); i++)
    {
        u.focus[TAB_SURAHS] = kSurahs[i].row;
        CHECK_STR(menu_items(&u), kSurahs[i].items);
        ui_key(&u, KEY_OPTIONS);
    }
    ui_choose_recitation(&u, HUSARY);
    u.focus[TAB_SURAHS] = 3; /* surah 4: not there */
    CHECK_STR(menu_items(&u), "select, search, download all, cancel all, settings");
    ui_key(&u, KEY_OPTIONS);
    ui_key(&u, KEY_R1);
    CHECK_STR(menu_items(&u), "favourite, select, search, download all, cancel all, riwaya, settings");
    ui_key(&u, KEY_OPTIONS);
    ui_key(&u, KEY_R1);
    CHECK_STR(menu_items(&u), "favourite, download, select, cancel all, order, filter, settings");
    ui_key(&u, KEY_OPTIONS);
    ui_key(&u, KEY_R1); /* HUSARY's surah 112, whole */
    CHECK_STR(menu_items(&u), "favourite, delete, select, cancel all, settings");
    ui_key(&u, KEY_OPTIONS);
    done(&u, &d);

    /* Empty lists. */
    make_data(&d);
    browse(&u, &d, 1);
    press(&u, KEY_R1, 2);
    CHECK_STR(menu_items(&u), "order, filter, settings");
    ui_key(&u, KEY_OPTIONS);
    ui_key(&u, KEY_R1);
    CHECK_STR(menu_items(&u), "settings");
    ui_key(&u, KEY_OPTIONS);
    ui_key(&u, KEY_R1);
    CHECK_STR(menu_items(&u), "settings");
    done(&u, &d);
}

/* What the items send, the menu then closed; moving in it and closing
   it. */
static void menu_actions(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    put_files(&d);
    browse(&u, &d, 1);
    u.focus[TAB_SURAHS] = 4; /* surah 5, no file */
    CHECK_ACTION(menu_pick(&u, MENU_DOWNLOAD), UA_COMMAND, QR_CMD_DOWNLOAD, 0, MISHARY ":5");
    CHECK_EQ_INT(u.menu_open, 0);
    u.focus[TAB_SURAHS] = 1; /* downloading */
    CHECK_ACTION(menu_pick(&u, MENU_CANCEL), UA_COMMAND, QR_CMD_CANCEL, 0, MISHARY ":2");
    u.focus[TAB_SURAHS] = 3; /* failed: again, or forget it */
    CHECK_ACTION(menu_pick(&u, MENU_DOWNLOAD), UA_COMMAND, QR_CMD_DOWNLOAD, 0, MISHARY ":4");
    CHECK_ACTION(menu_pick(&u, MENU_CANCEL), UA_COMMAND, QR_CMD_CANCEL, 0, MISHARY ":4");
    u.focus[TAB_SURAHS] = 0; /* whole */
    /* A download deleted is asked first, cancel focused: back, or cancel
       confirmed, keeps it. */
    CHECK_ACTION(menu_pick(&u, MENU_DELETE), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.confirm, CONFIRM_DELETE);
    CHECK_EQ_INT(u.confirm_focus, 1);
    CHECK_EQ_INT(ui_key(&u, back_key(&u)).kind, UA_REDRAW);
    CHECK_EQ_INT(u.confirm, CONFIRM_NONE);
    menu_pick(&u, MENU_DELETE);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.confirm, CONFIRM_NONE);
    menu_pick(&u, MENU_DELETE);
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_REDRAW);
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_NONE);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_DELETE, 0, 0, MISHARY ":1");
    CHECK_EQ_INT(d.nfiles, 5); /* app/main.c deletes it */
    CHECK_ACTION(menu_pick(&u, MENU_FAVOURITE), UA_FAVOURITES, 0, 0, MISHARY ":1");
    CHECK(data_is_favourite(&d, MISHARY, 1));
    CHECK_ACTION(menu_pick(&u, MENU_DOWNLOAD_ALL), UA_COMMAND, QR_CMD_DOWNLOAD, 0, MISHARY ":0");
    /* On Reciters: the focused one, not chosen for it. */
    ui_key(&u, KEY_R1);
    ui_key(&u, KEY_DOWN);
    CHECK_ACTION(menu_pick(&u, MENU_DOWNLOAD_ALL), UA_COMMAND, QR_CMD_DOWNLOAD, 0, HUSARY ":0");
    CHECK_STR(u.recitation, MISHARY);
    CHECK_EQ_INT(u.tab, TAB_RECITERS);

    /* Seven items (downloads under way: "cancel all"): ↑/↓ stop at the
       ends, the lists' keys do nothing, back and OPTIONS close. */
    CHECK_ACTION(menu_pick(&u, MENU_CANCEL_ALL), UA_COMMAND, QR_CMD_CANCEL, 0, "*");
    ui_key(&u, KEY_OPTIONS);
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_NONE);
    for(int i = 0; i < 6; i++)
        CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_REDRAW);
    CHECK_EQ_INT(u.menu_focus, 6);
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    static const enum ui_key kIgnored[] = {KEY_L1, KEY_R1, KEY_TRIANGLE, KEY_SQUARE, KEY_L2, KEY_LEFT, KEY_RIGHT};
    for(size_t i = 0; i < sizeof(kIgnored) / sizeof(kIgnored[0]); i++)
        CHECK_EQ_INT(ui_key(&u, kIgnored[i]).kind, UA_NONE);
    CHECK_EQ_INT(u.tab, TAB_RECITERS);
    CHECK_EQ_INT(u.volume_target, -1);
    CHECK_EQ_INT(u.menu_open, 1);
    CHECK_EQ_INT(ui_key(&u, back_key(&u)).kind, UA_REDRAW);
    CHECK_EQ_INT(u.menu_open, 0);
    ui_key(&u, KEY_OPTIONS);
    CHECK_EQ_INT(ui_key(&u, KEY_OPTIONS).kind, UA_REDRAW);
    CHECK_EQ_INT(u.menu_open, 0);
    done(&u, &d);
}

/* The readings shown, on Reciters: ←/→ go through the catalog's riwayat,
   then every one again, both ways; the list follows from its first row,
   the menu still open. */
static void riwaya_filter(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    ui_key(&u, KEY_R1);
    press(&u, KEY_DOWN, 3);
    ui_key(&u, KEY_OPTIONS);
    menu_go(&u, MENU_RIWAYA);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_REDRAW, 0, 0, "");
    CHECK_STR(u.riwaya, "hafs");
    CHECK_STR(reciters_of(&u), BASIT " " MISHARY);
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 0);
    ui_key(&u, KEY_RIGHT);
    CHECK_STR(u.riwaya, "warsh");
    CHECK_STR(reciters_of(&u), HUSARY " " YASSIN);
    ui_key(&u, KEY_RIGHT);
    CHECK_STR(u.riwaya, "");
    CHECK_STR(reciters_of(&u), BASIT " " HUSARY " " MISHARY " " YASSIN);
    ui_key(&u, KEY_LEFT);
    CHECK_STR(u.riwaya, "warsh");
    ui_key(&u, KEY_LEFT);
    CHECK_STR(u.riwaya, "hafs");
    ui_key(&u, KEY_LEFT);
    CHECK_STR(u.riwaya, "");
    ui_key(&u, KEY_LEFT);
    CHECK_EQ_INT(u.menu_open, 1);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_REDRAW);
    CHECK_EQ_INT(u.menu_open, 0);
    CHECK_STR(u.riwaya, "warsh");
    /* ✕ chooses among the reciters shown; the filter outlives new data. */
    ui_key(&u, KEY_DOWN);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_RECITATION);
    CHECK_STR(u.recitation, YASSIN);
    ui_data_changed(&u);
    CHECK_STR(reciters_of(&u), HUSARY " " YASSIN);
    done(&u, &d);
}

/* The favourites' order, on Favourites: by surah, by reciter, newest
   first, and round again both ways (UA_FAVOURITES: to save). */
static void favourite_order(void)
{
#define BY_SURAH   MISHARY ":1 " YASSIN ":1 " BASIT ":2 " MISHARY ":2"
#define BY_RECITER BASIT ":2 " MISHARY ":1 " MISHARY ":2 " YASSIN ":1"
#define BY_ADDED   YASSIN ":1 " MISHARY ":2 " MISHARY ":1 " BASIT ":2"
    struct data d;
    struct ui u;
    make_data(&d);
    put_favourite(&d, MISHARY, 2, 300);
    put_favourite(&d, BASIT, 2, 100);
    put_favourite(&d, MISHARY, 1, 200);
    put_favourite(&d, YASSIN, 1, 400);
    CHECK_STR(favourites_of(&d), BY_SURAH);
    browse(&u, &d, 1);
    press(&u, KEY_R1, 2);
    ui_key(&u, KEY_OPTIONS);
    menu_go(&u, MENU_ORDER);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_FAVOURITES, 0, 0, "");
    CHECK_EQ_INT(d.fav_order, FAV_BY_RECITER);
    CHECK_STR(favourites_of(&d), BY_RECITER);
    ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(d.fav_order, FAV_BY_ADDED);
    CHECK_STR(favourites_of(&d), BY_ADDED);
    ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(d.fav_order, FAV_BY_SURAH);
    CHECK_STR(favourites_of(&d), BY_SURAH);
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_FAVOURITES, 0, 0, "");
    CHECK_STR(favourites_of(&d), BY_ADDED);
    CHECK_EQ_INT(u.menu_open, 1);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_REDRAW);
    CHECK_EQ_INT(u.menu_open, 0);
    CHECK_EQ_INT(d.fav_order, FAV_BY_ADDED);
    done(&u, &d);
#undef BY_SURAH
#undef BY_RECITER
#undef BY_ADDED
}

/* ------------------------------------------------------------------ */
/* The settings                                                        */

/* ↑/↓ go through the rows of a tab and stop at its ends; L1/R1 go from
   tab to tab, round, onto the first row, and the settings open on the
   tab shown last; back, OPTIONS and confirming a value close the panel;
   the action rows act when confirmed, then close, and ignore ←/→. */
static void settings_panel(int enter_cross)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, enter_cross);
    open_settings(&u, ROW_LANG);
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_REDRAW);
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(u.options_focus, PLACE(ROW_THEME));
    CHECK_EQ_INT(ui_key(&u, KEY_R1).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_tab, TAB_OF(ROW_RESUME));
    CHECK_EQ_INT(u.options_focus, 0);
    for(int row = 1; row <= PLACE(ROW_SCRUB_SOUND); row++)
        CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_REDRAW);
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_L1).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_tab, TAB_OF(ROW_LANG));
    CHECK_EQ_INT(ui_key(&u, KEY_L1).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_tab, TAB_OF(ROW_STOP));
    for(int row = 1; row <= PLACE(OFF(ROW_STOP)); row++)
        CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_REDRAW);
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_NONE);
    CHECK_EQ_INT(u.options_focus, PLACE(OFF(ROW_STOP)));
    CHECK_EQ_INT(ui_key(&u, KEY_UP).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_focus, PLACE(ROW_WEB));
    CHECK_EQ_INT(u.tab, TAB_SURAHS); /* the lists' tab stays */
    CHECK_ACTION(ui_key(&u, back_key(&u)), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.options_open, 0);
    CHECK_ACTION(menu_pick(&u, MENU_SETTINGS), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.options_tab, TAB_OF(ROW_STOP));
    CHECK_EQ_INT(ui_key(&u, KEY_OPTIONS).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_open, 0);
    open_settings(&u, ROW_VOLUME_STEP);
    CHECK_EQ_INT(ui_key(&u, confirm_key(&u)).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_open, 0);
    CHECK_EQ_INT(u.volume_step, QR_VOLUME_STEP_DEFAULT);

    open_settings(&u, ROW_REPOSITORIES);
    static const enum ui_key kIgnored[] = {KEY_LEFT, KEY_RIGHT, KEY_TRIANGLE, KEY_SQUARE, KEY_L2};
    for(size_t i = 0; i < sizeof(kIgnored) / sizeof(kIgnored[0]); i++)
        CHECK_EQ_INT(ui_key(&u, kIgnored[i]).kind, UA_NONE);
    CHECK_EQ_INT(u.tab, TAB_SURAHS);
    CHECK_EQ_INT(u.options_open, 1);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_COMMAND, QR_CMD_REPOSITORIES, 1, "");
    CHECK_EQ_INT(u.options_open, 0);
    open_settings(&u, OFF(ROW_STOP));
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_STOP_SERVICE, 0, 0, "");
    CHECK_EQ_INT(u.options_open, 0);
    done(&u, &d);
}

/* The repeat mode (sent to the service, shown once it answers) and the
   volume step change at once with ←/→. */
static void settings_values(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    open_settings(&u, ROW_REPEAT);
    /* Not known before a status. */
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    set_status(&u, QR_STATE_STOPPED, "", 0);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_REPEAT, QR_REPEAT_TRACK, "");
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_REPEAT, QR_REPEAT_QUEUE, "");
    CHECK_EQ_INT(u.st.repeat, QR_REPEAT_OFF);
    set_repeat(&u, QR_REPEAT_QUEUE);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_REPEAT, QR_REPEAT_OFF, "");

    press(&u, KEY_DOWN, ROW_VOLUME_STEP - ROW_REPEAT);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_VOLUME_STEP, 6, "");
    CHECK_EQ_INT(u.volume_step, 6);
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_VOLUME_STEP, 5, "");
    u.volume_step = QR_VOLUME_STEP_MIN;
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    u.volume_step = QR_VOLUME_STEP_MAX;
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK_EQ_INT(u.volume_step, 100);
    /* The service's value, as the remote control page may change it. */
    struct qr_status st = u.st;
    st.volume_step = 12;
    ui_status(&u, &st);
    CHECK_EQ_INT(u.volume_step, 12);
    u.volume_step = 6;
    ui_key(&u, KEY_RIGHT);
    ui_key(&u, KEY_CROSS);
    CHECK_EQ_INT(u.options_open, 0);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_VOLUME, 77, "");
    done(&u, &d);
}

/* Presses key held for held_ms on a jump's row: the jump after it, -1
   when the key did nothing. */
static int seek_step(struct ui* u, enum ui_key key, long long held_ms, const int* value)
{
    u->held_ms = held_ms;
    struct ui_action a = ui_key(u, key);
    if(a.kind == UA_NONE)
        return -1;
    if(a.kind != UA_COMMAND || a.command != QR_CMD_SEEK_STEPS)
        return -2;
    CHECK_EQ_INT(a.arg, u->seek_back_s | u->seek_forward_s << 16);
    return *value;
}

/* The jumps: a second at a time, by 5 s once held 1.5 s and by 10 s once
   held 4 s, landing on multiples of the step, from 1 s to 10 min; the
   right stick follows them. */
static void seek_steps(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    open_settings(&u, ROW_SEEK_BACK);
    CHECK_EQ_INT(u.seek_back_s, QR_SEEK_STEP_DEFAULT);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE); /* the service's: not before its status */
    set_status(&u, QR_STATE_STOPPED, "", 0);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_SEEK_STEPS, 11 | 10 << 16, "");
    CHECK_EQ_INT(u.seek_back_s, 11);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 1499, &u.seek_back_s), 12);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 1500, &u.seek_back_s), 15);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 3000, &u.seek_back_s), 20);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 4000, &u.seek_back_s), 30);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 60000, &u.seek_back_s), 40);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 0, &u.seek_back_s), 39);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 2000, &u.seek_back_s), 35);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 5000, &u.seek_back_s), 30);
    u.seek_back_s = 3;
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 5000, &u.seek_back_s), 1);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 0, &u.seek_back_s), -1);
    u.seek_back_s = 595;
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 5000, &u.seek_back_s), 600);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 0, &u.seek_back_s), -1);
    CHECK_EQ_INT(u.seek_forward_s, QR_SEEK_STEP_DEFAULT);
    ui_key(&u, KEY_DOWN);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 0, &u.seek_forward_s), 9);
    CHECK_EQ_INT(u.seek_back_s, 600);
    ui_key(&u, KEY_OPTIONS);
    set_status(&u, QR_STATE_PLAYING, MISHARY, 1);
    CHECK_EQ_INT(ui_key(&u, KEY_LSTICK_LEFT).arg, -600000);
    CHECK_EQ_INT(ui_key(&u, KEY_LSTICK_RIGHT).arg, 9000);
    CHECK_EQ_INT(ui_key(&u, KEY_LSTICK_RIGHT).command, QR_CMD_SEEK);
    /* Held, the jump repeats as a scrub: the service plays its sound. */
    u.held_ms = 400;
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_RIGHT), UA_COMMAND, QR_CMD_SCRUB, 9000, "");
    CHECK_ACTION(ui_key(&u, KEY_LSTICK_LEFT), UA_COMMAND, QR_CMD_SCRUB, -600000, "");
    u.held_ms = 0;
    /* The service's jumps, as the remote control page may set them. */
    struct qr_status st = u.st;
    st.seek_back_s = 30;
    st.seek_forward_s = 45;
    ui_status(&u, &st);
    CHECK_EQ_INT(ui_key(&u, KEY_LSTICK_LEFT).arg, -30000);
    CHECK_EQ_INT(ui_key(&u, KEY_LSTICK_RIGHT).arg, 45000);

    /* How a length reads. */
    char text[64];
    ui_duration(text, sizeof(text), 1);
    CHECK_STR(text, "1 s");
    ui_duration(text, sizeof(text), 59);
    CHECK_STR(text, "59 s");
    ui_duration(text, sizeof(text), 120);
    CHECK_STR(text, "2 min");
    ui_duration(text, sizeof(text), 90);
    CHECK_STR(text, "1 min 30 s");
    ui_duration(text, sizeof(text), 600);
    CHECK_STR(text, "10 min");
    done(&u, &d);
}

/* The settings panel drawn: 1 when its texts include text. */
static int settings_show(struct ui* u, struct canvas* c, const char* text)
{
    fake_font_clear();
    ui_draw(u, c);
    return strstr(fake_font_drawn(), text) != NULL;
}

/* The playback tab's own rows: resuming where each track was left, a
   switch, and the sound of a held jump, a value going round; both the
   service's, unknown before its status. */
static void playback_settings(void)
{
    struct data d;
    struct ui u;
    struct canvas c = {malloc((size_t)1920 * 1080 * 4), 1920, 1080, 1920};
    CHECK(c.px != NULL);
    if(!c.px)
        return;
    make_data(&d);
    browse(&u, &d, 1);
    open_settings(&u, ROW_RESUME);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);
    CHECK(settings_show(&u, &c, "|Resume where you left off|Each surah of each reciter starts again where you stopped it|"));
    set_status(&u, QR_STATE_STOPPED, "", 0);
    struct qr_status st = u.st;
    st.resume = 1;
    st.scrub_sound = QR_SCRUB_WAVES;
    ui_status(&u, &st);
    CHECK_STR(hints_of(&u), "Change|Tabs|Close");
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_RESUME, 0, "");
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_RESUME, 0, "");
    press(&u, KEY_DOWN, PLACE(ROW_SCRUB_SOUND));
    CHECK(settings_show(&u, &c, "|Sound while skipping|"));
    CHECK(settings_show(&u, &c, "|Waves|"));
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_SCRUB_SOUND, QR_SCRUB_SILENCE, "");
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_SCRUB_SOUND, QR_SCRUB_WIND, "");
    st.scrub_sound = QR_SCRUB_SILENCE;
    ui_status(&u, &st);
    CHECK(settings_show(&u, &c, "|Silence|"));
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_SCRUB_SOUND, QR_SCRUB_WAVES, "");
    CHECK_EQ_INT(u.options_open, 1);
    free(c.px);
    done(&u, &d);
}

/* The remote control: a switch the service holds, unknown before its
   first status; confirming, ← and → ask the service, the switch then
   following its status; the help line gives the page's address once the
   page runs. */
static void remote_control(void)
{
    struct data d;
    struct ui u;
    struct canvas c = {malloc((size_t)1920 * 1080 * 4), 1920, 1080, 1920};
    CHECK(c.px != NULL);
    if(!c.px)
        return;
    make_data(&d);
    browse(&u, &d, 1);
    u.service_up = 1;
    open_settings(&u, ROW_WEB);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK(settings_show(&u, &c, "|Remote control|A web page to control the recitation from a phone or a computer|"));
    set_status(&u, QR_STATE_STOPPED, "", 0);
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_WEB, 1, "");
    CHECK_EQ_INT(u.options_open, 1);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_WEB, 1, "");
    struct qr_status st = u.st;
    st.web_port = 8081;
    ui_status(&u, &st);
    CHECK(settings_show(&u, &c, "|Open http://<console address>:8081 on a phone or a computer on the same network|"));
    snprintf(u.address, sizeof(u.address), "192.168.0.11");
    CHECK(settings_show(&u, &c, "|Open http://192.168.0.11:8081 on a phone or a computer on the same network|"));
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_WEB, 0, "");
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_WEB, 0, "");
    CHECK_EQ_INT(u.options_open, 1);
    free(c.px);
    done(&u, &d);
}

/* The advanced page: a switch shown only while the page runs (never
   greyed out), off until the service says otherwise; confirming, ← and →
   ask the service. The focus stays on its row when the row comes or goes,
   and never lands on the row that stops the service. */
static void advanced_page(void)
{
    struct data d;
    struct ui u;
    struct canvas c = {malloc((size_t)1920 * 1080 * 4), 1920, 1080, 1920};
    CHECK(c.px != NULL);
    if(!c.px)
        return;
    make_data(&d);
    browse(&u, &d, 1);
    u.service_up = 1;
    open_settings(&u, ROW_WEB);
    CHECK(!settings_show(&u, &c, "Advanced page"));
    CHECK_EQ_INT(ui_key(&u, KEY_DOWN).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_focus, PLACE(OFF(ROW_STOP)));
    CHECK_ACTION(ui_key(&u, KEY_UP), UA_REDRAW, 0, 0, "");
    set_status(&u, QR_STATE_STOPPED, "", 0);
    CHECK(!settings_show(&u, &c, "Advanced page"));

    struct qr_status st = u.st;
    st.web_port = 8080;
    ui_status(&u, &st);
    CHECK_ACTION(ui_key(&u, KEY_DOWN), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.options_focus, PLACE(ROW_WEB_ADVANCED));
    CHECK(settings_show(&u, &c, "|Advanced page|The page also shows the lists: play any surah, download, set favourites|"));
    const char* labels[8];
    size_t n = ui_hint_labels(&u, labels, 8);
    CHECK(n >= 1 && !strcmp(labels[0], "Change"));
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_WEB_ADVANCED, 1, "");
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_COMMAND, QR_CMD_WEB_ADVANCED, 1, "");
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    CHECK_EQ_INT(u.options_open, 1);
    st.web_advanced = 1;
    ui_status(&u, &st);
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_WEB_ADVANCED, 0, "");
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_COMMAND, QR_CMD_WEB_ADVANCED, 0, "");
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    /* The page's switch stays itself. */
    CHECK_ACTION(ui_key(&u, KEY_UP), UA_REDRAW, 0, 0, "");
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_WEB, 0, "");

    /* The page stops while its row has the focus: the focus goes to the
       page's switch, not to the row below. */
    CHECK_ACTION(ui_key(&u, KEY_DOWN), UA_REDRAW, 0, 0, "");
    st.web_port = 0;
    ui_status(&u, &st);
    CHECK(!settings_show(&u, &c, "Advanced page"));
    CHECK_EQ_INT(u.options_focus, PLACE(ROW_WEB));
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_COMMAND, QR_CMD_WEB, 1, "");
    /* It comes back while the last row has the focus: the focus stays
       there. */
    CHECK_ACTION(ui_key(&u, KEY_DOWN), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.options_focus, PLACE(OFF(ROW_STOP)));
    st.web_port = 8080;
    ui_status(&u, &st);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    CHECK_EQ_INT(u.options_focus, PLACE(ROW_STOP));
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_STOP_SERVICE, 0, 0, "");
    free(c.px);
    done(&u, &d);
}

/* ------------------------------------------------------------------ */
/* The data changing                                                   */

/* ui_data_changed keeps every focus in range; a reciter the catalog lost
   gives way to the default one, else to the first. */
static void data_changed(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    put_files(&d);
    put_favourite(&d, MISHARY, 1, 0);
    put_favourite(&d, MISHARY, 2, 0);
    put_favourite(&d, MISHARY, 3, 0);
    browse(&u, &d, 1);
    u.focus[TAB_SURAHS] = 100;
    u.focus[TAB_RECITERS] = 3;
    u.focus[TAB_FAVOURITES] = 2;
    u.focus[TAB_DOWNLOADS] = 4;
    d.nfav = 1;
    d.nfiles = 2;
    ui_data_changed(&u);
    CHECK_EQ_INT(u.focus[TAB_SURAHS], 100);
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 3);
    CHECK_EQ_INT(u.focus[TAB_FAVOURITES], 0);
    CHECK_EQ_INT(u.focus[TAB_DOWNLOADS], 1);
    d.nfiles = 0;
    ui_data_changed(&u);
    CHECK_EQ_INT(u.focus[TAB_DOWNLOADS], 0);

    /* The reciter chosen gone: the default one. */
    ui_choose_recitation(&u, BASIT);
    load_catalog(&d, kTwo, 2);
    ui_data_changed(&u);
    CHECK_STR(u.recitation, MISHARY);
    CHECK_STR(reciters_of(&u), MISHARY " " YASSIN);
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 1);
    /* Without the default one: the first, by reciter. */
    load_catalog(&d, kWarsh, 2);
    ui_data_changed(&u);
    CHECK_STR(u.recitation, HUSARY);
    /* Still there: kept. */
    load_catalog(&d, kRepo, 4);
    ui_data_changed(&u);
    CHECK_STR(u.recitation, HUSARY);
    ui_choose_recitation(&u, YASSIN);
    CHECK_STR(u.recitation, YASSIN);
    ui_choose_recitation(&u, "nobody");
    CHECK_STR(u.recitation, MISHARY);
    ui_choose_recitation(&u, "");
    CHECK_STR(u.recitation, MISHARY);
    load_catalog(&d, kWarsh, 2);
    ui_data_changed(&u);
    ui_choose_recitation(&u, "nobody");
    CHECK_STR(u.recitation, HUSARY);

    /* No catalog at all: nothing to play or choose. */
    catalog_free(&d.catalog);
    ui_data_changed(&u);
    CHECK_STR(u.recitation, "");
    CHECK_EQ_INT(u.nreciters, 0);
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 0);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_TRIANGLE).kind, UA_NONE);
    CHECK_STR(menu_items(&u), "settings");
    ui_key(&u, KEY_OPTIONS);
    ui_key(&u, KEY_R1);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);
    CHECK_STR(menu_items(&u), "search, riwaya, settings");
    ui_key(&u, KEY_OPTIONS);
    done(&u, &d);
}

/* ------------------------------------------------------------------ */
/* The footer and the other screens                                    */

/* The footer's labels in the grid's order: on the left what acts on the
   track loaded, then on the focused row; a key that does nothing has
   none. The menu and the settings have their own. */
static void hints(void)
{
#define SEEK_10 MINUS "10 s / +10 s"
    struct data d;
    struct ui u;
    make_data(&d);
    put_favourite(&d, MISHARY, 2, 0);
    browse(&u, &d, 1);
    CHECK_STR(hints_of(&u), "Volume|Menu|Play|Add favourite|Lists|Page by page");
    set_status(&u, QR_STATE_PLAYING, MISHARY, 1);
    CHECK_STR(hints_of(&u), "Pause|Stop|Previous / next|Volume|Menu|Add favourite|" SEEK_10 "|Lists|Page by page");
    set_status(&u, QR_STATE_PAUSED, MISHARY, 1);
    ui_key(&u, KEY_DOWN);
    CHECK_STR(hints_of(&u),
              "Resume|Stop|Previous / next|Volume|Menu|Play|Remove favourite|" SEEK_10 "|Lists|Page by page");
    u.seek_back_s = 15;
    u.seek_forward_s = 90;
    CHECK_STR(hints_of(&u), "Resume|Stop|Previous / next|Volume|Menu|Play|Remove favourite|" MINUS
                            "15 s / +1 min 30 s|Lists|Page by page");
    /* A surah the reciter lacks, Reciters, an empty list. */
    set_status(&u, QR_STATE_STOPPED, "", 0);
    ui_choose_recitation(&u, HUSARY);
    u.focus[TAB_SURAHS] = 3;
    CHECK_STR(hints_of(&u), "Volume|Menu|Lists|Page by page");
    ui_key(&u, KEY_R1);
    CHECK_STR(hints_of(&u), "Volume|Menu|Choose|Add favourite|Lists|Page by page");
    press(&u, KEY_R1, 2);
    CHECK_STR(hints_of(&u), "Volume|Menu|Lists");

    /* The menu: ←/→ on a value. */
    press(&u, KEY_L1, 2);
    ui_key(&u, KEY_OPTIONS);
    CHECK_STR(hints_of(&u), "OK|Close");
    menu_go(&u, MENU_RIWAYA);
    CHECK_STR(hints_of(&u), "OK|Change|Close");
    ui_key(&u, KEY_OPTIONS);
    /* The settings: a value, an action, a switch. */
    open_settings(&u, ROW_LANG);
    CHECK_STR(hints_of(&u), "OK|Change|Tabs|Close");
    ui_key(&u, KEY_L1);
    CHECK_STR(hints_of(&u), "OK|Tabs|Close");
    ui_key(&u, KEY_DOWN);
    CHECK_STR(hints_of(&u), "Change|Tabs|Close");
    done(&u, &d);
#undef SEEK_10
}

/* Before the lists: only the text size while starting; on a failure,
   confirming retries. */
static void screens(void)
{
    static const enum ui_key kKeys[] = {KEY_CROSS, KEY_CIRCLE, KEY_OPTIONS, KEY_DOWN,
                                        KEY_R1,    KEY_SQUARE, KEY_LEFT,    KEY_TRIANGLE};
    struct data d;
    struct ui u;
    make_data(&d);
    ui_init(&u, &d, UI_TEXT_DEFAULT, 1);
    CHECK_EQ_INT(u.screen, UI_STARTING);
    for(size_t i = 0; i < sizeof(kKeys) / sizeof(kKeys[0]); i++)
        CHECK_EQ_INT(ui_key(&u, kKeys[i]).kind, UA_NONE);
    CHECK_STR(hints_of(&u), "");
    u.screen = UI_FAILED;
    CHECK_STR(hints_of(&u), "Retry");
    CHECK_ACTION(ui_key(&u, KEY_CROSS), UA_RETRY, 0, 0, "");
    CHECK_EQ_INT(ui_key(&u, KEY_CIRCLE).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_OPTIONS).kind, UA_NONE);
    u.enter_cross = 0;
    CHECK_EQ_INT(ui_key(&u, KEY_CIRCLE).kind, UA_RETRY);
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_RSTICK_UP).kind, UA_NONE); /* the text size is the menu's */
    done(&u, &d);
}

/* Every screen draws, under the sanitizers; the list and the settings
   scroll to keep their focus shown. */
static void drawing(void)
{
    struct data d;
    struct ui u;
    struct canvas c = {malloc((size_t)1920 * 1080 * 4), 1920, 1080, 1920};
    CHECK(c.px != NULL);
    if(!c.px)
        return;
    make_data(&d);
    put_files(&d);
    put_favourite(&d, MISHARY, 2, 0);
    put_favourite(&d, "gone-recitation", 1, 0);
    d.disk_bytes = 3500000000u; /* in GB */
    browse(&u, &d, 1);
    u.service_up = 1;
    set_status(&u, QR_STATE_PLAYING, MISHARY, 2);
    u.focus[TAB_SURAHS] = 113;
    ui_draw(&u, &c);
    CHECK(u.page_rows > 1); /* the page the right stick moves */
    CHECK_EQ_INT((int)u.top[TAB_SURAHS], 114 - u.page_rows);
    size_t top = u.top[TAB_SURAHS];
    CHECK(top > 0 && top <= 113);
    u.focus[TAB_SURAHS] = top - 1;
    ui_draw(&u, &c);
    CHECK_EQ_INT(u.top[TAB_SURAHS], top - 1);
    u.focus[TAB_SURAHS] = 0;
    ui_draw(&u, &c);
    CHECK_EQ_INT(u.top[TAB_SURAHS], 0);
    /* Each list and its menu in English, in a language with a decimal
       comma, and in one written right to left. */
    static const char* const kCodes[] = {"en", "fr", "ar"};
    for(size_t i = 0; i < sizeof(kCodes) / sizeof(kCodes[0]); i++)
    {
        int lang = find_language(kCodes[i]);
        CHECK(lang >= 0);
        ui_set_language(&u, lang, 0);
        for(int t = 0; t < TAB_COUNT; t++)
        {
            ui_key(&u, KEY_R1);
            ui_draw(&u, &c);
            ui_key(&u, KEY_OPTIONS);
            ui_draw(&u, &c);
            ui_key(&u, KEY_OPTIONS);
        }
    }
    ui_set_language(&u, -1, 0);
    /* The menu says the right stick sizes the text there; the lists, a
       page at a time. */
    fake_font_clear();
    ui_draw(&u, &c);
    CHECK(strstr(fake_font_drawn(), "Text size") == NULL);
    CHECK(strstr(fake_font_drawn(), "Page by page") != NULL);
    ui_key(&u, KEY_OPTIONS);
    fake_font_clear();
    ui_draw(&u, &c);
    CHECK(strstr(fake_font_drawn(), "Text size") != NULL);
    ui_key(&u, KEY_OPTIONS);
    /* The largest text: every row of every tab drawn; with less room
       than they need, the rows scroll with the focus. */
    u.text_px = 36;
    open_settings(&u, ROW_LANG);
    for(int t = 0; t < SETTINGS_TABS; t++)
    {
        for(int row = 0; row <= PLACE(ROW_SCRUB_SOUND); row++)
        {
            ui_draw(&u, &c);
            ui_key(&u, KEY_DOWN);
        }
        ui_key(&u, KEY_R1);
    }
    ui_key(&u, KEY_OPTIONS);
    open_settings(&u, ROW_SCRUB_SOUND);
    settings_draw(&u, &c, SAFE_Y + 520);
    CHECK(u.options_top > 0);
    press(&u, KEY_UP, PLACE(ROW_SCRUB_SOUND));
    settings_draw(&u, &c, SAFE_Y + 520);
    CHECK_EQ_INT(u.options_top, 0);
    ui_key(&u, KEY_OPTIONS);
    u.screen = UI_FAILED;
    ui_draw(&u, &c);
    u.screen = UI_STARTING;
    ui_draw(&u, &c);
    free(c.px);
    done(&u, &d);
}

/* ------------------------------------------------------------------ */
/* The language                                                        */

/* The language row: the system's, then each language in turn, both ways.
   The texts follow at once: the language picked, else the system's, a
   text it lacks in English. */
static void language(void)
{
    int fr = find_language("fr"), de = find_language("de");
    int last = (int)i18n_lang_count - 1;
    CHECK(fr > 0 && de > 0);
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    CHECK_EQ_INT(u.lang_choice, -1);
    CHECK_EQ_INT(ui_language(&u), 0);
    open_settings(&u, ROW_LANG);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_LANGUAGE, 0, 0, "");
    CHECK_EQ_INT(u.lang_choice, 0);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).arg, 1);
    CHECK_EQ_INT(i18n_in_use(), 1);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, 0);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, -1);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, last);
    CHECK_EQ_INT(i18n_in_use(), last);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).arg, -1);
    CHECK_EQ_INT(u.options_open, 1);

    ui_set_language(&u, -1, de);
    CHECK_EQ_INT(ui_language(&u), de);
    CHECK_EQ_INT(i18n_in_use(), de);
    ui_set_language(&u, fr, de);
    CHECK_EQ_INT(ui_language(&u), fr);
    CHECK_EQ_INT(i18n_in_use(), fr);
    ui_key(&u, KEY_CIRCLE);
    char want[512];
    snprintf(want, sizeof(want), "%s|%s|%s|%s|%s|%s", i18n_text(fr, "hint.volume"), i18n_text(fr, "hint.menu"),
             i18n_text(fr, "hint.play"), i18n_text(fr, "hint.favourite"), i18n_text(fr, "hint.lists"),
             i18n_text(fr, "hint.pages"));
    CHECK_STR(hints_of(&u), want);
    CHECK(strcmp(i18n_text(fr, "hint.play"), i18n_text(0, "hint.play")) != 0); /* French indeed */
    /* ui_init takes the language in use as the system's. */
    ui_free(&u);
    browse(&u, &d, 1);
    CHECK_EQ_INT(u.lang_system, fr);
    CHECK_EQ_INT(u.lang_choice, -1);

    /* Out of range: the system's, then English. */
    ui_set_language(&u, 99, -4);
    CHECK_EQ_INT(u.lang_choice, -1);
    CHECK_EQ_INT(u.lang_system, 0);
    CHECK_EQ_INT(i18n_in_use(), 0);
    CHECK_STR(hints_of(&u), "Volume|Menu|Play|Add favourite|Lists|Page by page");
    done(&u, &d);
}

/* ←/→ on the theme go through every theme and back, at once; each
   colour of the screens follows (app/theme.h). */
static void themes_row(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    CHECK_EQ_INT(theme_in_use(), THEME_NIGHT);
    open_settings(&u, ROW_THEME);
    for(int t = 1; t <= THEME_COUNT; t++)
    {
        CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_THEME, 0, t % THEME_COUNT, "");
        CHECK_EQ_INT(theme_in_use(), t % THEME_COUNT);
        CHECK(current_theme == &themes[t % THEME_COUNT]);
    }
    CHECK_ACTION(ui_key(&u, KEY_LEFT), UA_THEME, 0, THEME_COUNT - 1, "");
    CHECK_EQ_INT(theme_in_use(), THEME_COUNT - 1);
    CHECK_EQ_INT(u.options_open, 1);
    /* A value row: confirming closes the settings. */
    CHECK_EQ_INT(ui_key(&u, confirm_key(&u)).kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_open, 0);
    /* Out of range: the first theme. */
    theme_use(THEME_COUNT);
    CHECK_EQ_INT(theme_in_use(), THEME_NIGHT);
    theme_use(-1);
    CHECK_EQ_INT(theme_in_use(), THEME_NIGHT);
    /* Every theme has its name in English, and its colours differ. */
    for(int t = 0; t < THEME_COUNT; t++)
    {
        CHECK(strncmp(themes[t].name, "themes.", 7) == 0);
        CHECK(strcmp(i18n_text(0, themes[t].name), themes[t].name) != 0);
        CHECK(themes[t].text != themes[t].bg_top && themes[t].on_accent != themes[t].accent);
    }
    done(&u, &d);
}

/* △ on a reciter puts it in the favourites at the top of the list, above
   every reciter, and takes it out from either place; the focus stays on
   the same reciter. Of the riwaya shown, both parts. */
static void favourite_reciters(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    browse(&u, &d, 1);
    u.tab = TAB_RECITERS;
    CHECK_EQ_INT(u.reciters_favs, 0);
    CHECK_EQ_INT(u.nreciters, 4);
    u.focus[TAB_RECITERS] = 2; /* MISHARY */
    CHECK_STR(hints_of(&u), "Volume|Menu|Choose|Add favourite|Lists|Page by page");
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, MISHARY);
    CHECK_EQ_INT(u.reciters_favs, 1);
    CHECK_EQ_INT(u.nreciters, 5);
    CHECK_STR(d.catalog.list[u.reciters[0]].id, MISHARY);
    /* Still on MISHARY, a row lower: the favourite came above it. */
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 3);
    CHECK_STR(d.catalog.list[u.reciters[3]].id, MISHARY);
    CHECK_STR(hints_of(&u), "Volume|Menu|Choose|Remove favourite|Lists|Page by page");

    /* From the menu too, and in the order added. */
    u.focus[TAB_RECITERS] = 1; /* BASIT, in every reciter */
    CHECK_STR(menu_items(&u), "favourite, select, search, download all, riwaya, settings");
    ui_key(&u, KEY_OPTIONS);
    CHECK_ACTION(menu_pick(&u, MENU_FAVOURITE), UA_FAVOURITES, 0, 0, BASIT);
    CHECK_EQ_INT(d.nfav_reciters, 2);
    CHECK_STR(d.fav_reciters[0], MISHARY);
    CHECK_STR(d.fav_reciters[1], BASIT);
    /* The favourites at the top are in the catalog's order. */
    CHECK_EQ_INT(u.reciters_favs, 2);
    CHECK_STR(d.catalog.list[u.reciters[0]].id, BASIT);
    CHECK_STR(d.catalog.list[u.reciters[1]].id, MISHARY);

    /* Choosing a favourite at the top chooses that reciter. */
    u.focus[TAB_RECITERS] = 1;
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_RECITATION, 0, 0, "");
    CHECK_STR(u.recitation, MISHARY);
    u.tab = TAB_RECITERS;

    /* Only the riwaya shown: warsh has no favourite. */
    ui_key(&u, KEY_OPTIONS);
    menu_go(&u, MENU_RIWAYA);
    while(strcmp(u.riwaya, "warsh") != 0)
        ui_key(&u, KEY_RIGHT);
    ui_key(&u, back_key(&u));
    CHECK_EQ_INT(u.reciters_favs, 0);
    CHECK_EQ_INT(u.nreciters, 2);
    while(u.riwaya[0])
    {
        ui_key(&u, KEY_OPTIONS);
        menu_go(&u, MENU_RIWAYA);
        ui_key(&u, KEY_RIGHT);
        ui_key(&u, back_key(&u));
    }
    CHECK_EQ_INT(u.reciters_favs, 2);

    /* Out from the top: the row below comes up. */
    u.focus[TAB_RECITERS] = 0;
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, BASIT);
    CHECK_EQ_INT(u.reciters_favs, 1);
    CHECK_EQ_INT(u.focus[TAB_RECITERS], 0);
    CHECK_STR(d.catalog.list[u.reciters[0]].id, MISHARY);
    /* Out from every reciter: still on it. */
    u.focus[TAB_RECITERS] = 3; /* MISHARY, in every reciter */
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, MISHARY);
    CHECK_EQ_INT(u.reciters_favs, 0);
    CHECK_EQ_INT(u.nreciters, 4);
    CHECK_STR(d.catalog.list[u.reciters[u.focus[TAB_RECITERS]]].id, MISHARY);
    done(&u, &d);
}

/* data_load_files(): the whole files of QR_DATA, in folders named by a
   recitation id, then what the service lists in QR_DOWNLOADS, with its
   state; a file listed but not on disk is not whole (its menu offers to
   cancel it, not to delete it). A file the service deletes leaves the
   list at once; without the service, the app deletes it. */
static void files_listed(void)
{
    if(strncmp(QR_ROOT, "/tmp/", 5) != 0)
    {
        CHECK(!"build with -DQR_ROOT='\"/tmp/...\"' (build/build.sh does)");
        return;
    }
    CHECK(system("rm -rf " QR_ROOT " && mkdir -p " QR_HOME " " QR_DATA "/" MISHARY) == 0);
    FILE* f = fopen(QR_DATA "/" MISHARY "/001.mp3", "wb");
    CHECK(f && fwrite("abc", 1, 3, f) == 3);
    if(f)
        fclose(f);
    CHECK(system("mkdir -p '" QR_DATA "/Not an id' && touch '" QR_DATA "/Not an id/005.mp3'") == 0);
    f = fopen(QR_DOWNLOADS, "wb");
    CHECK(f != NULL);
    if(f)
    {
        fputs(QR_DATA "/" MISHARY "/002.mp3 1 1000 4000\n" QR_DATA "/" BASIT "/003.mp3 0 0 -1\n" QR_DATA "/" BASIT
                      "/004.mp3 3 10 20\n" QR_DATA "/" MISHARY "/001.mp3 1 1 3\nnot a line\n",
              f);
        fclose(f);
    }
    struct data d;
    struct ui u;
    make_data(&d);
    data_load_files(&d);
    CHECK_EQ_INT(d.nfiles, 4);
    const struct file_item* x = data_file(&d, MISHARY, 1);
    CHECK(x && x->state == FILE_WHOLE && x->size == 3); /* on disk: whole, whatever the list says */
    x = data_file(&d, MISHARY, 2);
    CHECK(x && x->state == FILE_ACTIVE && x->held == 1000 && x->size == 4000);
    x = data_file(&d, BASIT, 3);
    CHECK(x && x->state == FILE_WAITING && x->size == -1);
    x = data_file(&d, BASIT, 4);
    CHECK(x && x->state == FILE_FAILED);
    /* In the catalog's order, then by surah: BASIT 3, 4, MISHARY 1, 2. */
    browse(&u, &d, 1);
    u.tab = TAB_DOWNLOADS;
    u.focus[TAB_DOWNLOADS] = 3;
    CHECK_STR(menu_items(&u), "favourite, cancel, select, cancel all, settings");
    ui_key(&u, KEY_OPTIONS);
    u.focus[TAB_DOWNLOADS] = 2;
    CHECK_STR(menu_items(&u), "favourite, delete, select, cancel all, settings");
    ui_key(&u, KEY_OPTIONS);
    CHECK_ACTION(menu_pick(&u, MENU_CANCEL_ALL), UA_COMMAND, QR_CMD_CANCEL, 0, "*");
    uint64_t bytes = d.disk_bytes;
    data_forget_file(&d, MISHARY, 1);
    CHECK(data_file(&d, MISHARY, 1) == NULL);
    CHECK_EQ_INT(d.nfiles, 3);
    CHECK_EQ_INT(d.disk_bytes, bytes - 3);
    CHECK(access(QR_DATA "/" MISHARY "/001.mp3", F_OK) == 0);
    data_load_files(&d);
    CHECK_EQ_INT(data_delete_file(&d, MISHARY, 1), 0);
    CHECK(data_file(&d, MISHARY, 1) == NULL);
    CHECK(access(QR_DATA "/" MISHARY "/001.mp3", F_OK) != 0);
    ui_data_changed(&u);
    done(&u, &d);
    CHECK(system("rm -rf " QR_ROOT) == 0);
}

/* The notice after an install covers every screen: the confirm button
   reads it for now, □ keeps it in mind; nothing else goes through, not
   even to the screen under it. Drawn in the language shown and in Arabic,
   or in Arabic alone. */
static void notice(void)
{
    struct data d;
    struct ui u;
    struct canvas c = {malloc((size_t)1920 * 1080 * 4), 1920, 1080, 1920};
    CHECK(c.px != NULL);
    if(!c.px)
        return;
    make_data(&d);
    for(int enter_cross = 0; enter_cross < 2; enter_cross++)
    {
        browse(&u, &d, enter_cross);
        u.notice_open = 1;
        CHECK_STR(hints_of(&u), "Understood, remind me|Understood, don't show again");
        static const enum ui_key kIgnored[] = {KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_TRIANGLE, KEY_L1,
                                               KEY_R1, KEY_L2,   KEY_R2,   KEY_OPTIONS, KEY_LSTICK_LEFT};
        for(size_t i = 0; i < sizeof(kIgnored) / sizeof(kIgnored[0]); i++)
            CHECK_EQ_INT(ui_key(&u, kIgnored[i]).kind, UA_NONE);
        CHECK_EQ_INT(ui_key(&u, back_key(&u)).kind, UA_NONE);
        CHECK_EQ_INT(u.tab, TAB_SURAHS);
        CHECK_EQ_INT(u.menu_open, 0);
        CHECK_EQ_INT(u.notice_open, 1);
        ui_draw(&u, &c);
        CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_NOTICE_LATER, 0, 0, "");
        CHECK_EQ_INT(u.notice_open, 0);
        u.notice_open = 1;
        CHECK_ACTION(ui_key(&u, KEY_SQUARE), UA_NOTICE_NEVER, 0, 0, "");
        CHECK_EQ_INT(u.notice_open, 0);
        ui_free(&u);
    }
    /* Over the starting screen too, in French then in Arabic. */
    browse(&u, &d, 1);
    u.screen = UI_STARTING;
    u.notice_open = 1;
    for(size_t l = 0; l < i18n_lang_count; l++)
        if(!strcmp(i18n_langs[l].code, "fr") || !strcmp(i18n_langs[l].code, "ar"))
        {
            ui_set_language(&u, (int)l, 0);
            ui_draw(&u, &c);
        }
    CHECK_ACTION(ui_key(&u, KEY_SQUARE), UA_NOTICE_NEVER, 0, 0, "");
    ui_set_language(&u, -1, 0);
    done(&u, &d);
    free(c.px);
}

/* ------------------------------------------------------------------ */
/* Recent, the favourites shown, rows chosen                           */

/* A track played lately, after those there (the latest first). */
static void put_recent(struct data* d, const char* id, int surah, int64_t ms)
{
    CHECK(d->nrecent < QR_RECENT_MAX);
    if(d->nrecent >= QR_RECENT_MAX)
        return;
    struct recent* r = &d->recent[d->nrecent++];
    memset(r, 0, sizeof(*r));
    snprintf(r->id, sizeof(r->id), "%s", id);
    r->surah = surah;
    r->ms = ms;
    r->duration_ms = 600000;
}

/* The rows of the list shown: "id:surah id:surah". */
static const char* rows_of(const struct ui* u)
{
    static char out[2048];
    out[0] = 0;
    size_t n = ui_row_count(u, u->tab);
    for(size_t i = 0; i < n; i++)
    {
        const char* id;
        int surah;
        char track[QR_ID_MAX + 16];
        if(ui_row_track(u, u->tab, i, &id, &surah))
        {
            snprintf(track, sizeof(track), "%s:%d", id, surah);
            join(out, sizeof(out), " ", track);
        }
    }
    return out;
}

/* The tracks of the last UA_SELECTION: "id:surah id:surah". */
static const char* batch_of(const struct ui* u)
{
    static char out[2048];
    out[0] = 0;
    for(size_t i = 0; i < u->nbatch; i++)
    {
        char track[QR_ID_MAX + 16];
        snprintf(track, sizeof(track), "%s:%d", u->batch[i].id, u->batch[i].surah);
        join(out, sizeof(out), " ", track);
    }
    return out;
}

/* Recent: the tracks played lately, the latest first; one plays on into
   the next surahs of its recitation, as the recitation goes on; the menu
   offers what it does for any track. */
static void recent_tab(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    put_recent(&d, BASIT, 18, 61000);
    put_recent(&d, MISHARY, 2, 0);
    put_recent(&d, HUSARY, 3, 0);
    browse(&u, &d, 1);
    ui_key(&u, KEY_L1);
    CHECK_EQ_INT(u.tab, TAB_RECENT);
    CHECK_STR(rows_of(&u), BASIT ":18 " MISHARY ":2 " HUSARY ":3");
    CHECK_EQ_INT(ui_key(&u, confirm_key(&u)).kind, UA_PLAY);
    size_t start;
    const char* q = queue_of(&u, SURAH_COUNT, &start);
    CHECK_EQ_INT((int)start, 17);
    CHECK(!strncmp(q, BASIT ":1 " BASIT ":2 ", strlen(BASIT ":1 " BASIT ":2 ")));
    /* HUSARY has six surahs. */
    u.focus[TAB_RECENT] = 2;
    CHECK_STR(queue_of(&u, SURAH_COUNT, &start),
              HUSARY ":1 " HUSARY ":2 " HUSARY ":3 " HUSARY ":112 " HUSARY ":113 " HUSARY ":114");
    CHECK_EQ_INT((int)start, 2);
    CHECK_STR(menu_items(&u), "favourite, download, select, settings");
    ui_key(&u, KEY_OPTIONS);
    /* The list follows the service's file. */
    d.nrecent = 0;
    ui_data_changed(&u);
    CHECK_EQ_INT(u.focus[TAB_RECENT], 0);
    CHECK_STR(menu_items(&u), "settings");
    ui_key(&u, KEY_OPTIONS);
    done(&u, &d);
}

/* The favourites shown: every one, those downloaded, or the others (a
   download under way or failed among them), ←/→ in the menu, saved with
   the order; the list follows the files, and plays as it shows. */
static void favourite_filter(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    put_files(&d);
    put_favourite(&d, MISHARY, 1, 0); /* whole */
    put_favourite(&d, MISHARY, 2, 0); /* downloading */
    put_favourite(&d, MISHARY, 5, 0); /* no file */
    put_favourite(&d, HUSARY, 112, 0); /* whole */
    browse(&u, &d, 1);
    press(&u, KEY_R1, 2);
    CHECK_STR(rows_of(&u), MISHARY ":1 " MISHARY ":2 " MISHARY ":5 " HUSARY ":112");
    CHECK_EQ_INT(ui_key(&u, KEY_OPTIONS).kind, UA_REDRAW);
    menu_go(&u, MENU_FILTER);
    CHECK_EQ_INT(ui_menu_value_row(&u), 1);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_FAVOURITES, 0, 0, "");
    CHECK_EQ_INT(u.fav_filter, FAV_SHOW_DOWNLOADED);
    CHECK_STR(rows_of(&u), MISHARY ":1 " HUSARY ":112");
    ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(u.fav_filter, FAV_SHOW_NOT_DOWNLOADED);
    CHECK_STR(rows_of(&u), MISHARY ":2 " MISHARY ":5");
    ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(u.fav_filter, FAV_SHOW_ALL);
    ui_key(&u, KEY_LEFT);
    CHECK_EQ_INT(u.fav_filter, FAV_SHOW_NOT_DOWNLOADED);
    CHECK_EQ_INT(u.menu_open, 1);
    ui_key(&u, KEY_OPTIONS);
    /* What shows plays. */
    size_t start;
    CHECK_STR(queue_of(&u, SURAH_COUNT, &start), MISHARY ":2 " MISHARY ":5");
    /* Its download done, Al-Baqarah leaves the others. */
    for(size_t i = 0; i < d.nfiles; i++)
        if(d.files[i].surah == 2 && !strcmp(d.files[i].id, MISHARY))
            d.files[i].state = FILE_WHOLE;
    ui_data_changed(&u);
    CHECK_STR(rows_of(&u), MISHARY ":5");
    /* △ on the last one shown: none left, the favourites still there. */
    CHECK_ACTION(ui_key(&u, KEY_TRIANGLE), UA_FAVOURITES, 0, 0, MISHARY ":5");
    CHECK_EQ_INT((int)ui_row_count(&u, TAB_FAVOURITES), 0);
    CHECK_EQ_INT((int)d.nfav, 3);
    /* The order changed keeps the rows in step. */
    CHECK_EQ_INT(ui_key(&u, KEY_OPTIONS).kind, UA_REDRAW);
    menu_go(&u, MENU_FILTER);
    ui_key(&u, KEY_LEFT);
    CHECK_EQ_INT(u.fav_filter, FAV_SHOW_DOWNLOADED);
    while(u.menu[u.menu_focus] != MENU_ORDER && u.menu_focus > 0)
        ui_key(&u, KEY_UP);
    CHECK_ACTION(ui_key(&u, KEY_RIGHT), UA_FAVOURITES, 0, 0, "");
    CHECK_EQ_INT(d.fav_order, FAV_BY_RECITER);
    CHECK_STR(rows_of(&u), HUSARY ":112 " MISHARY ":1 " MISHARY ":2");
    ui_key(&u, KEY_OPTIONS);
    done(&u, &d);
}

/* Rows chosen: OPTIONS → Select several checks the focused row, the
   confirm button checks and unchecks, △ and the search wait; the menu
   offers what the rows allow; back, another list or an action ends it. */
static void selecting(void)
{
    struct data d;
    struct ui u;
    make_data(&d);
    put_files(&d);
    put_favourite(&d, MISHARY, 1, 0);
    browse(&u, &d, 1);
    CHECK_ACTION(menu_pick(&u, MENU_SELECT), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.selecting, 1);
    CHECK(ui_picked(&u, MISHARY, 1));
    u.focus[TAB_SURAHS] = 1; /* downloading */
    CHECK_EQ_INT(ui_key(&u, confirm_key(&u)).kind, UA_REDRAW);
    u.focus[TAB_SURAHS] = 4; /* no file */
    ui_key(&u, confirm_key(&u));
    ui_key(&u, confirm_key(&u));
    CHECK(!ui_picked(&u, MISHARY, 5));
    ui_key(&u, confirm_key(&u));
    CHECK_EQ_INT((int)u.npicks, 3);
    CHECK_STR(hints_of(&u), "Done|Volume|Actions|Deselect|Lists|Page by page");
    CHECK_STR(menu_items(&u), "sel favourite, sel unfavourite, sel download, sel cancel, sel delete, sel all, sel none, "
                              "sel end");
    ui_key(&u, KEY_OPTIONS);
    CHECK_EQ_INT(ui_key(&u, KEY_TRIANGLE).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_R3).kind, UA_NONE);
    CHECK_EQ_INT((int)d.nfav, 1);
    /* Downloads go at once, for the rows without a file. */
    CHECK_ACTION(menu_pick(&u, MENU_SEL_DOWNLOAD), UA_SELECTION, 0, QR_SEL_DOWNLOAD, "");
    CHECK_STR(batch_of(&u), MISHARY ":5");
    CHECK_EQ_INT(u.selecting, 0);
    CHECK_EQ_INT((int)u.npicks, 0);

    /* A mix of favourites and others is asked, the action focused; back
       leaves it all as it was. */
    u.focus[TAB_SURAHS] = 0;
    menu_pick(&u, MENU_SELECT);
    u.focus[TAB_SURAHS] = 4;
    ui_key(&u, confirm_key(&u));
    CHECK_ACTION(menu_pick(&u, MENU_SEL_FAVOURITE), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.confirm, CONFIRM_SEL_FAVOURITE);
    CHECK_EQ_INT(u.confirm_focus, 0);
    CHECK_STR(hints_of(&u), "OK|Cancel");
    ui_key(&u, back_key(&u));
    CHECK_EQ_INT(u.selecting, 1);
    CHECK(!data_is_favourite(&d, MISHARY, 5));
    menu_pick(&u, MENU_SEL_FAVOURITE);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_SELECTION, 0, QR_SEL_FAVOURITE, "");
    CHECK_STR(batch_of(&u), MISHARY ":5");
    CHECK(data_is_favourite(&d, MISHARY, 5));
    CHECK_EQ_INT(u.selecting, 0);

    /* Removing from a mix is asked too, cancel focused. */
    u.focus[TAB_SURAHS] = 0;
    menu_pick(&u, MENU_SELECT);
    u.focus[TAB_SURAHS] = 4;
    ui_key(&u, confirm_key(&u));
    u.focus[TAB_SURAHS] = 5;
    ui_key(&u, confirm_key(&u));
    menu_pick(&u, MENU_SEL_UNFAVOURITE);
    CHECK_EQ_INT(u.confirm, CONFIRM_SEL_UNFAVOURITE);
    CHECK_EQ_INT(u.confirm_focus, 1);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT((int)d.nfav, 2);
    menu_pick(&u, MENU_SEL_UNFAVOURITE);
    ui_key(&u, KEY_UP);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_SELECTION, 0, QR_SEL_UNFAVOURITE, "");
    CHECK_STR(batch_of(&u), MISHARY ":1 " MISHARY ":5");
    CHECK_EQ_INT((int)d.nfav, 0);

    /* Three of a kind go without a question, four are asked. */
    u.focus[TAB_SURAHS] = 5;
    menu_pick(&u, MENU_SELECT);
    for(size_t row = 6; row <= 7; row++)
    {
        u.focus[TAB_SURAHS] = row;
        ui_key(&u, confirm_key(&u));
    }
    CHECK_ACTION(menu_pick(&u, MENU_SEL_FAVOURITE), UA_SELECTION, 0, QR_SEL_FAVOURITE, "");
    CHECK_EQ_INT((int)d.nfav, 3);
    u.focus[TAB_SURAHS] = 8;
    menu_pick(&u, MENU_SELECT);
    for(size_t row = 9; row <= 11; row++)
    {
        u.focus[TAB_SURAHS] = row;
        ui_key(&u, confirm_key(&u));
    }
    CHECK_ACTION(menu_pick(&u, MENU_SEL_FAVOURITE), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT(u.confirm, CONFIRM_SEL_FAVOURITE);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_SELECTION, 0, QR_SEL_FAVOURITE, "");
    CHECK_EQ_INT((int)d.nfav, 7);
    /* And four removed at once. */
    press(&u, KEY_R1, 2);
    menu_pick(&u, MENU_SELECT);
    CHECK_ACTION(menu_pick(&u, MENU_SEL_ALL), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT((int)u.npicks, 7);
    menu_pick(&u, MENU_SEL_UNFAVOURITE);
    CHECK_EQ_INT(u.confirm, CONFIRM_SEL_UNFAVOURITE);
    ui_key(&u, back_key(&u));
    CHECK_ACTION(menu_pick(&u, MENU_SEL_NONE), UA_REDRAW, 0, 0, "");
    CHECK_EQ_INT((int)u.npicks, 0);
    CHECK_EQ_INT(u.selecting, 1);
    /* A favourite gone (on the page) is chosen no more. */
    ui_key(&u, confirm_key(&u));
    CHECK_EQ_INT((int)u.npicks, 1);
    data_set_favourite(&d, u.picks[0].id, u.picks[0].surah, 0, 0);
    ui_data_changed(&u);
    CHECK_EQ_INT((int)u.npicks, 0);
    /* Another list ends the choosing. */
    ui_key(&u, KEY_R1);
    CHECK_EQ_INT(u.selecting, 0);
    CHECK_EQ_INT(u.tab, TAB_DOWNLOADS);

    /* A deletion is always asked, of one file too, cancel focused. */
    menu_pick(&u, MENU_SELECT); /* HUSARY's 112, whole */
    CHECK_STR(menu_items(&u), "sel favourite, sel delete, sel all, sel none, sel end");
    ui_key(&u, KEY_OPTIONS);
    menu_pick(&u, MENU_SEL_DELETE);
    CHECK_EQ_INT(u.confirm, CONFIRM_SEL_DELETE);
    CHECK_EQ_INT(u.confirm_focus, 1);
    ui_key(&u, KEY_UP);
    CHECK_ACTION(ui_key(&u, confirm_key(&u)), UA_SELECTION, 0, QR_SEL_DELETE, "");
    CHECK_STR(batch_of(&u), HUSARY ":112");
    /* Back ends it. */
    menu_pick(&u, MENU_SELECT);
    CHECK_EQ_INT(ui_key(&u, back_key(&u)).kind, UA_REDRAW);
    CHECK_EQ_INT(u.selecting, 0);
    CHECK_EQ_INT((int)u.npicks, 0);

    /* Reciters are chosen by their id; one chosen is checked in both
       parts of the list. */
    press(&u, KEY_L1, 2);
    CHECK_EQ_INT(u.tab, TAB_RECITERS);
    u.focus[TAB_RECITERS] = 0;
    menu_pick(&u, MENU_SELECT);
    CHECK(ui_picked(&u, BASIT, 0));
    CHECK_STR(menu_items(&u), "sel favourite, sel all, sel none, sel end");
    ui_key(&u, KEY_OPTIONS);
    CHECK_ACTION(menu_pick(&u, MENU_SEL_FAVOURITE), UA_SELECTION, 0, QR_SEL_FAVOURITE, "");
    CHECK_STR(batch_of(&u), BASIT ":0");
    CHECK(data_is_fav_reciter(&d, BASIT));
    /* Every reciter chosen, the favourite one listed twice: none left to
       choose. */
    menu_pick(&u, MENU_SELECT);
    menu_pick(&u, MENU_SEL_ALL);
    CHECK_EQ_INT((int)u.npicks, 4);
    CHECK_STR(menu_items(&u), "sel favourite, sel unfavourite, sel none, sel end");
    ui_key(&u, KEY_OPTIONS);
    done(&u, &d);
}

/* The menu open on Reciters, a search on: its readings changed to one
   that leaves no reciter, the items it offered still there. */
static void readings_leave_none(struct ui* u)
{
    u->riwaya[0] = 0;
    ui_search(u, "basit");
    CHECK_EQ_INT((int)u->nreciters, 1);
    CHECK_EQ_INT(ui_key(u, KEY_OPTIONS).kind, UA_REDRAW);
    menu_go(u, MENU_RIWAYA);
    press(u, KEY_RIGHT, 2);
    CHECK_STR(u->riwaya, "warsh");
    CHECK_EQ_INT((int)u->nreciters, 0);
}

/* Such a menu draws, and its items for the reciter do nothing. */
static void riwaya_leaves_none(void)
{
    struct data d;
    struct ui u;
    struct canvas c = {malloc((size_t)1920 * 1080 * 4), 1920, 1080, 1920};
    CHECK(c.px != NULL);
    if(!c.px)
        return;
    make_data(&d);
    browse(&u, &d, 1);
    ui_key(&u, KEY_R1);
    static const enum menu_item kItems[] = {MENU_FAVOURITE, MENU_DOWNLOAD_ALL};
    for(size_t i = 0; i < sizeof(kItems) / sizeof(kItems[0]); i++)
    {
        readings_leave_none(&u);
        ui_draw(&u, &c);
        while(u.menu_focus > 0 && u.menu[u.menu_focus] != (int)kItems[i])
            ui_key(&u, KEY_UP);
        CHECK_EQ_INT(u.menu[u.menu_focus], kItems[i]);
        int kind = ui_key(&u, confirm_key(&u)).kind;
        CHECK(kind == UA_NONE || kind == UA_REDRAW);
        CHECK_EQ_INT(u.menu_open, 0);
        ui_draw(&u, &c);
    }
    free(c.px);
    done(&u, &d);
}

int main(void)
{
    tabs();
    moving();
    play_surahs();
    play_lists();
    choose_reciter();
    circle_confirms();
    favourites();
    playback_keys();
    zoom();
    pages();
    search_lists();
    volume();
    menu_offers();
    menu_actions();
    riwaya_filter();
    favourite_order();
    settings_panel(1);
    settings_panel(0);
    settings_values();
    seek_steps();
    playback_settings();
    remote_control();
    advanced_page();
    data_changed();
    hints();
    screens();
    drawing();
    language();
    themes_row();
    favourite_reciters();
    files_listed();
    notice();
    recent_tab();
    favourite_filter();
    selecting();
    riwaya_leaves_none();
    return check_report("test_ui");
}
