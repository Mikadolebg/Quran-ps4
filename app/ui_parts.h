#ifndef QURAN_UI_PARTS_H
#define QURAN_UI_PARTS_H

#include <stdio.h>
#include <string.h>

#include "theme.h"
#include "ui.h"

/* What the pieces of the app's screens share: app/ui.c (the list, the
   card, the hints) and app/settings.c (the settings panel). */

/* Title-safe area: 90 % of the 1920 x 1080 screen, for televisions that
   crop the edges. Sizes below are written for 30-pixel text and scale with
   the size the viewer picks (Z). */
#define SAFE_X 96
#define SAFE_Y 54
#define SAFE_W 1728
#define SAFE_H 972

/* The colours of the theme in use (app/theme.h). */
#define C_BG_TOP     (current_theme->bg_top)
#define C_BG_BOTTOM  (current_theme->bg_bottom)
#define C_CARD       (current_theme->card)
#define C_PANEL      (current_theme->panel) /* the settings and the menu */
#define C_TEXT       (current_theme->text)
#define C_TEXT2      (current_theme->text2)
#define C_ACCENT     (current_theme->accent)
#define C_ON_ACCENT  (current_theme->on_accent)
#define C_FOCUS      (current_theme->focus)
#define C_FOCUS_TINT (current_theme->focus_tint)
#define C_TRACK      (current_theme->track)
#define C_BUFFER     (current_theme->buffer) /* the part of the track loaded */
#define C_NEUTRAL    (current_theme->neutral)
#define C_GOOD       (current_theme->good)
#define C_ERROR      (current_theme->error)
#define C_KEY        (current_theme->key)
#define C_KEY_TEXT   (current_theme->key_text)
#define C_DIM        (current_theme->dim)
#define C_STAR       (current_theme->star)
/* The buttons' own colours, the same in every theme. */
#define C_CROSS      RGB(0x4b, 0x7b, 0xec)
#define C_CIRCLE     RGB(0xe5, 0x48, 0x4d)
#define C_SQUARE     RGB(0xd8, 0x6c, 0xc4)
#define C_TRIANGLE   RGB(0x3b, 0xc0, 0x9a)

/* A length v of the 30-pixel layout at text size size: the footer draws
   its hints smaller when two rows would not hold them (app/footer.c). */
static inline int S(int size, int v)
{
    return (v * size + 15) / 30;
}

static inline int Z(const struct ui* u, int v)
{
    return S(u->text_px, v);
}

/* Baseline that centres capital letters of size px on y. */
static inline int centred_baseline(int y, int px)
{
    return y + px * 35 / 100;
}

/* What a key does (ui_key): an action of the app, with its argument. */
static inline struct ui_action ui_act(enum ui_action_kind kind, int32_t arg)
{
    struct ui_action a;
    memset(&a, 0, sizeof(a));
    a.kind = kind;
    a.arg = arg;
    return a;
}

/* A command for the service, with its text (may be NULL). */
static inline struct ui_action ui_command(uint32_t command, int32_t arg, const char* text)
{
    struct ui_action a = ui_act(UA_COMMAND, arg);
    a.command = command;
    if(text)
        snprintf(a.text, sizeof(a.text), "%s", text);
    return a;
}

/* A track is loaded, playing or paused: the keys that act on it apply. */
int ui_track_loaded(const struct ui* u);

/* The reciter TAB_SURAHS shows, or NULL. */
const struct recitation* ui_chosen(const struct ui* u);

/* The rows of tab. */
size_t ui_row_count(const struct ui* u, int tab);

/* The catalog has recitation id, and its surah. */
int ui_available(const struct ui* u, const char* id, int surah);

/* △ on the focused row: the favourite added or removed. */
struct ui_action ui_toggle_favourite(struct ui* u);

/* An action whose text is the track, "id:surah". */
struct ui_action ui_track_action(enum ui_action_kind kind, uint32_t command, const char* id, int surah);

/* The list shown has a search (the surahs of a reciter, the reciters). */
int ui_searchable(const struct ui* u);

/* Bytes as "12.3 MB" or "1.25 GB", in the language shown. */
void ui_fmt_size(char* out, size_t n, uint64_t bytes);

/* Breaks text into lines of max_w pixels at most, max of them, into
   lines: at spaces, and between the characters of Chinese and Japanese,
   which have none; '\n' ends a paragraph (para_end[i] 1 on its last
   line). Their count. */
#define UI_LINE_BYTES 768
int ui_wrap(const char* text, int style, int px, int max_w, char (*lines)[UI_LINE_BYTES], int* para_end, int max);

/* The OPTIONS menu (app/menu.c): opened on the list shown, its keys, its
   drawing over the screen above bottom; the labels of the favourites'
   order and of those shown. */
