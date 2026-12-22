#include <stdio.h>
#include <string.h>

#include "font.h"
#include "i18n.h"
#include "ui_parts.h"

/* The OPTIONS menu over the lists (app/ui.c opens it): what can be done
   with the focused row and with the list shown; while rows are chosen
   (app/select.c), what can be done with them. */

static const char* const kOrder[FAV_ORDER_COUNT] = {"order.surah", "order.reciter", "order.added"};
static const char* const kFilter[FAV_FILTER_COUNT] = {"filter.all", "filter.downloaded", "filter.not_downloaded"};

const char* ui_order_label(int order)
{
    return T(kOrder[order >= 0 && order < FAV_ORDER_COUNT ? order : 0]);
}

const char* ui_filter_label(int filter)
{
    return T(kFilter[filter >= 0 && filter < FAV_FILTER_COUNT ? filter : 0]);
}

/* The items of the focused row: a track whose recitation left the
   repositories can still be taken out of the favourites, and its file
   deleted. Their count. */
static int track_items(const struct ui* u, int* menu)
{
    int n = 0;
    const char* id;
    int surah;
    if(!ui_focused_track(u, &id, &surah))
        return 0;
    int known = ui_available(u, id, surah);
    const struct file_item* f = data_file(u->data, id, surah);
    if(known || data_is_favourite(u->data, id, surah))
        menu[n++] = MENU_FAVOURITE;
    if(known && (!f || f->state == FILE_FAILED))
        menu[n++] = MENU_DOWNLOAD;
    if(f && f->state != FILE_WHOLE)
        menu[n++] = MENU_CANCEL;
    if(f && f->state == FILE_WHOLE)
        menu[n++] = MENU_DELETE;
    return n;
}

void menu_open(struct ui* u)
{
    int n = 0;
    if(u->selecting)
        n = select_menu(u, u->menu);
    else
    {
        n = track_items(u, u->menu);
        if(u->tab == TAB_RECITERS && u->nreciters)
            u->menu[n++] = MENU_FAVOURITE;
        if(select_possible(u))
            u->menu[n++] = MENU_SELECT;
        if(ui_searchable(u))
        {
            u->menu[n++] = MENU_SEARCH;
            if(u->query[u->tab][0])
                u->menu[n++] = MENU_SEARCH_CLEAR;
        }
        if((u->tab == TAB_SURAHS && ui_chosen(u)) || (u->tab == TAB_RECITERS && u->nreciters))
            u->menu[n++] = MENU_DOWNLOAD_ALL;
        /* One download not whole is enough to offer stopping them all. */
        for(size_t i = 0; i < u->data->nfiles; i++)
            if(u->data->files[i].state != FILE_WHOLE)
            {
                u->menu[n++] = MENU_CANCEL_ALL;
                break;
            }
        if(u->tab == TAB_RECITERS)
            u->menu[n++] = MENU_RIWAYA;
        if(u->tab == TAB_FAVOURITES)
        {
            u->menu[n++] = MENU_ORDER;
            u->menu[n++] = MENU_FILTER;
        }
        u->menu[n++] = MENU_SETTINGS;
    }
    u->menu_count = n;
    u->menu_focus = 0;
    u->menu_open = 1;
}

/* The riwayat of the catalog after (dir > 0) or before the one shown,
   "" (every one) between the last and the first. */
static void step_riwaya(struct ui* u, int dir)
{
    const struct catalog* c = &u->data->catalog;
    const char* words[64];
    int n = 0;
    for(size_t i = 0; i < c->count && n < 64; i++)
    {
        int known = 0;
        for(int k = 0; k < n && !known; k++)
            known = !strcmp(words[k], c->list[i].riwaya);
        if(!known)
            words[n++] = c->list[i].riwaya;
    }
    int at = -1;
    for(int k = 0; k < n; k++)
        if(!strcmp(words[k], u->riwaya))
            at = k;
    at += dir;
    if(at < -1)
        at = n - 1;
    if(at >= n)
        at = -1;
    snprintf(u->riwaya, sizeof(u->riwaya), "%s", at < 0 ? "" : words[at]);
    u->focus[TAB_RECITERS] = 0;
    ui_data_changed(u);
}

static int value_item(int item)
{
    return item == MENU_RIWAYA || item == MENU_ORDER || item == MENU_FILTER;
}

