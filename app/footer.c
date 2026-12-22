#include <stdio.h>
#include <string.h>

#include "font.h"
#include "i18n.h"
#include "ui_parts.h"

/* The footer of the app's screens (app/ui.c): the controller's buttons,
   drawn, each with what it does now. On the lists they keep fixed places
   in a grid; on the other screens they follow each other. */

#define FOOTER_ROWS   2  /* rows of hints at most */
#define HINT_SIZE_MIN 24 /* the smallest size the hints shrink to, as a text size */

static int footer_row_h(const struct ui* u)
{
    return Z(u, 50);
}

/* ------------------------------------------------------------------ */
/* Controller button glyphs                                            */

enum glyph
{
    G_CROSS,
    G_CIRCLE,
    G_SQUARE,
    G_TRIANGLE,
    G_L1,
    G_R1,
    G_L2,
    G_R2,
    G_OPTIONS,
    G_LEFT,
    G_RIGHT,
    G_LSTICK_SIDE, /* left stick, sideways */
    G_RSTICK_SIDE, /* right stick, sideways */
    G_RSTICK_UP,   /* right stick, up and down */
    G_R3
};

static const char* pill_text(enum glyph g)
{
    switch(g)
    {
    case G_R3: return "R3";
    case G_L1: return "L1";
    case G_R1: return "R1";
    case G_L2: return "L2";
    case G_R2: return "R2";
    case G_OPTIONS: return "OPTIONS";
    case G_LSTICK_SIDE: return "L";
    case G_RSTICK_SIDE: return "R";
    case G_RSTICK_UP: return "R";
    default: return NULL;
    }
}

static int glyph_size(int size)
{
    return S(size, 34);
}

static int glyph_width(int size, enum glyph g)
{
    int s = glyph_size(size);
    const char* t = pill_text(g);
    if(!t)
        return s;
    int w = font_width(FONT_MEDIUM, s * 46 / 100, t) + s * 6 / 10;
    if(g == G_RSTICK_UP)
        w += s * 4 / 10; /* room for the up and down marks */
    else if(g == G_LSTICK_SIDE || g == G_RSTICK_SIDE)
        w += s * 7 / 10; /* the left and right ones */
    return w < s ? s : w;
}

void ui_triangle(struct canvas* c, float cx, float cy, float r, int dir, color_t col)
{
    float p[6];
    switch(dir)
    {
    case 0: p[0] = cx; p[1] = cy - r; p[2] = cx + r; p[3] = cy + r * 0.7f; p[4] = cx - r; p[5] = cy + r * 0.7f; break;
    case 2: p[0] = cx; p[1] = cy + r; p[2] = cx - r; p[3] = cy - r * 0.7f; p[4] = cx + r; p[5] = cy - r * 0.7f; break;
    case 1: p[0] = cx + r; p[1] = cy; p[2] = cx - r * 0.7f; p[3] = cy + r; p[4] = cx - r * 0.7f; p[5] = cy - r; break;
    default: p[0] = cx - r; p[1] = cy; p[2] = cx + r * 0.7f; p[3] = cy - r; p[4] = cx + r * 0.7f; p[5] = cy + r; break;
    }
    canvas_polygon(c, p, 3, col);
}

