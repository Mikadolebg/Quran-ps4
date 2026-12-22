#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "i18n.h"
#include "ui_parts.h"

/* Rows chosen one by one (MENU_SELECT) for the OPTIONS menu to act on
   them all: the favourites, the downloads. The confirm button checks or
   unchecks the focused row, the back button ends the choosing, and so
   does an action. Rows are kept by their track, a reciter by its id, so
   that they stay chosen while the lists move under them. The favourites
   change here at once; the service is told in one command for them all
   (UA_SELECTION, app/main.c). Some actions are asked first (app/
   confirm.c). */

/* More favourites than this added or removed at once are asked first; a
   mix of favourites and others always is. */
#define ASK_ABOVE 3

static long find_pick(const struct ui* u, const char* id, int surah)
{
    for(size_t i = 0; i < u->npicks; i++)
        if(u->picks[i].surah == surah && !strcmp(u->picks[i].id, id))
            return (long)i;
    return -1;
}

int ui_picked(const struct ui* u, const char* id, int surah)
{
    return u->selecting && find_pick(u, id, surah) >= 0;
}

/* Appends id:surah to a list grown as needed: 0, or -1 without memory. */
static int push(struct track_ref** list, size_t* n, size_t* cap, const char* id, int surah)
{
    if(*n == *cap)
    {
        size_t grown_cap = *cap ? *cap * 2 : 32;
        struct track_ref* grown = realloc(*list, grown_cap * sizeof(*grown));
        if(!grown)
            return -1;
        *list = grown;
        *cap = grown_cap;
    }
    snprintf((*list)[*n].id, QR_ID_MAX, "%s", id);
    (*list)[*n].surah = surah;
    (*n)++;
    return 0;
}

/* Row i of the list shown: its track, or its reciter with surah 0. */
static int row_ref(const struct ui* u, size_t i, const char** id, int* surah)
{
    if(u->tab != TAB_RECITERS)
        return ui_row_track(u, u->tab, i, id, surah);
    if(i >= u->nreciters)
        return 0;
    *id = u->data->catalog.list[u->reciters[i]].id;
    *surah = 0;
    return 1;
}

/* Something can be done with it: a reciter, or a track the recitation
   has, a favourite or a file (of a recitation that left the
   repositories, maybe). */
static int usable(const struct ui* u, const char* id, int surah)
{
    return !surah || ui_available(u, id, surah) || data_is_favourite(u->data, id, surah) ||
           data_file(u->data, id, surah);
}

static int is_favourite(const struct ui* u, const struct track_ref* t)
{
    return t->surah ? data_is_favourite(u->data, t->id, t->surah) : data_is_fav_reciter(u->data, t->id);
}

void select_start(struct ui* u)
{
    u->selecting = 1;
    u->npicks = 0;
    const char* id;
    int surah;
    /* The row it was asked from, chosen already. */
    if(row_ref(u, u->focus[u->tab], &id, &surah) && usable(u, id, surah))
        push(&u->picks, &u->npicks, &u->picks_cap, id, surah);
}

void select_end(struct ui* u)
{
    u->selecting = 0;
    u->npicks = 0;
}

struct ui_action select_toggle(struct ui* u)
{
    const char* id;
    int surah;
    if(!row_ref(u, u->focus[u->tab], &id, &surah) || !usable(u, id, surah))
        return ui_act(UA_NONE, 0);
    long at = find_pick(u, id, surah);
    if(at >= 0)
        u->picks[at] = u->picks[--u->npicks];
    else if(push(&u->picks, &u->npicks, &u->picks_cap, id, surah) != 0)
        return ui_act(UA_NONE, 0);
    return ui_act(UA_REDRAW, 0);
}

void select_prune(struct ui* u)
{
    if(!u->selecting)
        return;
    size_t rows = ui_row_count(u, u->tab), kept = 0;
    for(size_t k = 0; k < u->npicks; k++)
    {
        const struct track_ref* p = &u->picks[k];
        int listed = 0;
        for(size_t i = 0; i < rows && !listed; i++)
        {
            const char* id;
            int surah;
            listed = row_ref(u, i, &id, &surah) && surah == p->surah && !strcmp(id, p->id);
        }
        if(listed && usable(u, p->id, p->surah))
            u->picks[kept++] = *p;
    }
    u->npicks = kept;
}