int ui_menu_value_row(const struct ui* u)
{
    return u->menu_open && value_item(u->menu[u->menu_focus]);
}

/* ←/→ on a row with a value. */
static struct ui_action step_value(struct ui* u, int item, int dir)
{
    switch(item)
    {
    case MENU_RIWAYA:
        step_riwaya(u, dir);
        return ui_act(UA_REDRAW, 0);
    case MENU_ORDER:
        data_sort_favourites(u->data, (u->data->fav_order + dir + FAV_ORDER_COUNT) % FAV_ORDER_COUNT);
        ui_data_changed(u);
        return ui_act(UA_FAVOURITES, 0);
    case MENU_FILTER:
        /* Saved with the order (UA_FAVOURITES without a track). */
        u->fav_filter = (u->fav_filter + dir + FAV_FILTER_COUNT) % FAV_FILTER_COUNT;
        u->focus[TAB_FAVOURITES] = 0;
        u->top[TAB_FAVOURITES] = 0;
        ui_data_changed(u);
        return ui_act(UA_FAVOURITES, 0);
    default:
        return ui_act(UA_NONE, 0);
    }
}

/* The confirm button on an item. */
static struct ui_action choose(struct ui* u, int item)
{
    const char* id;
    int surah;
    int track = ui_focused_track(u, &id, &surah);
    switch(item)
    {
    case MENU_FAVOURITE:
        return ui_toggle_favourite(u);
    case MENU_DOWNLOAD:
        return track ? ui_track_action(UA_COMMAND, QR_CMD_DOWNLOAD, id, surah) : ui_act(UA_REDRAW, 0);
    case MENU_CANCEL:
        return track ? ui_track_action(UA_COMMAND, QR_CMD_CANCEL, id, surah) : ui_act(UA_REDRAW, 0);
    case MENU_DELETE:
        /* A file deleted is downloaded again only with the Internet:
           asked first. */
        if(track)
            confirm_delete(u, id, surah);
        return ui_act(UA_REDRAW, 0);
    case MENU_CANCEL_ALL:
        return ui_command(QR_CMD_CANCEL, 0, "*");
    case MENU_DOWNLOAD_ALL:
    {
        /* The readings shown may have left no reciter since the menu
           opened. */
        if(u->tab == TAB_RECITERS && !u->nreciters)
            return ui_act(UA_REDRAW, 0);
        const char* rid = u->tab == TAB_RECITERS ? u->data->catalog.list[u->reciters[u->focus[TAB_RECITERS]]].id
                                                 : u->recitation;
        return ui_track_action(UA_COMMAND, QR_CMD_DOWNLOAD, rid, 0);
    }
    case MENU_SETTINGS:
        u->options_open = 1;
        u->options_focus = 0;
        u->options_top = 0;
        return ui_act(UA_REDRAW, 0);
    case MENU_SEARCH:
        return ui_act(UA_SEARCH, u->tab);
    case MENU_SEARCH_CLEAR:
        ui_search(u, "");
        return ui_act(UA_REDRAW, 0);
    case MENU_SELECT:
        select_start(u);
        return ui_act(UA_REDRAW, 0);
    case MENU_SEL_ALL:
    case MENU_SEL_NONE:
    case MENU_SEL_FAVOURITE:
    case MENU_SEL_UNFAVOURITE:
    case MENU_SEL_DOWNLOAD:
    case MENU_SEL_CANCEL:
    case MENU_SEL_DELETE:
    case MENU_SEL_END:
        return select_do(u, item);
    default:
        return ui_act(UA_REDRAW, 0);
    }
}

struct ui_action menu_key(struct ui* u, enum ui_key key, int confirm, int back)
{
    int item = u->menu[u->menu_focus];
    if(back || key == KEY_OPTIONS)
    {
        u->menu_open = 0;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_UP || key == KEY_DOWN)
    {
        int to = u->menu_focus + (key == KEY_UP ? -1 : 1);
        if(to < 0 || to >= u->menu_count)
            return ui_act(UA_NONE, 0);
        u->menu_focus = to;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_LEFT || key == KEY_RIGHT)
        return step_value(u, item, key == KEY_LEFT ? -1 : 1);
    if(!confirm)
        return ui_act(UA_NONE, 0);
    u->menu_open = 0;
    return choose(u, item);
}