/* Draws glyph g with its left edge at x, centred on cy; returns its width. */
static int draw_glyph(int size, struct canvas* c, enum glyph g, int x, int cy)
{
    float s = (float)glyph_size(size);
    int w = glyph_width(size, g);
    float cx = x + s / 2;
    const char* t = pill_text(g);
    if(t)
    {
        canvas_round_rect(c, x, cy - s / 2, w, s, s / 2, C_KEY);
        int px = (int)(s * 0.46f);
        int tx = x + (int)(s * 0.3f);
        font_draw(c, FONT_MEDIUM, px, tx, centred_baseline(cy, px), t, C_KEY_TEXT);
        if(g == G_RSTICK_UP)
        {
            float mx = x + w - s * 0.42f;
            ui_triangle(c, mx, cy - s * 0.17f, s * 0.12f, 0, C_KEY_TEXT);
            ui_triangle(c, mx, cy + s * 0.17f, s * 0.12f, 2, C_KEY_TEXT);
        }
        else if(g == G_LSTICK_SIDE || g == G_RSTICK_SIDE)
        {
            ui_triangle(c, x + w - s * 0.66f, cy, s * 0.13f, 3, C_KEY_TEXT);
            ui_triangle(c, x + w - s * 0.34f, cy, s * 0.13f, 1, C_KEY_TEXT);
        }
        return w;
    }
    canvas_circle(c, cx, cy, s / 2, C_KEY);
    switch(g)
    {
    case G_CROSS:
        canvas_line(c, cx - s * 0.2f, cy - s * 0.2f, cx + s * 0.2f, cy + s * 0.2f, s * 0.1f, C_CROSS);
        canvas_line(c, cx - s * 0.2f, cy + s * 0.2f, cx + s * 0.2f, cy - s * 0.2f, s * 0.1f, C_CROSS);
        break;
    case G_CIRCLE:
        canvas_ring(c, cx, cy, s * 0.25f, s * 0.09f, C_CIRCLE);
        break;
    case G_SQUARE:
        canvas_round_frame(c, cx - s * 0.22f, cy - s * 0.22f, s * 0.44f, s * 0.44f, s * 0.04f, s * 0.085f, C_SQUARE);
        break;
    case G_TRIANGLE:
    {
        float r = s * 0.24f;
        float a[2] = {cx, cy - r}, b[2] = {cx + r * 0.87f, cy + r * 0.5f}, d[2] = {cx - r * 0.87f, cy + r * 0.5f};
        canvas_line(c, a[0], a[1], b[0], b[1], s * 0.08f, C_TRIANGLE);
        canvas_line(c, b[0], b[1], d[0], d[1], s * 0.08f, C_TRIANGLE);
        canvas_line(c, d[0], d[1], a[0], a[1], s * 0.08f, C_TRIANGLE);
        break;
    }
    case G_LEFT:
        ui_triangle(c, cx - s * 0.03f, cy, s * 0.2f, 3, C_KEY_TEXT);
        break;
    case G_RIGHT:
        ui_triangle(c, cx + s * 0.03f, cy, s * 0.2f, 1, C_KEY_TEXT);
        break;
    default:
        break;
    }
    return w;
}

/* A footer hint: one to three glyphs, then a label. */
struct hint
{
    enum glyph g[3];
    int n;
    const char* label;
};

static int hint_text_px(int size)
{
    return S(size, 26);
}

static int hint_width(int size, const struct hint* h)
{
    int w = 0;
    for(int i = 0; i < h->n; i++)
        w += glyph_width(size, h->g[i]) + (i ? S(size, 6) : 0);
    return w + S(size, 12) + font_width(FONT_REGULAR, hint_text_px(size), h->label);
}

static int draw_hint(int size, struct canvas* c, const struct hint* h, int x, int cy)
{
    int x0 = x;
    for(int i = 0; i < h->n; i++)
    {
        if(i)
            x += S(size, 6);
        x += draw_glyph(size, c, h->g[i], x, cy);
    }
    x += S(size, 12);
    int px = hint_text_px(size);
    x += font_draw(c, FONT_REGULAR, px, x, centred_baseline(cy, px), h->label, C_TEXT);
    return x - x0;
}

static struct hint hint1(enum glyph g, const char* label)
{
    struct hint h = {{g, g, g}, 1, label};
    return h;
}

static struct hint hint2(enum glyph a, enum glyph b, const char* label)
{
    struct hint h = {{a, b, b}, 2, label};
    return h;
}

static struct hint hint3(enum glyph a, enum glyph b, enum glyph c, const char* label)
{
    struct hint h = {{a, b, c}, 3, label};
    return h;
}

static enum glyph enter_glyph(const struct ui* u)
{
    return u->enter_cross ? G_CROSS : G_CIRCLE;
}

static enum glyph back_glyph(const struct ui* u)
{
    return u->enter_cross ? G_CIRCLE : G_CROSS;
}

/* The hints of the other screens, one after the other: confirm to retry,
   or the keys of the settings. */