void menu_open(struct ui* u);
struct ui_action menu_key(struct ui* u, enum ui_key key, int confirm, int back);
void menu_draw(const struct ui* u, struct canvas* c, int bottom);
const char* ui_order_label(int order);
const char* ui_filter_label(int filter);

/* Rows chosen for an action on them all (app/select.c). */
int ui_picked(const struct ui* u, const char* id, int surah); /* the row of id:surah is chosen */
int select_possible(const struct ui* u);                      /* the list shown has a row to choose */
void select_start(struct ui* u);                              /* MENU_SELECT, the focused row chosen */
void select_end(struct ui* u);
struct ui_action select_toggle(struct ui* u);                 /* the confirm button on the focused row */
void select_prune(struct ui* u);                              /* the lists changed: rows gone are no longer chosen */
int select_menu(const struct ui* u, int* menu);               /* the menu's items while choosing; their count */
const char* select_label(const struct ui* u, int item, char* buf, size_t n);
struct ui_action select_do(struct ui* u, int item);           /* a menu item while choosing */
struct ui_action select_apply(struct ui* u, int confirm);     /* what enum ui_confirm asked, done */
/* A box, checked (on) or not, centred on (cx, cy). */
void ui_checkbox(const struct ui* u, struct canvas* c, float cx, float cy, int on);

/* What the rows chosen hold. */
struct select_counts
{
    int total;
    int fav;          /* favourites */
    int plain;        /* others that can become one */
    int downloadable; /* tracks without a file, or whose download failed */
    int cancellable;  /* downloads not whole */
    int whole;        /* files whole on the console */
    uint64_t whole_bytes;
    int reciters;     /* the rows are reciters */
};
void select_count(const struct ui* u, struct select_counts* k);

/* The question asked before an action (app/confirm.c): asked, asked for
   deleting the file of id:surah, its keys, its drawing over the screen
   above bottom. */
void confirm_ask(struct ui* u, int kind);
void confirm_delete(struct ui* u, const char* id, int surah);
struct ui_action confirm_press(struct ui* u, enum ui_key key, int confirm, int back);
void confirm_draw(const struct ui* u, struct canvas* c, int bottom);

/* Row i of tab is a track (not a reciter): 1 with its recitation and
   surah. */
int ui_row_track(const struct ui* u, int tab, size_t i, const char** id, int* surah);

/* The same for the focused row of the list shown. */
int ui_focused_track(const struct ui* u, const char** id, int* surah);

/* The focused track is the one loaded. */
int ui_focus_is_current(const struct ui* u);

/* The confirm button and △ do something on the focused row: a reciter,
   or a surah the recitation has. */
int ui_focus_usable(const struct ui* u);

/* The notice on how to listen (app/notice.c): drawn over the whole
   screen above the hints; its keys. */
void notice_draw(const struct ui* u, struct canvas* c, int footer_top);
struct ui_action notice_key(struct ui* u, enum ui_key key, int confirm);

/* The OPTIONS menu's focused row has a value ←/→ change. */
int ui_menu_value_row(const struct ui* u);

/* The label of a riwaya or a style ("riwaya", "hafs"): its text, or the
   slug written as a name into buf. */
const char* ui_word(const char* prefix, const char* slug, char* buf, size_t n);

/* The footer (app/footer.c): the hints of the screen shown; returns the
   top of the footer. */
int footer_draw(const struct ui* u, struct canvas* c);

/* The right stick's hint for the text size, as the footer draws hints,
   ending at right on the line centred on cy: the OPTIONS menu shows it.
   Returns its width. */
int ui_text_size_hint(const struct ui* u, struct canvas* c, int right, int cy);

/* The list shown has more rows than a page of it (page_rows; any row
   before it was drawn): the right stick moves a page. */
int ui_list_longer_than_page(const struct ui* u);

/* The other screens' hints in a grid, read row by row: the fewest rows
   that fit in avail, then as few columns as those rows need, each column
   as wide as its widest hint plus gap. Returns the columns (0 without
   hints); col_x, with room for n, receives the left of each from the
   grid's. Hint i goes in row i / columns, column i % columns. */
int ui_hint_grid(const int* widths, int n, int avail, int gap, int* col_x);

/* A triangle centred on (cx, cy) pointing dir: 0 up, 1 right, 2 down,
   3 left. */
void ui_triangle(struct canvas* c, float cx, float cy, float r, int dir, color_t col);

/* The settings panel (app/settings.c): its keys while it is open, whether
   its focused row has a value ←/→ change (for the hints), its drawing
   between the top of the safe area and bottom (the hints below stay
   clear: its rows get tighter, then scroll, when they would reach
   them; options_top follows the focus). */
struct ui_action settings_key(struct ui* u, enum ui_key key, int confirm, int back);
int settings_value_row(const struct ui* u);
int settings_toggle_row(const struct ui* u); /* a switch: ✕ turns it over */
void settings_draw(struct ui* u, struct canvas* c, int bottom);

#endif