void select_count(const struct ui* u, struct select_counts* k)
{
    memset(k, 0, sizeof(*k));
    k->reciters = u->tab == TAB_RECITERS;
    for(size_t i = 0; i < u->npicks; i++)
    {
        const struct track_ref* p = &u->picks[i];
        int known = !p->surah || ui_available(u, p->id, p->surah);
        k->total++;
        if(is_favourite(u, p))
            k->fav++;
        else if(known)
            k->plain++;
        if(!p->surah)
            continue;
        const struct file_item* f = data_file(u->data, p->id, p->surah);
        if(known && (!f || f->state == FILE_FAILED))
            k->downloadable++;
        if(f && f->state != FILE_WHOLE)
            k->cancellable++;
        if(f && f->state == FILE_WHOLE)
        {
            k->whole++;
            k->whole_bytes += f->held;
        }
    }
}

/* A row of the list shown can be chosen; one not chosen yet (unpicked),
   a favourite reciter being listed twice. */
static int any_row(const struct ui* u, int unpicked)
{
    size_t rows = ui_row_count(u, u->tab);
    for(size_t i = 0; i < rows; i++)
    {
        const char* id;
        int surah;
        if(row_ref(u, i, &id, &surah) && usable(u, id, surah) && (!unpicked || find_pick(u, id, surah) < 0))
            return 1;
    }
    return 0;
}

int select_possible(const struct ui* u)
{
    return any_row(u, 0);
}

int select_menu(const struct ui* u, int* menu)
{
    struct select_counts k;
    select_count(u, &k);
    int n = 0;
    /* What is done with the rows first, then the choosing. */
    if(k.plain)
        menu[n++] = MENU_SEL_FAVOURITE;
    if(k.fav)
        menu[n++] = MENU_SEL_UNFAVOURITE;
    if(k.downloadable)
        menu[n++] = MENU_SEL_DOWNLOAD;
    if(k.cancellable)
        menu[n++] = MENU_SEL_CANCEL;
    if(k.whole)
        menu[n++] = MENU_SEL_DELETE;
    if(any_row(u, 1))
        menu[n++] = MENU_SEL_ALL;
    if(k.total)
        menu[n++] = MENU_SEL_NONE;
    menu[n++] = MENU_SEL_END;
    return n;
}

const char* select_label(const struct ui* u, int item, char* buf, size_t n)
{
    struct select_counts k;
    select_count(u, &k);
    switch(item)
    {
    case MENU_SEL_ALL:
        return T("menu.sel_all");
    case MENU_SEL_NONE:
        return T("menu.sel_none");
    case MENU_SEL_FAVOURITE:
        /* A mix: those already favourites stay. */
        return T(k.fav ? "menu.sel_favourite_all" : "menu.sel_favourite");
    case MENU_SEL_UNFAVOURITE:
        return T(k.plain ? "menu.sel_unfavourite_all" : "menu.sel_unfavourite");
    case MENU_SEL_DOWNLOAD:
        snprintf(buf, n, T("menu.sel_download"), k.downloadable);
        return buf;
    case MENU_SEL_CANCEL:
        snprintf(buf, n, T("menu.sel_cancel"), k.cancellable);
        return buf;
    case MENU_SEL_DELETE:
        snprintf(buf, n, T("menu.sel_delete"), k.whole);
        return buf;
    case MENU_SEL_END:
        return T("menu.sel_end");
    default:
        return "";
    }
}

/* A row chosen that action (enum qr_selection) changes. */
static int concerned(const struct ui* u, const struct track_ref* p, int action)
{
    int known = !p->surah || ui_available(u, p->id, p->surah);
    const struct file_item* f = p->surah ? data_file(u->data, p->id, p->surah) : NULL;
    switch(action)
    {
    case QR_SEL_FAVOURITE:
        return known && !is_favourite(u, p);
    case QR_SEL_UNFAVOURITE:
        return is_favourite(u, p);
    case QR_SEL_DOWNLOAD:
        return p->surah && known && (!f || f->state == FILE_FAILED);
    case QR_SEL_CANCEL:
        return f && f->state != FILE_WHOLE;
    case QR_SEL_DELETE:
        return f && f->state == FILE_WHOLE;
    default:
        return 0;
    }
}

/* The rows action changes into batch, the favourites changed here at
   once; the choosing ends. */