static int flow_hints(const struct ui* u, struct hint* out)
{
    int n = 0;
    if(u->notice_open)
    {
        out[n++] = hint1(enter_glyph(u), T("notice.later"));
        out[n++] = hint1(G_SQUARE, T("notice.never"));
    }
    else if(u->screen == UI_FAILED)
        out[n++] = hint1(enter_glyph(u), T("hint.retry"));
    else if(u->screen == UI_BROWSE && u->confirm && !u->options_open)
    {
        out[n++] = hint1(enter_glyph(u), T("hint.ok"));
        out[n++] = hint1(back_glyph(u), T("confirm.cancel"));
    }
    else if(u->screen == UI_BROWSE && u->menu_open && !u->options_open)
    {
        out[n++] = hint1(enter_glyph(u), T("hint.ok"));
        if(ui_menu_value_row(u))
            out[n++] = hint2(G_LEFT, G_RIGHT, T("hint.change"));
        out[n++] = hint1(back_glyph(u), T("hint.close"));
    }
    else if(u->screen == UI_BROWSE && u->options_open)
    {
        /* A switch turns over with the confirm button; a value goes
           through with ←/→, confirming then closes. */
        if(settings_toggle_row(u))
            out[n++] = hint1(enter_glyph(u), T("hint.change"));
        else
            out[n++] = hint1(enter_glyph(u), T("hint.ok"));
        if(settings_value_row(u))
            out[n++] = hint2(G_LEFT, G_RIGHT, T("hint.change"));
        out[n++] = hint2(G_L1, G_R1, T("hint.tabs"));
        out[n++] = hint1(back_glyph(u), T("hint.close"));
    }
    return n;
}

/* The hints of the lists, each in its own place of a grid of two rows:
   on the left what acts on the track playing, then on the focused row,
   the volume and the lists, the menu over the text size. A place whose
   keys do nothing now stays empty, so nothing moves when the state or
   the focus changes. */
enum cell
{
    CELL_PAUSE,     /* □, and the confirm button on the track playing */
    CELL_STOP,      /* the back button */
    CELL_TRACK,     /* L2/R2 */
    CELL_VOLUME,    /* ←/→ and the right stick sideways */
    CELL_MENU,      /* OPTIONS */
    CELL_PLAY,      /* the confirm button on another row */
    CELL_FAVOURITE, /* △ */
    CELL_SEEK,      /* the left stick sideways */
    CELL_TABS,      /* L1/R1 */
    CELL_PAGES,     /* the right stick up and down, on a list longer than a page */
    CELL_COUNT
};
#define GRID_COLS (CELL_COUNT / FOOTER_ROWS)

static int lists_shown(const struct ui* u)
{
    return u->screen == UI_BROWSE && !u->options_open && !u->menu_open && !u->confirm && !u->notice_open;
}

/* "−10 s / +30 s": the jumps set, in the language shown. One buffer: the
   label holds until the settings change. */
static const char* seek_label(const struct ui* u)
{
    static char label[96];
    char back[32], forward[32];
    ui_duration(back, sizeof(back), u->seek_back_s);
    ui_duration(forward, sizeof(forward), u->seek_forward_s);
    snprintf(label, sizeof(label), T("hint.seek"), back, forward);
    return label;
}

/* The confirm button on the focused row: play, or choose the reciter. */
static const char* play_label(const struct ui* u)
{
    return u->tab == TAB_RECITERS ? T("hint.choose") : T("hint.play");
}

/* △ on the focused row, when it is a track. */
static const char* favourite_label(const struct ui* u)
{
    const char* id;
    int surah;
    if(u->tab == TAB_RECITERS && u->nreciters)
        return data_is_fav_reciter(u->data, u->data->catalog.list[u->reciters[u->focus[TAB_RECITERS]]].id)
                   ? T("hint.unfavourite")
                   : T("hint.favourite");
    if(!ui_focused_track(u, &id, &surah))
        return NULL;
    if(data_is_favourite(u->data, id, surah))
        return T("hint.unfavourite");
    return ui_focus_usable(u) ? T("hint.favourite") : NULL;
}

/* While rows are chosen: the confirm button checks the focused row, the
   back button ends, OPTIONS has the actions; □ and the track's keys stay. */
static void choosing_cells(const struct ui* u, struct hint* cells)
{
    const char* id;
    int surah;
    if(ui_track_loaded(u))
    {
        cells[CELL_PAUSE] = hint1(G_SQUARE, u->st.state == QR_STATE_PAUSED ? T("hint.resume") : T("hint.pause"));
        cells[CELL_SEEK] = hint1(G_LSTICK_SIDE, seek_label(u));
        cells[CELL_TRACK] = hint2(G_L2, G_R2, T("hint.track"));
    }
    int on = u->tab == TAB_RECITERS
                 ? u->nreciters && ui_picked(u, u->data->catalog.list[u->reciters[u->focus[TAB_RECITERS]]].id, 0)
                 : ui_focused_track(u, &id, &surah) && ui_picked(u, id, surah);
    if(ui_row_count(u, u->tab))
        cells[CELL_PLAY] = hint1(enter_glyph(u), on ? T("hint.uncheck") : T("hint.check"));
    cells[CELL_STOP] = hint1(back_glyph(u), T("hint.select_end"));
    cells[CELL_VOLUME] = hint3(G_LEFT, G_RIGHT, G_RSTICK_SIDE, T("hint.volume"));
    cells[CELL_TABS] = hint2(G_L1, G_R1, T("hint.lists"));
    cells[CELL_MENU] = hint1(G_OPTIONS, T("hint.actions"));
    if(ui_list_longer_than_page(u))
        cells[CELL_PAGES] = hint1(G_RSTICK_UP, T("hint.pages"));
}

