#include <stdio.h>
#include <string.h>

#include "font.h"
#include "i18n.h"
#include "surah.h"
#include "ui_parts.h"

/* The questions asked before an action that is not quickly undone: a
   download deleted (got again only with the Internet), and the
   favourites of several rows changed at once (app/select.c says when). A
   panel over the dimmed screen says what will happen, under it the
   action and cancel; the focus starts on cancel for what takes away, on
   the action for what adds. */

#define LINES_MAX 8

static char g_lines[LINES_MAX][UI_LINE_BYTES];
static int g_para_end[LINES_MAX];

void confirm_ask(struct ui* u, int kind)
{
    u->confirm = kind;
    u->confirm_focus = kind == CONFIRM_SEL_FAVOURITE ? 0 : 1;
}

void confirm_delete(struct ui* u, const char* id, int surah)
{
    snprintf(u->confirm_track.id, sizeof(u->confirm_track.id), "%s", id);
    u->confirm_track.surah = surah;
    confirm_ask(u, CONFIRM_DELETE);
}

struct ui_action confirm_press(struct ui* u, enum ui_key key, int confirm, int back)
{
    if(back)
    {
        u->confirm = CONFIRM_NONE;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT)
    {
        int to = key == KEY_UP || key == KEY_LEFT ? 0 : 1;
        if(to == u->confirm_focus)
            return ui_act(UA_NONE, 0);
        u->confirm_focus = to;
        return ui_act(UA_REDRAW, 0);
    }
    if(!confirm)
        return ui_act(UA_NONE, 0);
    int kind = u->confirm;
    u->confirm = CONFIRM_NONE;
    if(u->confirm_focus != 0)
        return ui_act(UA_REDRAW, 0);
    if(kind == CONFIRM_DELETE)
        return ui_track_action(UA_DELETE, 0, u->confirm_track.id, u->confirm_track.surah);
    return select_apply(u, kind);
}

/* "“18. Al-Kahf” by Mishary Rashid Alafasy will be deleted": the message
   for one file. */
static void one_file(const struct ui* u, const char* id, int surah, char* text, size_t n)
{
    char name[96];
    long r = data_recitation(u->data, id);
    snprintf(name, sizeof(name), "%d. %s", surah, surah >= 1 && surah <= SURAH_COUNT ? surahs[surah].name : "?");
    snprintf(text, n, T("confirm.delete_one"), name, r >= 0 ? u->data->catalog.list[r].reciter : id);
}

/* Spaces as no-break spaces: "1.0 MB" stays on one line. */
static void glue(const char* in, char* out, size_t n)
{
    size_t k = 0;
    for(; *in && k + 3 < n; in++)
    {
        if(*in == ' ')
        {
            out[k++] = (char)0xc2;
            out[k++] = (char)0xa0;
        }
        else
            out[k++] = *in;
    }
    out[k] = 0;
}

/* The only whole file among the rows chosen. */
static int only_whole(const struct ui* u, const char** id, int* surah)
{
    for(size_t i = 0; i < u->npicks; i++)
    {
        const struct file_item* f = data_file(u->data, u->picks[i].id, u->picks[i].surah);
        if(u->picks[i].surah && f && f->state == FILE_WHOLE)
        {
            *id = u->picks[i].id;
            *surah = u->picks[i].surah;
            return 1;
        }
    }
    return 0;
}