static const char* menu_label(const struct ui* u, int item, char* buf, size_t n)
{
    const char* id;
    int surah;
    switch(item)
    {
    case MENU_FAVOURITE:
        if(u->tab == TAB_RECITERS)
            return u->nreciters &&
                           data_is_fav_reciter(u->data, u->data->catalog.list[u->reciters[u->focus[TAB_RECITERS]]].id)
                       ? T("menu.unfavourite")
                       : T("menu.favourite");
        return ui_focused_track(u, &id, &surah) && data_is_favourite(u->data, id, surah) ? T("menu.unfavourite")
                                                                                          : T("menu.favourite");
    case MENU_DOWNLOAD:
    {
        /* Offered again for a download that failed. */
        const struct file_item* f = ui_focused_track(u, &id, &surah) ? data_file(u->data, id, surah) : NULL;
        return f ? T("menu.retry") : T("menu.download");
    }
    case MENU_CANCEL:
        return T("menu.cancel");
    case MENU_DELETE:
        return T("menu.delete");
    case MENU_DOWNLOAD_ALL:
        return T("menu.download_all");
    case MENU_CANCEL_ALL:
        return T("menu.cancel_all");
    case MENU_SEARCH:
        return T("menu.search");
    case MENU_SEARCH_CLEAR:
        return T("menu.search_clear");
    case MENU_SELECT:
        return T("menu.select");
    case MENU_RIWAYA:
    {
        char word[64];
        snprintf(buf, n, T("menu.riwaya"),
                 u->riwaya[0] ? ui_word("riwaya", u->riwaya, word, sizeof(word)) : T("menu.all_readings"));
        return buf;
    }
    case MENU_ORDER:
        snprintf(buf, n, T("menu.order"), ui_order_label(u->data->fav_order));
        return buf;
    case MENU_FILTER:
        snprintf(buf, n, T("menu.filter"), ui_filter_label(u->fav_filter));
        return buf;
    case MENU_SETTINGS:
        return T("menu.settings");
    default:
        return select_label(u, item, buf, n);
    }
}

/* A panel of the menu's rows in the middle of the dimmed screen. */
void menu_draw(const struct ui* u, struct canvas* c, int bottom)
{
    canvas_rect(c, 0, 0, c->w, c->h, C_DIM);
    /* Under the rows, at the bottom right: the right stick sizes the text
       here, and only here. */
    int row_h = Z(u, 62), w = Z(u, 760), hint_h = Z(u, 56);
    int h = u->menu_count * row_h + Z(u, 40) + hint_h;
    int x = SAFE_X + (SAFE_W - w) / 2, y = SAFE_Y + (bottom - SAFE_Y - h) / 2;
    canvas_round_rect(c, x, y, w, h, Z(u, 22), C_PANEL);
    ui_text_size_hint(u, c, x + w - Z(u, 32), y + h - Z(u, 20) - hint_h / 2);
    for(int i = 0; i < u->menu_count; i++)
    {
        int ry = y + Z(u, 20) + i * row_h;
        if(i == u->menu_focus)
        {
            canvas_round_rect(c, x + Z(u, 16), ry, w - Z(u, 32), row_h - Z(u, 6), Z(u, 12), C_FOCUS_TINT);
            canvas_round_frame(c, x + Z(u, 16), ry, w - Z(u, 32), row_h - Z(u, 6), Z(u, 12), Z(u, 3), C_FOCUS);
        }
        char buf[160];
        const char* label = menu_label(u, u->menu[i], buf, sizeof(buf));
        int value = value_item(u->menu[i]);
        int lx = x + Z(u, 40) + (value ? Z(u, 30) : 0);
        int base = ry + Z(u, 38);
        if(value)
        {
            ui_triangle(c, x + Z(u, 44), base - Z(u, 9), Z(u, 8), 3, C_TEXT2);
            ui_triangle(c, x + w - Z(u, 44), base - Z(u, 9), Z(u, 8), 1, C_TEXT2);
        }
        font_draw_fit(c, FONT_REGULAR, u->text_px, lx, base, w - Z(u, 80) - (lx - x - Z(u, 40)) - (value ? Z(u, 30) : 0),
                      label, C_TEXT);
    }
}