/* The hints of the places now; n is 0 in an empty place. */
static void list_cells(const struct ui* u, struct hint* cells)
{
    memset(cells, 0, sizeof(*cells) * CELL_COUNT);
    if(u->selecting)
    {
        choosing_cells(u, cells);
        return;
    }
    if(ui_track_loaded(u))
    {
        const char* pause = u->st.state == QR_STATE_PAUSED ? T("hint.resume") : T("hint.pause");
        cells[CELL_PAUSE] = ui_focus_is_current(u) ? hint2(G_SQUARE, enter_glyph(u), pause) : hint1(G_SQUARE, pause);
        cells[CELL_STOP] = hint1(back_glyph(u), T("hint.stop"));
        cells[CELL_SEEK] = hint1(G_LSTICK_SIDE, seek_label(u));
        cells[CELL_TRACK] = hint2(G_L2, G_R2, T("hint.track"));
    }
    if(ui_focus_usable(u) && !ui_focus_is_current(u))
        cells[CELL_PLAY] = hint1(enter_glyph(u), play_label(u));
    const char* fav = favourite_label(u);
    if(fav)
        cells[CELL_FAVOURITE] = hint1(G_TRIANGLE, fav);
    cells[CELL_VOLUME] = hint3(G_LEFT, G_RIGHT, G_RSTICK_SIDE, T("hint.volume"));
    cells[CELL_TABS] = hint2(G_L1, G_R1, T("hint.lists"));
    cells[CELL_MENU] = hint1(G_OPTIONS, T("hint.menu"));
    if(ui_list_longer_than_page(u))
        cells[CELL_PAGES] = hint1(G_RSTICK_UP, T("hint.pages"));
}

/* The widest a place gets in any state: its column keeps that width. */
static int cell_width(const struct ui* u, int size, int cell)
{
    struct hint v[4];
    int n = 0;
    switch(cell)
    {
    case CELL_PAUSE:
        v[n++] = hint2(G_SQUARE, enter_glyph(u), T("hint.pause"));
        v[n++] = hint2(G_SQUARE, enter_glyph(u), T("hint.resume"));
        break;
    case CELL_STOP:
        v[n++] = hint1(back_glyph(u), T("hint.stop"));
        v[n++] = hint1(back_glyph(u), T("hint.select_end"));
        break;
    case CELL_TRACK:
        v[n++] = hint2(G_L2, G_R2, T("hint.track"));
        break;
    case CELL_VOLUME:
        v[n++] = hint3(G_LEFT, G_RIGHT, G_RSTICK_SIDE, T("hint.volume"));
        break;
    case CELL_MENU:
        v[n++] = hint1(G_OPTIONS, T("hint.menu"));
        v[n++] = hint1(G_OPTIONS, T("hint.actions"));
        break;
    case CELL_PLAY:
        v[n++] = hint1(enter_glyph(u), T("hint.play"));
        v[n++] = hint1(enter_glyph(u), T("hint.choose"));
        v[n++] = hint1(enter_glyph(u), T("hint.check"));
        v[n++] = hint1(enter_glyph(u), T("hint.uncheck"));
        break;
    case CELL_FAVOURITE:
        v[n++] = hint1(G_TRIANGLE, T("hint.favourite"));
        v[n++] = hint1(G_TRIANGLE, T("hint.unfavourite"));
        break;
    case CELL_SEEK:
        v[n++] = hint1(G_LSTICK_SIDE, seek_label(u));
        break;
    case CELL_TABS:
        v[n++] = hint2(G_L1, G_R1, T("hint.lists"));
        break;
    case CELL_PAGES:
        v[n++] = hint1(G_RSTICK_UP, T("hint.pages"));
        break;
    default:
        break;
    }
    int widest = 0;
    for(int i = 0; i < n; i++)
    {
        int w = hint_width(size, &v[i]);
        widest = w > widest ? w : widest;
    }
    return widest;
}