/* The question's title and text: the label of its action. */
static const char* words(const struct ui* u, char* title, size_t tn, char* text, size_t n)
{
    struct select_counts k;
    select_count(u, &k);
    int r = k.reciters;
    switch(u->confirm)
    {
    case CONFIRM_DELETE:
        snprintf(title, tn, "%s", T("confirm.delete_title"));
        one_file(u, u->confirm_track.id, u->confirm_track.surah, text, n);
        return T("confirm.do_delete");
    case CONFIRM_SEL_DELETE:
    {
        const char* id;
        int surah;
        if(k.whole == 1 && only_whole(u, &id, &surah))
        {
            snprintf(title, tn, "%s", T("confirm.delete_title"));
            one_file(u, id, surah, text, n);
        }
        else
        {
            char size[48], glued[64];
            ui_fmt_size(size, sizeof(size), k.whole_bytes);
            glue(size, glued, sizeof(glued));
            snprintf(title, tn, T("confirm.delete_many_title"), k.whole);
            snprintf(text, n, T("confirm.delete_many"), glued);
        }
        return T("confirm.do_delete");
    }
    case CONFIRM_SEL_FAVOURITE:
        snprintf(title, tn, "%s", T("confirm.fav_add_title"));
        /* A mix: how many were favourites already. */
        if(k.fav)
            snprintf(text, n, TN(r ? "confirm.fav_add_mixed_reciters" : "confirm.fav_add_mixed_surahs", k.fav),
                     k.fav + k.plain, k.fav);
        else
            snprintf(text, n, T(r ? "confirm.fav_add_reciters" : "confirm.fav_add_surahs"), k.plain);
        return T("confirm.do_add");
    default:
        snprintf(title, tn, "%s", T("confirm.fav_remove_title"));
        if(k.plain)
            snprintf(text, n, TN(r ? "confirm.fav_remove_mixed_reciters" : "confirm.fav_remove_mixed_surahs", k.fav),
                     k.total, k.fav);
        else
            snprintf(text, n, T(r ? "confirm.fav_remove_reciters" : "confirm.fav_remove_surahs"), k.fav);
        return T("confirm.do_remove");
    }
}

void confirm_draw(const struct ui* u, struct canvas* c, int bottom)
{
    canvas_rect(c, 0, 0, c->w, c->h, C_DIM);
    char title[160], text[400];
    const char* action = words(u, title, sizeof(title), text, sizeof(text));
    int w = Z(u, 860), pad = Z(u, 40), px = Z(u, 26), line_h = px * 3 / 2, row_h = Z(u, 62);
    int lines = ui_wrap(text, FONT_REGULAR, px, w - 2 * pad, g_lines, g_para_end, LINES_MAX);
    int h = pad + Z(u, 40) + Z(u, 12) + lines * line_h + Z(u, 28) + 2 * row_h + Z(u, 16);
    int x = SAFE_X + (SAFE_W - w) / 2, y = SAFE_Y + (bottom - SAFE_Y - h) / 2;
    canvas_round_rect(c, x, y, w, h, Z(u, 22), C_PANEL);
    int base = y + pad + Z(u, 26);
    font_draw_fit(c, FONT_MEDIUM, Z(u, 32), x + pad, base, w - 2 * pad, title, C_TEXT);
    base += Z(u, 12) + Z(u, 14);
    for(int i = 0; i < lines; i++)
    {
        base += line_h;
        font_draw_fit(c, FONT_REGULAR, px, x + pad, base, w - 2 * pad, g_lines[i], C_TEXT2);
    }
    /* What takes away shows in the colour of errors. */
    int takes = u->confirm != CONFIRM_SEL_FAVOURITE;
    int ry = base + Z(u, 28);
    for(int i = 0; i < 2; i++, ry += row_h)
    {
        if(i == u->confirm_focus)
        {
            canvas_round_rect(c, x + Z(u, 16), ry, w - Z(u, 32), row_h - Z(u, 6), Z(u, 12), C_FOCUS_TINT);
            canvas_round_frame(c, x + Z(u, 16), ry, w - Z(u, 32), row_h - Z(u, 6), Z(u, 12), Z(u, 3), C_FOCUS);
        }
        font_draw_fit(c, FONT_REGULAR, u->text_px, x + pad, ry + Z(u, 38), w - 2 * pad, i ? T("confirm.cancel") : action,
                      !i && takes ? C_ERROR : C_TEXT);
    }
}