static struct ui_action finish(struct ui* u, int action)
{
    int64_t now = (int64_t)time(NULL);
    u->nbatch = 0;
    for(size_t i = 0; i < u->npicks; i++)
    {
        const struct track_ref* p = &u->picks[i];
        if(!concerned(u, p, action))
            continue;
        if(push(&u->batch, &u->nbatch, &u->batch_cap, p->id, p->surah) != 0)
            break;
        if(action == QR_SEL_FAVOURITE || action == QR_SEL_UNFAVOURITE)
        {
            int on = action == QR_SEL_FAVOURITE;
            if(p->surah)
                data_set_favourite(u->data, p->id, p->surah, on, now);
            else
                data_set_fav_reciter(u->data, p->id, on);
        }
    }
    select_end(u);
    ui_data_changed(u);
    return u->nbatch ? ui_act(UA_SELECTION, action) : ui_act(UA_REDRAW, 0);
}

struct ui_action select_apply(struct ui* u, int confirm)
{
    switch(confirm)
    {
    case CONFIRM_SEL_FAVOURITE:
        return finish(u, QR_SEL_FAVOURITE);
    case CONFIRM_SEL_UNFAVOURITE:
        return finish(u, QR_SEL_UNFAVOURITE);
    case CONFIRM_SEL_DELETE:
        return finish(u, QR_SEL_DELETE);
    default:
        return ui_act(UA_REDRAW, 0);
    }
}

/* Every row that can be chosen, chosen. */
static void pick_all(struct ui* u)
{
    size_t rows = ui_row_count(u, u->tab);
    for(size_t i = 0; i < rows; i++)
    {
        const char* id;
        int surah;
        if(row_ref(u, i, &id, &surah) && usable(u, id, surah) && find_pick(u, id, surah) < 0 &&
           push(&u->picks, &u->npicks, &u->picks_cap, id, surah) != 0)
            return;
    }
}

struct ui_action select_do(struct ui* u, int item)
{
    struct select_counts k;
    select_count(u, &k);
    int mixed = k.fav && k.plain;
    switch(item)
    {
    case MENU_SEL_ALL:
        pick_all(u);
        return ui_act(UA_REDRAW, 0);
    case MENU_SEL_NONE:
        u->npicks = 0;
        return ui_act(UA_REDRAW, 0);
    case MENU_SEL_END:
        select_end(u);
        return ui_act(UA_REDRAW, 0);
    case MENU_SEL_FAVOURITE:
        if(mixed || k.plain > ASK_ABOVE)
        {
            confirm_ask(u, CONFIRM_SEL_FAVOURITE);
            return ui_act(UA_REDRAW, 0);
        }
        return finish(u, QR_SEL_FAVOURITE);
    case MENU_SEL_UNFAVOURITE:
        if(mixed || k.fav > ASK_ABOVE)
        {
            confirm_ask(u, CONFIRM_SEL_UNFAVOURITE);
            return ui_act(UA_REDRAW, 0);
        }
        return finish(u, QR_SEL_UNFAVOURITE);
    case MENU_SEL_DOWNLOAD:
        return finish(u, QR_SEL_DOWNLOAD);
    case MENU_SEL_CANCEL:
        return finish(u, QR_SEL_CANCEL);
    case MENU_SEL_DELETE:
        /* Files deleted are downloaded again only with the Internet. */
        confirm_ask(u, CONFIRM_SEL_DELETE);
        return ui_act(UA_REDRAW, 0);
    default:
        return ui_act(UA_REDRAW, 0);
    }
}

void ui_checkbox(const struct ui* u, struct canvas* c, float cx, float cy, int on)
{
    float s = (float)Z(u, 26), r = (float)Z(u, 6), t = (float)Z(u, 3);
    if(!on)
    {
        canvas_round_frame(c, cx - s / 2, cy - s / 2, s, s, r, t * 0.75f, C_TEXT2);
        return;
    }
    canvas_round_rect(c, cx - s / 2, cy - s / 2, s, s, r, C_ACCENT);
    canvas_line(c, cx - s * 0.27f, cy + s * 0.02f, cx - s * 0.07f, cy + s * 0.22f, t, C_ON_ACCENT);
    canvas_line(c, cx - s * 0.07f, cy + s * 0.22f, cx + s * 0.28f, cy - s * 0.2f, t, C_ON_ACCENT);
}