size_t ui_hint_labels(const struct ui* u, const char** out, size_t max)
{
    struct hint h[CELL_COUNT];
    int n = 0;
    if(lists_shown(u))
    {
        struct hint cells[CELL_COUNT];
        list_cells(u, cells);
        for(int i = 0; i < CELL_COUNT; i++)
            if(cells[i].n)
                h[n++] = cells[i];
    }
    else
        n = flow_hints(u, h);
    size_t count = (size_t)n < max ? (size_t)n : max;
    for(size_t i = 0; i < count; i++)
        out[i] = h[i].label;
    return count;
}

int ui_hint_grid(const int* widths, int n, int avail, int gap, int* col_x)
{
    for(int rows = 1; rows <= n; rows++)
    {
        int cols = (n + rows - 1) / rows;
        int x = 0;
        for(int c = 0; c < cols; c++)
        {
            int widest = 0;
            for(int i = c; i < n; i += cols)
                widest = widths[i] > widest ? widths[i] : widest;
            col_x[c] = x;
            x += widest + gap;
        }
        if(x - gap <= avail || cols == 1)
            return cols;
    }
    return 0;
}

/* The other screens' hints in columns (ui_hint_grid), in two rows at
   most: at the largest text size, longer languages draw them smaller
   rather than add a row. Returns the top of the footer. */
static int draw_flow(const struct ui* u, struct canvas* c)
{
    struct hint h[CELL_COUNT];
    int widths[CELL_COUNT], col_x[CELL_COUNT];
    int n = flow_hints(u, h);
    int size = u->text_px, cols, rows;
    for(;;)
    {
        for(int i = 0; i < n; i++)
            widths[i] = hint_width(size, &h[i]);
        cols = ui_hint_grid(widths, n, SAFE_W, S(size, 40), col_x);
        rows = cols ? (n + cols - 1) / cols : 0;
        if(rows <= FOOTER_ROWS || size <= HINT_SIZE_MIN)
            break;
        size--;
    }
    int top = SAFE_Y + SAFE_H - rows * footer_row_h(u);
    for(int i = 0; i < n; i++)
    {
        int cy = top + i / cols * footer_row_h(u) + footer_row_h(u) / 2;
        draw_hint(size, c, &h[i], SAFE_X + col_x[i % cols], cy);
    }
    return top;
}

/* The lists' grid, always two rows high: its columns spread over the safe
   width, the first at its left edge and the last at its right. Hints
   drawn smaller when the columns would not fit with gaps of 40. Returns
   the top of the footer. */
static int draw_grid(const struct ui* u, struct canvas* c)
{
    struct hint cells[CELL_COUNT];
    list_cells(u, cells);
    int size = u->text_px, col_w[GRID_COLS], total;
    for(;;)
    {
        total = 0;
        for(int col = 0; col < GRID_COLS; col++)
        {
            int up = cell_width(u, size, col), down = cell_width(u, size, col + GRID_COLS);
            col_w[col] = up > down ? up : down;
            total += col_w[col];
        }
        if(total + (GRID_COLS - 1) * S(size, 40) <= SAFE_W || size <= HINT_SIZE_MIN)
            break;
        size--;
    }
    int gap = (SAFE_W - total) / (GRID_COLS - 1);
    if(gap < S(size, 12))
        gap = S(size, 12);
    int row_h = footer_row_h(u);
    int top = SAFE_Y + SAFE_H - FOOTER_ROWS * row_h;
    int x = SAFE_X;
    for(int col = 0; col < GRID_COLS; col++)
    {
        for(int row = 0; row < FOOTER_ROWS; row++)
        {
            const struct hint* h = &cells[row * GRID_COLS + col];
            if(h->n)
                draw_hint(size, c, h, x, top + row * row_h + row_h / 2);
        }
        x += col_w[col] + gap;
    }
    return top;
}

int ui_text_size_hint(const struct ui* u, struct canvas* c, int right, int cy)
{
    struct hint h = hint1(G_RSTICK_UP, T("hint.text_size"));
    int w = hint_width(u->text_px, &h);
    draw_hint(u->text_px, c, &h, right - w, cy);
    return w;
}

int footer_draw(const struct ui* u, struct canvas* c)
{
    return lists_shown(u) ? draw_grid(u, c) : draw_flow(u, c);
}
