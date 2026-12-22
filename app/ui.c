#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "font.h"
#include "i18n.h"
#include "surah.h"
#include "ui_parts.h"

static const int kTextSizes[] = {30, 33, 36};
#define TEXT_SIZE_COUNT (int)(sizeof(kTextSizes) / sizeof(kTextSizes[0]))

#define DEFAULT_VOLUME 70
/* The reciter chosen at first: the most widespread recitation, when the
   catalog has it. */
#define DEFAULT_RECITATION "mishary-rashid-alafasy-hafs-murattal"
/* Holding ↑/↓ on a list: a row at a time, then FAST_ROWS rows after
   FAST_MS, FASTEST_ROWS after FASTEST_MS. */
#define FAST_MS      1500
#define FASTEST_MS   4000
#define FAST_ROWS    5
#define FASTEST_ROWS 20

/* ------------------------------------------------------------------ */
/* State                                                               */

void ui_init(struct ui* u, struct data* d, int text_px, int enter_cross)
{
    memset(u, 0, sizeof(*u));
    u->data = d;
    u->text_px = ui_text_size_valid(text_px) ? text_px : UI_TEXT_DEFAULT;
    u->enter_cross = enter_cross;
    u->screen = UI_STARTING;
    u->volume_target = -1;
    u->volume_step = QR_VOLUME_STEP_DEFAULT;
    u->seek_back_s = QR_SEEK_STEP_DEFAULT;
    u->seek_forward_s = QR_SEEK_STEP_DEFAULT;
    u->lang_choice = -1;
    u->lang_system = i18n_in_use();
}

void ui_free(struct ui* u)
{
    free(u->reciters);
    free(u->favs);
    free(u->picks);
    free(u->batch);
    u->reciters = NULL;
    u->favs = NULL;
    u->picks = u->batch = NULL;
    u->nreciters = u->nfavs = u->npicks = u->nbatch = 0;
    u->picks_cap = u->batch_cap = 0;
}

void ui_duration(char* out, size_t n, int seconds)
{
    if(seconds < 60)
        snprintf(out, n, T("unit.seconds"), seconds);
    else if(seconds % 60 == 0)
        snprintf(out, n, T("unit.minutes"), seconds / 60);
    else
        snprintf(out, n, T("unit.minutes_seconds"), seconds / 60, seconds % 60);
}

int ui_language(const struct ui* u)
{
    return u->lang_choice >= 0 ? u->lang_choice : u->lang_system;
}

void ui_set_language(struct ui* u, int choice, int system)
{
    int count = (int)i18n_lang_count;
    u->lang_choice = choice >= 0 && choice < count ? choice : -1;
    u->lang_system = system >= 0 && system < count ? system : 0;
    int lang = ui_language(u);
    i18n_use(lang);
    font_prefer(i18n_langs[lang].code);
}

int ui_text_size_valid(int px)
{
    for(int i = 0; i < TEXT_SIZE_COUNT; i++)
        if(kTextSizes[i] == px)
            return 1;
    return 0;
}

void ui_status(struct ui* u, const struct qr_status* st)
{
    u->st = *st;
    u->have_status = 1;
    /* The playback settings are the service's: the app and the remote
       control page both change them. */
    if(st->seek_back_s >= QR_SEEK_STEP_MIN && st->seek_back_s <= QR_SEEK_STEP_MAX)
        u->seek_back_s = (int)st->seek_back_s;
    if(st->seek_forward_s >= QR_SEEK_STEP_MIN && st->seek_forward_s <= QR_SEEK_STEP_MAX)
        u->seek_forward_s = (int)st->seek_forward_s;
    if(st->volume_step >= QR_VOLUME_STEP_MIN && st->volume_step <= QR_VOLUME_STEP_MAX)
        u->volume_step = (int)st->volume_step;
    if(u->volume_target == (int)st->volume)
        u->volume_target = -1;
}

int ui_volume(const struct ui* u)
{
    if(u->volume_target >= 0)
        return u->volume_target;
    return u->have_status ? (int)u->st.volume : DEFAULT_VOLUME;
}

int ui_track_loaded(const struct ui* u)
{
    return u->have_status && u->st.state != QR_STATE_STOPPED && u->st.surah;
}

/* A label for a riwaya or a style: its text when there is one, else the
   slug with its first letter in capitals. */
const char* ui_word(const char* prefix, const char* slug, char* buf, size_t n)
{
    /* Keys have no hyphen: "duri-kisai" is "riwaya.duri_kisai". */
    char key[64];
    snprintf(key, sizeof(key), "%s.%s", prefix, slug);
    for(char* c = key; *c; c++)
        if(*c == '-')
            *c = '_';
    const char* t = T(key);
    if(strcmp(t, key) != 0)
        return t;
    snprintf(buf, n, "%s", slug);
    if(buf[0] >= 'a' && buf[0] <= 'z')
        buf[0] = (char)(buf[0] - 'a' + 'A');
    for(char* c = buf; *c; c++)
        if(*c == '-')
            *c = ' ';
    return buf;
}

/* ------------------------------------------------------------------ */
/* Lists                                                               */

const struct recitation* ui_chosen(const struct ui* u)
{
    long i = data_recitation(u->data, u->recitation);
    return i >= 0 ? &u->data->catalog.list[i] : NULL;
}

size_t ui_row_count(const struct ui* u, int tab)
{
    switch(tab)
    {
    case TAB_SURAHS:
        return u->query[TAB_SURAHS][0] ? u->nfound : SURAH_COUNT;
    case TAB_RECITERS:
        return u->nreciters;
    case TAB_FAVOURITES:
        return u->nfavs;
    case TAB_DOWNLOADS:
        return u->data->nfiles;
    case TAB_RECENT:
        return u->data->nrecent;
    default:
        return 0;
    }
}

/* The track of row i of tab: 1 with its recitation and surah, 0 for a row
   that is not a track (a reciter). */
int ui_row_track(const struct ui* u, int tab, size_t i, const char** id, int* surah)
{
    if(i >= ui_row_count(u, tab))
        return 0;
    switch(tab)
    {
    case TAB_SURAHS:
        *id = u->recitation;
        *surah = u->query[TAB_SURAHS][0] ? u->found[i] : (int)i + 1;
        return 1;
    case TAB_FAVOURITES:
        /* Rows the lists did not follow yet show nothing. */
        if(u->favs[i] >= u->data->nfav)
            return 0;
        *id = u->data->fav[u->favs[i]].id;
        *surah = u->data->fav[u->favs[i]].surah;
        return 1;
    case TAB_DOWNLOADS:
        *id = u->data->files[i].id;
        *surah = u->data->files[i].surah;
        return 1;
    case TAB_RECENT:
        *id = u->data->recent[i].id;
        *surah = u->data->recent[i].surah;
        return 1;
    default:
        return 0;
    }
}

int ui_focused_track(const struct ui* u, const char** id, int* surah)
{
    return ui_row_track(u, u->tab, u->focus[u->tab], id, surah);
}

static int is_current(const struct ui* u, const char* id, int surah)
{
    return ui_track_loaded(u) && (int)u->st.surah == surah && !strcmp(u->st.recitation, id);
}

int ui_list_longer_than_page(const struct ui* u)
{
    return ui_row_count(u, u->tab) > (size_t)(u->page_rows > 0 ? u->page_rows : 0);
}

int ui_focus_is_current(const struct ui* u)
{
    const char* id;
    int surah;
    return ui_focused_track(u, &id, &surah) && is_current(u, id, surah);
}

/* A surah the reciter chosen lacks: TAB_SURAHS says so on its row. */
int ui_available(const struct ui* u, const char* id, int surah)
{
    long i = data_recitation(u->data, id);
    return i >= 0 && recitation_has(&u->data->catalog.list[i], surah);
}

int ui_focus_usable(const struct ui* u)
{
    if(u->tab == TAB_RECITERS)
        return u->nreciters > 0;
    const char* id;
    int surah;
    return ui_focused_track(u, &id, &surah) && ui_available(u, id, surah);
}

/* The favourites shown, by fav_filter: their indices in data->fav. */
static void filter_favourites(struct ui* u)
{
    const struct data* d = u->data;
    free(u->favs);
    u->favs = d->nfav ? malloc(d->nfav * sizeof(*u->favs)) : NULL;
    u->nfavs = 0;
    for(size_t i = 0; u->favs && i < d->nfav; i++)
    {
        const struct file_item* f = u->fav_filter == FAV_SHOW_ALL ? NULL : data_file(d, d->fav[i].id, d->fav[i].surah);
        int whole = f && f->state == FILE_WHOLE;
        if(u->fav_filter == FAV_SHOW_ALL || whole == (u->fav_filter == FAV_SHOW_DOWNLOADED))
            u->favs[u->nfavs++] = i;
    }
}

void ui_data_changed(struct ui* u)
{
    const struct catalog* c = &u->data->catalog;
    filter_favourites(u);
    free(u->reciters);
    u->reciters = c->count ? malloc(2 * c->count * sizeof(*u->reciters)) : NULL;
    u->nreciters = u->reciters_favs = 0;
    /* The favourites first, then every reciter, the favourites among them
       again: of the riwaya shown both times. */
    const char* q = u->query[TAB_RECITERS];
    for(int pass = 0; pass < 2; pass++)
    {
        for(size_t i = 0; u->reciters && i < c->count; i++)
            if((!u->riwaya[0] || !strcmp(c->list[i].riwaya, u->riwaya)) &&
               (pass || data_is_fav_reciter(u->data, c->list[i].id)) &&
               (!q[0] || search_in(c->list[i].reciter, q) || search_in(c->list[i].reciter_ar, q)))
                u->reciters[u->nreciters++] = i;
        if(!pass)
            u->reciters_favs = u->nreciters;
    }
    if(!ui_chosen(u))
        ui_choose_recitation(u, u->recitation);
    for(int t = 0; t < TAB_COUNT; t++)
    {
        size_t n = ui_row_count(u, t);
        if(u->focus[t] >= n)
            u->focus[t] = n ? n - 1 : 0;
    }
    select_prune(u);
}

void ui_choose_recitation(struct ui* u, const char* id)
{
    const struct catalog* c = &u->data->catalog;
    const char* pick = id;
    if(data_recitation(u->data, pick) < 0)
        pick = data_recitation(u->data, DEFAULT_RECITATION) >= 0 ? DEFAULT_RECITATION : c->count ? c->list[0].id : "";
    snprintf(u->recitation, sizeof(u->recitation), "%s", pick);
}

/* Row i of the queue's list: the list shown, or every surah of recitation
   whole (not NULL): a surah its search found plays on into the next ones,
   and so does a track played lately, as the recitation goes on. */
static int queue_track(const struct ui* u, const char* whole, size_t i, const char** id, int* surah)
{
    if(!whole)
        return ui_row_track(u, u->tab, i, id, surah);
    *id = whole;
    *surah = (int)i + 1;
    return 1;
}

size_t ui_queue(const struct ui* u, char (*ids)[QR_ID_MAX], int* surahs, size_t max, size_t* start)
{
    const char* whole = NULL;
    size_t focus = u->focus[u->tab];
    const char* id;
    int surah;
    if(u->tab == TAB_SURAHS && u->query[TAB_SURAHS][0] && u->nfound)
    {
        whole = u->recitation;
        focus = (size_t)u->found[u->focus[TAB_SURAHS]] - 1;
    }
    else if(u->tab == TAB_RECENT && ui_focused_track(u, &id, &surah))
    {
        whole = id;
        focus = (size_t)surah - 1;
    }
    size_t n = 0, rows = whole ? SURAH_COUNT : ui_row_count(u, u->tab), before = 0;
    for(size_t i = 0; i < focus && i < rows; i++)
        before += queue_track(u, whole, i, &id, &surah) && ui_available(u, id, surah);
    /* A list longer than max starts at the focused track when it would
       not fit otherwise. */
    size_t skip = before < max ? 0 : before;
    *start = 0;
    for(size_t i = 0; i < rows && n < max; i++)
    {
        if(!queue_track(u, whole, i, &id, &surah) || !ui_available(u, id, surah))
            continue;
        if(skip)
        {
            skip--;
            continue;
        }
        if(i == focus)
            *start = n;
        snprintf(ids[n], QR_ID_MAX, "%s", id);
        surahs[n++] = surah;
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* Buttons                                                             */

struct ui_action ui_track_action(enum ui_action_kind kind, uint32_t command, const char* id, int surah)
{
    struct ui_action a = ui_act(kind, 0);
    a.command = command;
    snprintf(a.text, sizeof(a.text), "%s:%d", id, surah);
    return a;
}

/* ←/→: the volume by its step, going on from the last volume asked, so
   that a held direction keeps moving while the service's answers lag. */
static struct ui_action volume_key(struct ui* u, int dir)
{
    int from = ui_volume(u);
    int to = from + dir * u->volume_step;
    to = to < 0 ? 0 : to > 100 ? 100 : to;
    if(to == from)
        return ui_act(UA_NONE, 0);
    u->volume_target = to;
    return ui_command(QR_CMD_VOLUME, to, NULL);
}

/* The right stick in the OPTIONS menu: the next text size up or down. */
static struct ui_action zoom(struct ui* u, int dir)
{
    int i = 0;
    while(i < TEXT_SIZE_COUNT - 1 && kTextSizes[i] != u->text_px)
        i++;
    if(i + dir < 0 || i + dir >= TEXT_SIZE_COUNT)
        return ui_act(UA_NONE, 0);
    u->text_px = kTextSizes[i + dir];
    return ui_act(UA_TEXT_SIZE, u->text_px);
}

/* ↑/↓: a row, more while held. */
static struct ui_action move(struct ui* u, int dir)
{
    size_t n = ui_row_count(u, u->tab), *f = &u->focus[u->tab];
    if(!n)
        return ui_act(UA_NONE, 0);
    size_t step = u->held_ms >= FASTEST_MS ? FASTEST_ROWS : u->held_ms >= FAST_MS ? FAST_ROWS : 1;
    size_t to = dir < 0 ? (*f > step ? *f - step : 0) : (*f + step < n ? *f + step : n - 1);
    if(to == *f)
        return ui_act(UA_NONE, 0);
    *f = to;
    return ui_act(UA_REDRAW, 0);
}

/* The right stick on the lists: the focus and the view a page up or down,
   a page being the rows the list shows at the text size in use; the
   focused row keeps its place on screen until an end of the list. */
static struct ui_action page(struct ui* u, int dir)
{
    size_t n = ui_row_count(u, u->tab), *f = &u->focus[u->tab], *first = &u->top[u->tab];
    if(!n)
        return ui_act(UA_NONE, 0);
    size_t rows = u->page_rows > 0 ? (size_t)u->page_rows : 1;
    size_t to = dir < 0 ? (*f > rows ? *f - rows : 0) : (*f + rows < n ? *f + rows : n - 1);
    if(to == *f)
        return ui_act(UA_NONE, 0);
    *f = to;
    /* ui_draw keeps the view within the list and around the focus. */
    *first = dir < 0 ? (*first > rows ? *first - rows : 0) : *first + rows;
    return ui_act(UA_REDRAW, 0);
}

/* △ on a reciter: it goes in or out of the favourites at the top, and
   the focus stays on the same row of its part of the list. */
static struct ui_action toggle_fav_reciter(struct ui* u)
{
    size_t f = u->focus[TAB_RECITERS];
    if(f >= u->nreciters)
        return ui_act(UA_NONE, 0);
    size_t index = u->reciters[f];
    int in_favs = f < u->reciters_favs;
    char id[QR_ID_MAX];
    snprintf(id, sizeof(id), "%s", u->data->catalog.list[index].id);
    if(data_toggle_fav_reciter(u->data, id) < 0)
        return ui_act(UA_NONE, 0);
    ui_data_changed(u);
    /* Out of the favourites at the top: the rows below come up. In the
       whole list: the same reciter, a row lower when it went in. */
    if(in_favs)
        u->focus[TAB_RECITERS] = f < u->nreciters ? f : u->nreciters - 1;
    else
        for(size_t i = u->reciters_favs; i < u->nreciters; i++)
            if(u->reciters[i] == index)
                u->focus[TAB_RECITERS] = i;
    struct ui_action a = ui_act(UA_FAVOURITES, 0);
    snprintf(a.text, sizeof(a.text), "%s", id);
    return a;
}

struct ui_action ui_toggle_favourite(struct ui* u)
{
    if(u->tab == TAB_RECITERS)
        return toggle_fav_reciter(u);
    const char* id;
    int surah;
    /* A favourite whose recitation left the repositories can still go. */
    if(!ui_focused_track(u, &id, &surah) || (!ui_available(u, id, surah) && !data_is_favourite(u->data, id, surah)))
        return ui_act(UA_NONE, 0);
    char keep[QR_ID_MAX];
    snprintf(keep, sizeof(keep), "%s", id); /* the row may move with the list */
    data_toggle_favourite(u->data, keep, surah, (int64_t)time(NULL));
    ui_data_changed(u);
    struct ui_action a = ui_act(UA_FAVOURITES, 0);
    snprintf(a.text, sizeof(a.text), "%s:%d", keep, surah);
    return a;
}

/* The confirm button on a row. */
static struct ui_action confirm_row(struct ui* u)
{
    if(u->tab == TAB_RECITERS)
    {
        if(!u->nreciters)
            return ui_act(UA_NONE, 0);
        const struct recitation* r = &u->data->catalog.list[u->reciters[u->focus[TAB_RECITERS]]];
        snprintf(u->recitation, sizeof(u->recitation), "%s", r->id);
        u->tab = TAB_SURAHS;
        return ui_act(UA_RECITATION, 0);
    }
    const char* id;
    int surah;
    if(!ui_focused_track(u, &id, &surah) || !ui_available(u, id, surah))
        return ui_act(UA_NONE, 0);
    /* The focused track is the loaded one: ✕ pauses and resumes it, as □;
       while it opens, ✕ again changes nothing. */
    if(is_current(u, id, surah))
        return u->st.state == QR_STATE_OPENING ? ui_act(UA_NONE, 0) : ui_command(QR_CMD_TOGGLE_PAUSE, 0, NULL);
    return ui_act(UA_PLAY, 0);
}

/* The lists that have a search: the surahs (of a reciter chosen) and the
   reciters. */
int ui_searchable(const struct ui* u)
{
    return (u->tab == TAB_SURAHS && ui_chosen(u)) || u->tab == TAB_RECITERS;
}

/* The surahs the search of TAB_SURAHS finds: the one of its number, or
   those whose name, Arabic name or meaning holds it. */
static void find_surahs(struct ui* u)
{
    const char* q = u->query[TAB_SURAHS];
    int number = search_number(q);
    u->nfound = 0;
    for(int s = 1; s <= SURAH_COUNT; s++)
        if(number ? s == number
                  : search_in(surahs[s].name, q) || search_in(surahs[s].name_ar, q) || search_in(surahs[s].meaning, q))
            u->found[u->nfound++] = (uint8_t)s;
}

void ui_search(struct ui* u, const char* query)
{
    if(u->tab != TAB_SURAHS && u->tab != TAB_RECITERS)
        return;
    char folded[SEARCH_MAX * 2];
    search_fold(query, folded, sizeof(folded));
    snprintf(u->query[u->tab], sizeof(u->query[u->tab]), "%s", folded[0] ? query : "");
    if(u->tab == TAB_SURAHS)
        find_surahs(u);
    else
        ui_data_changed(u);
    u->focus[u->tab] = 0;
    u->top[u->tab] = 0;
}

struct ui_action ui_key(struct ui* u, enum ui_key key)
{
    int confirm = key == (u->enter_cross ? KEY_CROSS : KEY_CIRCLE);
    int back = key == (u->enter_cross ? KEY_CIRCLE : KEY_CROSS);
    int stick = key == KEY_RSTICK_UP ? -1 : key == KEY_RSTICK_DOWN ? 1 : 0;
    /* The left stick sideways is ←/→ wherever the lists do not show. */
    if((u->notice_open || u->options_open || u->menu_open || u->confirm || u->screen != UI_BROWSE) &&
       (key == KEY_LSTICK_LEFT || key == KEY_LSTICK_RIGHT))
        key = key == KEY_LSTICK_LEFT ? KEY_LEFT : KEY_RIGHT;
    if(u->notice_open)
        return notice_key(u, key, confirm);
    if(u->screen == UI_FAILED)
        return confirm ? ui_act(UA_RETRY, 0) : ui_act(UA_NONE, 0);
    if(u->screen != UI_BROWSE)
        return ui_act(UA_NONE, 0);
    if(u->options_open)
        return settings_key(u, key, confirm, back);
    if(u->confirm)
        return confirm_press(u, key, confirm, back);
    if(u->menu_open)
        return stick ? zoom(u, -stick) : menu_key(u, key, confirm, back);
    if(stick)
        return page(u, stick);
    /* The keys that act on the loaded track do nothing without one: their
       hints are not shown either (app/footer.c). The back button stops. */
    int loaded = ui_track_loaded(u);
    if(u->selecting)
    {
        /* Choosing rows: the confirm button checks one, the back button
           ends; △ and the search wait, and another list ends it. */
        if(back)
        {
            select_end(u);
            return ui_act(UA_REDRAW, 0);
        }
        if(confirm)
            return select_toggle(u);
        if(key == KEY_TRIANGLE || key == KEY_R3)
            return ui_act(UA_NONE, 0);
        if(key == KEY_L1 || key == KEY_R1)
            select_end(u);
    }
    if(back)
        return loaded ? ui_command(QR_CMD_STOP, 0, NULL) : ui_act(UA_NONE, 0);
    if(confirm)
        return confirm_row(u);
    switch(key)
    {
    case KEY_UP:
    case KEY_DOWN:
        return move(u, key == KEY_UP ? -1 : 1);
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_RSTICK_LEFT:
    case KEY_RSTICK_RIGHT:
        return volume_key(u, key == KEY_LEFT || key == KEY_RSTICK_LEFT ? -1 : 1);
    case KEY_L1:
    case KEY_R1:
        u->tab = (u->tab + (key == KEY_L1 ? TAB_COUNT - 1 : 1)) % TAB_COUNT;
        return ui_act(UA_REDRAW, 0);
    case KEY_SQUARE:
        return loaded ? ui_command(QR_CMD_TOGGLE_PAUSE, 0, NULL) : ui_act(UA_NONE, 0);
    case KEY_L2:
    case KEY_R2:
        return loaded ? ui_command(QR_CMD_SKIP, key == KEY_L2 ? -1 : 1, NULL) : ui_act(UA_NONE, 0);
    case KEY_LSTICK_LEFT:
    case KEY_LSTICK_RIGHT:
    {
        /* Held, the jump repeats: the service plays the scrub sound
           meanwhile rather than pieces of the recitation. */
        uint32_t command = u->held_ms ? QR_CMD_SCRUB : QR_CMD_SEEK;
        return loaded ? ui_command(command, 1000 * (key == KEY_LSTICK_LEFT ? -u->seek_back_s : u->seek_forward_s), NULL)
                      : ui_act(UA_NONE, 0);
    }
    case KEY_TRIANGLE:
        return ui_toggle_favourite(u);
    case KEY_OPTIONS:
        menu_open(u);
        return ui_act(UA_REDRAW, 0);
    case KEY_R3:
        /* The right stick pressed: the list's search, as the menu has it. */
        return ui_searchable(u) ? ui_act(UA_SEARCH, u->tab) : ui_act(UA_NONE, 0);
    default:
        return ui_act(UA_NONE, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Pieces                                                              */

static void fmt_time(char* out, size_t n, int64_t ms)
{
    int64_t s = ms < 0 ? 0 : ms / 1000;
    if(s >= 3600)
        snprintf(out, n, "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
    else
        snprintf(out, n, "%d:%02d", (int)(s / 60), (int)(s % 60));
}

/* bytes in megabytes ("12.3"), or in gigabytes ("1.25") when unit is
   a gigabyte or more, with the language's decimal point. */
static void fmt_amount(char* out, size_t n, uint64_t bytes, uint64_t unit)
{
    int giga = unit >= 1000000000ull;
    char num[32];
    snprintf(num, sizeof(num), giga ? "%.2f" : "%.1f", (double)bytes / (giga ? 1e9 : 1e6));
    const char* dot = strchr(num, '.');
    if(dot)
        snprintf(out, n, "%.*s%s%s", (int)(dot - num), num, T("unit.decimal_point"), dot + 1);
    else
        snprintf(out, n, "%s", num);
}

void ui_fmt_size(char* out, size_t n, uint64_t bytes)
{
    char num[40];
    fmt_amount(num, sizeof(num), bytes, bytes);
    snprintf(out, n, T(bytes >= 1000000000ull ? "unit.gigabytes" : "unit.megabytes"), num);
}

static void play_icon(struct canvas* c, float cx, float cy, float r, color_t col)
{
    float p[6] = {cx - r * 0.45f, cy - r * 0.6f, cx + r * 0.62f, cy, cx - r * 0.45f, cy + r * 0.6f};
    canvas_polygon(c, p, 3, col);
}

static void pause_icon(struct canvas* c, float cx, float cy, float r, color_t col)
{
    canvas_round_rect(c, cx - r * 0.5f, cy - r * 0.55f, r * 0.32f, r * 1.1f, r * 0.06f, col);
    canvas_round_rect(c, cx + r * 0.18f, cy - r * 0.55f, r * 0.32f, r * 1.1f, r * 0.06f, col);
}

static void stop_icon(struct canvas* c, float cx, float cy, float r, color_t col)
{
    canvas_round_rect(c, cx - r * 0.45f, cy - r * 0.45f, r * 0.9f, r * 0.9f, r * 0.1f, col);
}

/* An arc of radius r from angle a0 to a1 (radians, clockwise on screen),
   as short lines of thickness t. */
static void arc(struct canvas* c, float cx, float cy, float r, float a0, float a1, float t, color_t col)
{
    /* About one line per 10 degrees. */
    int steps = 2 + (int)(fabsf(a1 - a0) * 6.0f);
    float px = cx + r * cosf(a0), py = cy + r * sinf(a0);
    for(int i = 1; i <= steps; i++)
    {
        float a = a0 + (a1 - a0) * i / steps;
        float x = cx + r * cosf(a), y = cy + r * sinf(a);
        canvas_line(c, px, py, x, y, t, col);
        px = x;
        py = y;
    }
}

/* A loudspeaker of height s centred on (cx, cy). */
static void speaker_icon(struct canvas* c, float cx, float cy, float s, color_t col)
{
    canvas_round_rect(c, cx - s * 0.46f, cy - s * 0.16f, s * 0.24f, s * 0.32f, s * 0.04f, col);
    float cone[8] = {cx - s * 0.24f, cy - s * 0.16f, cx + s * 0.08f, cy - s * 0.44f,
                     cx + s * 0.08f, cy + s * 0.44f, cx - s * 0.24f, cy + s * 0.16f};
    canvas_polygon(c, cone, 4, col);
    arc(c, cx + s * 0.08f, cy, s * 0.34f, -0.9f, 0.9f, s * 0.08f, col);
}

/* A five-pointed star of radius r: a favourite. */
static void star_icon(struct canvas* c, float cx, float cy, float r, color_t col)
{
    for(int i = 0; i < 5; i++)
    {
        float a = -1.5708f + i * 1.25664f, b = a + 0.62832f, d = a - 0.62832f;
        float p[8] = {cx, cy, cx + r * 0.42f * cosf(d), cy + r * 0.42f * sinf(d), cx + r * cosf(a),
                      cy + r * sinf(a), cx + r * 0.42f * cosf(b), cy + r * 0.42f * sinf(b)};
        canvas_polygon(c, p, 4, col);
    }
}

/* An arrow down, of half-height r. */
static void arrow_down(struct canvas* c, float cx, float cy, float r, color_t col)
{
    canvas_line(c, cx, cy - r, cx, cy + r * 0.2f, r * 0.26f, col);
    ui_triangle(c, cx, cy + r * 0.15f, r * 0.55f, 2, col);
}

/* A ring of radius r and thickness t, its first `part` (0 to 1) drawn in
   col from the top, clockwise, the rest in C_TRACK: a progress. */
static void progress_ring(struct canvas* c, float cx, float cy, float r, float t, float part, color_t col)
{
    const float top = -1.5708f, turn = 6.2832f;
    part = part < 0 ? 0 : part > 1 ? 1 : part;
    if(part < 1)
        arc(c, cx, cy, r, top + turn * part, top + turn, t, C_TRACK);
    if(part > 0)
        arc(c, cx, cy, r, top, top + turn * part, t, col);
}

/* A file's state as the usual download mark: an arrow in a ring that
   fills while it downloads, in a full green disc once it is whole, red
   when it failed. */
static void download_mark(struct canvas* c, float cx, float cy, float r, const struct file_item* f)
{
    switch(f->state)
    {
    case FILE_WHOLE:
        canvas_circle(c, cx, cy, r, C_GOOD);
        arrow_down(c, cx, cy, r * 0.55f, C_BG_BOTTOM);
        return;
    case FILE_FAILED:
        progress_ring(c, cx, cy, r, r * 0.16f, 1, C_ERROR);
        arrow_down(c, cx, cy, r * 0.5f, C_ERROR);
        return;
    default:
        progress_ring(c, cx, cy, r, r * 0.16f, f->size > 0 ? (float)f->held / (float)f->size : 0, C_GOOD);
        arrow_down(c, cx, cy, r * 0.5f, f->state == FILE_ACTIVE ? C_TEXT : C_TEXT2);
        return;
    }
}

/* Three bars, the "now playing" mark of a list row. */
static void bars_icon(struct canvas* c, float x, float base, float h, color_t col)
{
    static const float k[3] = {0.55f, 1.0f, 0.75f};
    float w = h * 0.22f;
    for(int i = 0; i < 3; i++)
        canvas_round_rect(c, x + i * w * 1.6f, base - h * k[i], w, h * k[i], w * 0.3f, col);
}

/* Right-aligned at `right`, cut with an ellipsis past max_w. */
static void draw_right(struct canvas* c, int style, int px, int right, int y, int max_w, const char* text, color_t col)
{
    int w = font_width(style, px, text);
    if(w > max_w)
        w = max_w;
    font_draw_fit(c, style, px, right - w, y, max_w, text, col);
}

static void draw_centred(struct canvas* c, int style, int px, int y, const char* text, color_t col)
{
    int w = font_width(style, px, text);
    font_draw_fit(c, style, px, SAFE_X + (SAFE_W - (w < SAFE_W ? w : SAFE_W)) / 2, y, SAFE_W, text, col);
}

/* "Hafs, Murattal" of a recitation. */
static void reading_of(const struct recitation* r, char* out, size_t n)
{
    char a[CATALOG_WORD_MAX + 8], b[CATALOG_WORD_MAX + 8];
    snprintf(out, n, T("reciter.reading"), ui_word("riwaya", r->riwaya, a, sizeof(a)), ui_word("style", r->style, b, sizeof(b)));
}

/* ------------------------------------------------------------------ */
/* Header and tabs                                                     */

static const char* const kTabs[TAB_COUNT] = {"tab.surahs", "tab.reciters", "tab.favourites", "tab.downloads",
                                             "tab.recent"};

/* What the right of the tabs says about the list shown: what its search
   found, when it has one. */
static void list_info(const struct ui* u, char* out, size_t n)
{
    char a[64], b[64];
    if(u->selecting)
    {
        snprintf(out, n, TN("list.selected", u->npicks), u->npicks);
        return;
    }
    if((u->tab == TAB_SURAHS || u->tab == TAB_RECITERS) && u->query[u->tab][0])
    {
        int found = u->tab == TAB_SURAHS ? (int)u->nfound : (int)(u->nreciters - u->reciters_favs);
        snprintf(out, n, TN("list.search", found), u->query[u->tab], found);
        return;
    }
    switch(u->tab)
    {
    case TAB_SURAHS:
    {
        const struct recitation* r = ui_chosen(u);
        snprintf(out, n, "%s", r ? r->reciter : T("list.no_reciter"));
        return;
    }
    case TAB_RECITERS:
        snprintf(out, n, TN("list.reciters_count", u->nreciters - u->reciters_favs), u->nreciters - u->reciters_favs,
                 u->riwaya[0] ? ui_word("riwaya", u->riwaya, a, sizeof(a)) : T("list.all_readings"));
        return;
    case TAB_FAVOURITES:
    {
        /* Those shown, when only some are. */
        static const char* const kCount[FAV_FILTER_COUNT] = {"list.favourites_count", "list.favourites_downloaded",
                                                             "list.favourites_not_downloaded"};
        snprintf(out, n, TN(kCount[u->fav_filter], u->nfavs), u->nfavs, ui_order_label(u->data->fav_order));
        return;
    }
    case TAB_RECENT:
        snprintf(out, n, TN("list.recent_count", u->data->nrecent), u->data->nrecent);
        return;
    default:
        ui_fmt_size(b, sizeof(b), u->data->disk_bytes);
        snprintf(out, n, TN("list.downloads_count", u->data->nfiles), u->data->nfiles, b);
        return;
    }
}

static int header_bottom(const struct ui* u)
{
    return SAFE_Y + Z(u, 118);
}

static void draw_header(const struct ui* u, struct canvas* c)
{
    int base = SAFE_Y + Z(u, 42);
    int px = Z(u, 24);
    /* A theme may put the title and the tabs on a band of their own. */
    const struct theme* th = current_theme;
    color_t text = th->band ? th->band_text : C_TEXT, text2 = th->band ? th->band_text2 : C_TEXT2;
    if(th->band)
        canvas_rect(c, 0, 0, c->w, u->screen == UI_BROWSE ? header_bottom(u) : SAFE_Y + Z(u, 70), th->band_bg);
    font_draw(c, FONT_MEDIUM, Z(u, 46), SAFE_X, base, T("app.name"), text);
    if(u->screen != UI_BROWSE)
        return;
    const char* state = u->service_up ? T("app.service_running") : T("app.service_stopped");
    int w = font_width(FONT_REGULAR, px, state);
    int x = SAFE_X + SAFE_W - w;
    canvas_circle(c, x - Z(u, 18), base - Z(u, 8), Z(u, 7), u->service_up ? C_GOOD : C_ERROR);
    font_draw(c, FONT_REGULAR, px, x, base, state, text);
    /* The tabs, the shown one on a tinted pill, then what the list holds. */
    int ty = base + Z(u, 56), tx = SAFE_X;
    int tpx = Z(u, 26);
    for(int t = 0; t < TAB_COUNT; t++)
    {
        const char* label = T(kTabs[t]);
        int lw = font_width(FONT_MEDIUM, tpx, label);
        if(t == u->tab)
        {
            canvas_round_rect(c, tx - Z(u, 14), ty - Z(u, 30), lw + Z(u, 28), Z(u, 42), Z(u, 21),
                              th->band ? th->band_tint : C_FOCUS_TINT);
            canvas_round_frame(c, tx - Z(u, 14), ty - Z(u, 30), lw + Z(u, 28), Z(u, 42), Z(u, 21), Z(u, 2),
                               th->band ? th->band_text : C_FOCUS);
        }
        font_draw(c, FONT_MEDIUM, tpx, tx, ty, label, t == u->tab ? text : text2);
        tx += lw + Z(u, 44);
    }
    char info[256];
    list_info(u, info, sizeof(info));
    draw_right(c, FONT_REGULAR, px, SAFE_X + SAFE_W, ty, SAFE_X + SAFE_W - tx, info, text2);
}

/* ------------------------------------------------------------------ */
/* Rows                                                                */

/* The right of a row, from its right edge: a star in a column of its own,
   gold for a favourite and grey for the others, so that nothing moves
   when one becomes a favourite; then, on a surah's row, the Arabic name
   in a column as wide as the widest, and left of it the file's mark in a
   column too, its size or progress just before. */
#define STAR_COLUMN 40 /* at 30-pixel text */
#define MARK_COLUMN 26

static void row_star(const struct ui* u, struct canvas* c, int right, int base, int on)
{
    star_icon(c, right - Z(u, 12), base - Z(u, 9), Z(u, 13), on ? C_STAR : C_NEUTRAL);
}

/* The widest Arabic name of a surah at the text size in use. */
static int arabic_column(const struct ui* u)
{
    static int px = -1, lang = -1, width;
    if(px != u->text_px || lang != i18n_in_use())
    {
        px = u->text_px;
        lang = i18n_in_use();
        width = 0;
        for(int n = 1; n <= SURAH_COUNT; n++)
        {
            int w = font_width(FONT_MEDIUM, px, surahs[n].name_ar);
            width = w > width ? w : width;
        }
    }
    return width;
}

/* A track's file, ending at right: its mark, and before it its size, its
   progress or its failure. Returns the left of what it drew; right when
   the track has no file. */
static int draw_file_marks(const struct ui* u, struct canvas* c, const char* id, int surah, int right, int base)
{
    const struct file_item* f = data_file(u->data, id, surah);
    if(!f)
        return right;
    int px = Z(u, 24);
    char text[128] = "";
    color_t col = C_TEXT2;
    if(f->state == FILE_WHOLE)
        ui_fmt_size(text, sizeof(text), f->held);
    else if(f->state == FILE_FAILED)
    {
        snprintf(text, sizeof(text), "%s", T("state.failed"));
        col = C_ERROR;
    }
    else if(f->size > 0)
    {
        /* "42% · 4.7 / 11.0 MB": what came, of how much. */
        char held[40], size[48];
        fmt_amount(held, sizeof(held), f->held, (uint64_t)f->size);
        ui_fmt_size(size, sizeof(size), (uint64_t)f->size);
        snprintf(text, sizeof(text), T("state.progress"), (int)(f->held * 100 / (uint64_t)f->size), held, size);
    }
    else
        snprintf(text, sizeof(text), "%s", T("state.waiting"));
    download_mark(c, right - Z(u, MARK_COLUMN) / 2.0f, base - Z(u, 8), Z(u, 13), f);
    int x = right - Z(u, MARK_COLUMN) - Z(u, 12);
    int w = font_width(FONT_REGULAR, px, text);
    font_draw(c, FONT_REGULAR, px, x - w, base, text, col);
    return x - w;
}

/* The common frame of a row: its focus, and the playing mark; while rows
   are chosen, its box in place of that mark (picked 0 or 1, else -1). */
static void row_frame(const struct ui* u, struct canvas* c, int y, int h, int w, int focused, int current, int picked)
{
    if(focused)
    {
        canvas_round_rect(c, SAFE_X, y, w, h, Z(u, 14), C_FOCUS_TINT);
        canvas_round_frame(c, SAFE_X, y, w, h, Z(u, 14), Z(u, 3), C_FOCUS);
    }
    if(picked >= 0)
        ui_checkbox(u, c, SAFE_X + Z(u, 32), y + Z(u, 24), picked);
    else if(current)
    {
        int base1 = y + Z(u, 34);
        if(u->st.state == QR_STATE_PLAYING || u->st.state == QR_STATE_OPENING)
            bars_icon(c, SAFE_X + Z(u, 20), base1, Z(u, 24), C_ACCENT);
        else
            pause_icon(c, SAFE_X + Z(u, 32), base1 - Z(u, 10), Z(u, 16), C_ACCENT);
    }
}

/* A surah's row: "2. Al-Baqarah", its Arabic name on the right, then its
   meaning, its verses and where it was revealed, or what it is in. */
static void draw_surah_row(const struct ui* u, struct canvas* c, int n, const char* id, const char* below, int y,
                           int h, int w, int focused)
{
    const struct surah* s = &surahs[n];
    int current = is_current(u, id, n);
    row_frame(u, c, y, h, w, focused, current, u->selecting ? ui_picked(u, id, n) : -1);
    int base1 = y + Z(u, 34), base2 = y + Z(u, 64), right = SAFE_X + w - Z(u, 20);
    /* A surah the recitation lacks has no star, △ doing nothing there,
       unless it is a favourite already. */
    int fav = data_is_favourite(u->data, id, n);
    if(fav || ui_available(u, id, n))
        row_star(u, c, right, base1, fav);
    int ar_right = right - Z(u, STAR_COLUMN);
    int ar_w = font_width(FONT_MEDIUM, u->text_px, s->name_ar);
    font_draw(c, FONT_MEDIUM, u->text_px, ar_right - ar_w, base1, s->name_ar, current ? C_ACCENT : C_TEXT);
    int marks_right = ar_right - arabic_column(u) - Z(u, 20);
    int marks_left = draw_file_marks(u, c, id, n, marks_right, base1);
    char title[160];
    snprintf(title, sizeof(title), "%d. %s", n, s->name);
    int tx = SAFE_X + Z(u, 64);
    font_draw_fit(c, FONT_REGULAR, u->text_px, tx, base1, marks_left - Z(u, 20) - tx, title,
                  current ? C_ACCENT : C_TEXT);
    font_draw_fit(c, FONT_REGULAR, Z(u, 24), tx, base2, right - tx, below, C_TEXT2);
}

static void surah_details(const struct ui* u, int n, const char* id, char* out, size_t cap)
{
    const struct surah* s = &surahs[n];
    if(!ui_available(u, id, n))
    {
        snprintf(out, cap, "%s", T("surahs.missing"));
        return;
    }
    /* The meanings are in English: a language written right to left
       shows the Arabic name alone. */
    int at = i18n_langs[i18n_in_use()].rtl ? 0 : snprintf(out, cap, "%s · ", s->meaning);
    if(at < 0 || (size_t)at >= cap)
        at = 0;
    snprintf(out + at, cap - (size_t)at, T("surahs.details"), s->ayahs, T(s->medinan ? "surahs.medinan" : "surahs.meccan"));
}

static void draw_reciter_row(const struct ui* u, struct canvas* c, size_t i, int y, int h, int w, int focused)
{
    const struct recitation* r = &u->data->catalog.list[u->reciters[i]];
    int mine = !strcmp(r->id, u->recitation);
    row_frame(u, c, y, h, w, focused, ui_track_loaded(u) && !strcmp(u->st.recitation, r->id),
              u->selecting ? ui_picked(u, r->id, 0) : -1);
    int base1 = y + Z(u, 34), base2 = y + Z(u, 64), right = SAFE_X + w - Z(u, 20);
    int tx = SAFE_X + Z(u, 64);
    /* Its star on the right, as a surah has. */
    row_star(u, c, right, base1, data_is_fav_reciter(u->data, r->id));
    right -= Z(u, STAR_COLUMN);
    int ar_w = r->reciter_ar[0] ? font_width(FONT_REGULAR, u->text_px, r->reciter_ar) : 0;
    if(ar_w)
        font_draw(c, FONT_REGULAR, u->text_px, right - ar_w, base1, r->reciter_ar, C_TEXT2);
    font_draw_fit(c, FONT_REGULAR, u->text_px, tx, base1, right - ar_w - Z(u, 24) - tx, r->reciter,
                  mine ? C_ACCENT : C_TEXT);
    char reading[96], surahs[48], line[256];
    reading_of(r, reading, sizeof(reading));
    int count = recitation_count(r);
    snprintf(surahs, sizeof(surahs), TN("reciter.surahs", count), count);
    int at = snprintf(line, sizeof(line), "%s · %s", reading, surahs);
    /* The sources only when there are several: a recitation with mirrors
       goes on when one of them fails. */
    if(r->mirrors > 1 && at > 0 && (size_t)at < sizeof(line))
    {
        char sources[48];
        snprintf(sources, sizeof(sources), T("reciter.sources"), (int)r->mirrors);
        snprintf(line + at, sizeof(line) - (size_t)at, " · %s", sources);
    }
    font_draw_fit(c, FONT_REGULAR, Z(u, 24), tx, base2, right - tx, line, C_TEXT2);
}

static void draw_row(const struct ui* u, struct canvas* c, size_t i, int y, int h, int w)
{
    int focused = i == u->focus[u->tab];
    if(u->tab == TAB_RECITERS)
    {
        draw_reciter_row(u, c, i, y, h, w, focused);
        return;
    }
    const char* id;
    int surah;
    if(!ui_row_track(u, u->tab, i, &id, &surah))
        return;
    char below[256];
    if(u->tab == TAB_SURAHS)
        surah_details(u, surah, id, below, sizeof(below));
    else
    {
        long r = data_recitation(u->data, id);
        int at = 0;
        if(r >= 0)
        {
            char reading[96];
            reading_of(&u->data->catalog.list[r], reading, sizeof(reading));
            at = snprintf(below, sizeof(below), "%s \xc2\xb7 %s", u->data->catalog.list[r].reciter, reading);
        }
        else
            at = snprintf(below, sizeof(below), "%s", T("reciter.unknown"));
        /* A track played lately says where it goes on from, while the
           tracks go on where they were left. */
        const struct recent* rc = u->tab == TAB_RECENT ? &u->data->recent[i] : NULL;
        if(rc && rc->ms > 0 && (!u->have_status || u->st.resume) && !is_current(u, id, surah) && at > 0 &&
           (size_t)at < sizeof(below))
        {
            char t[32], place[64];
            fmt_time(t, sizeof(t), rc->ms);
            snprintf(place, sizeof(place), T("recent.resume_at"), t);
            snprintf(below + at, sizeof(below) - (size_t)at, " \xc2\xb7 %s", place);
        }
    }
    draw_surah_row(u, c, surah, id, below, y, h, w, focused);
}

/* A list in two parts: the favourite reciters, then every reciter, with a
   caption over the first part; the tracks played last, the latest ones
   first. Between them a gap, a line in its middle so that it reads as a
   break while the list scrolls; heights at 30-pixel text. */
#define SECTION_CAPTION 46
#define SECTION_GAP     48
#define ROW_SPACE       6 /* under every row, before the next */

/* The rows of the first part of the list shown, 0 for a list of one. */
static size_t first_part(const struct ui* u)
{
    if(u->tab == TAB_RECITERS)
        return u->reciters_favs;
    if(u->tab == TAB_RECENT && u->data->nrecent > UI_RECENT_FIRST)
        return UI_RECENT_FIRST;
    return 0;
}

/* The first part has a caption: the favourite reciters. */
static int part_caption(const struct ui* u)
{
    return u->tab == TAB_RECITERS && first_part(u);
}

/* The rows of the list shown that fit in height from row first, the
   sections taking their room. */
static size_t rows_fitting(const struct ui* u, size_t first, int height)
{
    size_t n = ui_row_count(u, u->tab), favs = first_part(u), rows = 0;
    int caption = part_caption(u), used = 0;
    for(size_t i = first; i < n; i++)
    {
        int h = Z(u, 80) + (caption && i == 0 ? Z(u, SECTION_CAPTION) : 0) +
                (favs && i == favs && i > first ? Z(u, SECTION_GAP) : 0);
        if(used + h > height)
            break;
        used += h;
        rows++;
    }
    return rows ? rows : 1;
}

static void draw_section_caption(const struct ui* u, struct canvas* c, int y, int w)
{
    int px = Z(u, 24), base = y + Z(u, 32), x = SAFE_X + Z(u, 20);
    star_icon(c, x + Z(u, 10), base - Z(u, 8), Z(u, 11), C_STAR);
    x += Z(u, 32);
    x += font_draw(c, FONT_MEDIUM, px, x, base, T("tab.favourites"), C_TEXT2);
    canvas_rect(c, x + Z(u, 16), base - Z(u, 8), SAFE_X + w - Z(u, 20) - (x + Z(u, 16)), Z(u, 2) > 1 ? Z(u, 2) : 1,
                C_BUFFER);
}

static void draw_list(struct ui* u, struct canvas* c, int top, int bottom)
{
    int row_h = Z(u, 80), height = bottom - top;
    size_t n = ui_row_count(u, u->tab), *first = &u->top[u->tab], focus = u->focus[u->tab];
    size_t favs = first_part(u);
    int caption = part_caption(u);
    if(focus < *first)
        *first = focus;
    while(focus >= *first + rows_fitting(u, *first, height))
        (*first)++;
    /* No room left empty under the last row. */
    while(*first > 0 && rows_fitting(u, *first - 1, height) >= n - (*first - 1))
        (*first)--;
    size_t shown = rows_fitting(u, *first, height);
    if(shown > n - *first)
        shown = n - *first;
    u->page_rows = (int)shown;
    int scroll = *first > 0 || *first + shown < n;
    int w = SAFE_W - (scroll ? Z(u, 28) : 0);
    int y = top;
    for(size_t i = *first; i < *first + shown; i++)
    {
        if(caption && i == 0)
        {
            draw_section_caption(u, c, y, w);
            y += Z(u, SECTION_CAPTION);
        }
        if(favs && i == favs && i > *first)
        {
            /* The first part ends: every reciter, or the tracks played
               before, below. */
            /* Centred between the row above, which leaves ROW_SPACE under
               it, and the row below. */
            int t = Z(u, 2) > 1 ? Z(u, 2) : 1;
            canvas_rect(c, SAFE_X + Z(u, 20), y + Z(u, SECTION_GAP - ROW_SPACE) / 2 - t / 2, w - Z(u, 40), t,
                        C_BUFFER);
            y += Z(u, SECTION_GAP);
        }
        draw_row(u, c, i, y, row_h - Z(u, 6), w);
        y += row_h;
    }
    if(scroll)
    {
        int sx = SAFE_X + SAFE_W - Z(u, 8);
        int sh = y - top - Z(u, 6);
        canvas_round_rect(c, sx, top, Z(u, 8), sh, Z(u, 4), C_TRACK);
        int th = sh * (int)shown / (int)n;
        if(th < Z(u, 40))
            th = Z(u, 40);
        size_t room = n > shown ? n - shown : 1;
        int ty = top + (int)((int64_t)(sh - th) * (int64_t)*first / (int64_t)room);
        canvas_round_rect(c, sx, ty, Z(u, 8), th, Z(u, 4), C_TEXT2);
    }
}

/* A list without rows says how to fill it. */
static void draw_empty(const struct ui* u, struct canvas* c, int top, int bottom)
{
    /* The surahs are always there: their tab has no empty state. */
    static const char* const kTitle[TAB_COUNT] = {NULL, "empty.reciters", "empty.favourites", "empty.downloads",
                                                  "empty.recent"};
    static const char* const kLine[TAB_COUNT] = {NULL, "empty.reciters_how", "empty.favourites_how",
                                                 "empty.downloads_how", "empty.recent_how"};
    int cy = (top + bottom) / 2;
    if(u->tab == TAB_FAVOURITES && u->data->nfav && u->fav_filter != FAV_SHOW_ALL)
    {
        /* Favourites there, none of those shown. */
        draw_centred(c, FONT_MEDIUM, Z(u, 36), cy,
                     T(u->fav_filter == FAV_SHOW_DOWNLOADED ? "empty.favourites_downloaded"
                                                            : "empty.favourites_not_downloaded"),
                     C_TEXT);
        draw_centred(c, FONT_REGULAR, Z(u, 26), cy + Z(u, 48), T("empty.filter_how"), C_TEXT2);
        return;
    }
    if((u->tab == TAB_SURAHS || u->tab == TAB_RECITERS) && u->query[u->tab][0])
    {
        char line[160];
        snprintf(line, sizeof(line), T("empty.search"), u->query[u->tab]);
        draw_centred(c, FONT_MEDIUM, Z(u, 36), cy, line, C_TEXT);
        return;
    }
    if(!kTitle[u->tab])
        return;
    draw_centred(c, FONT_MEDIUM, Z(u, 36), cy, T(kTitle[u->tab]), C_TEXT);
    draw_centred(c, FONT_REGULAR, Z(u, 26), cy + Z(u, 48), T(kLine[u->tab]), C_TEXT2);
}

/* ------------------------------------------------------------------ */
/* The card                                                            */

/* The message describing the status error; 0 if none. */
static int status_message(const struct qr_status* st, char* out, size_t n)
{
    switch(st->error_site)
    {
    case QR_ERR_OPEN:
        snprintf(out, n, T("error.open"), (int)st->error);
        return 1;
    case QR_ERR_FORMAT:
        snprintf(out, n, "%s", T("error.format"));
        return 1;
    case QR_ERR_READ:
        snprintf(out, n, T("error.read"), (int)st->error);
        return 1;
    case QR_ERR_DECODER:
        snprintf(out, n, T("error.decoder"), (unsigned)st->error);
        return 1;
    case QR_ERR_AUDIO_OUT:
        snprintf(out, n, T("error.audio_out"), (unsigned)st->error);
        return 1;
    case QR_ERR_NETWORK:
        snprintf(out, n, "%s", T("error.network"));
        return 1;
    case QR_ERR_UNKNOWN:
        snprintf(out, n, "%s", T("error.unknown"));
        return 1;
    default:
        return 0;
    }
}

/* The card's right column: the volume, its level and bar, and the repeat
   mode below. */
static void draw_levels(const struct ui* u, struct canvas* c, int top, int right, int col_w)
{
    int rpx = Z(u, 24);
    int bar_w = Z(u, 120);
    char volume[64];
    snprintf(volume, sizeof(volume), T("card.volume"), ui_volume(u));
    int text_x = right - bar_w - Z(u, 16) - font_width(FONT_REGULAR, rpx, volume);
    int y = top + Z(u, 44);
    speaker_icon(c, text_x - Z(u, 22), y - rpx * 0.35f, Z(u, 26), C_TEXT2);
    font_draw(c, FONT_REGULAR, rpx, text_x, y, volume, C_TEXT);
    canvas_round_rect(c, right - bar_w, y - Z(u, 12), bar_w, Z(u, 8), Z(u, 4), C_TRACK);
    canvas_round_rect(c, right - bar_w, y - Z(u, 12), bar_w * ui_volume(u) / 100, Z(u, 8), Z(u, 4), C_ACCENT);
    static const char* const kRepeat[] = {"card.repeat_off", "card.repeat_track", "card.repeat_queue"};
    const char* repeat = T(kRepeat[u->have_status && u->st.repeat < 3 ? u->st.repeat : 0]);
    draw_right(c, FONT_REGULAR, rpx, right, y + Z(u, 34), col_w, repeat, C_TEXT2);
    if(u->have_status && u->st.queue_length > 1 && u->st.queue_index >= 0)
    {
        char place[64];
        snprintf(place, sizeof(place), T("card.place"), u->st.queue_index + 1, u->st.queue_length);
        draw_right(c, FONT_REGULAR, rpx, right, y + Z(u, 68), col_w, place, C_TEXT2);
    }
}

/* The progress bar over [left, right], the times under it and, between
   them, the error or the wait for the network. */
static void draw_progress(const struct ui* u, struct canvas* c, int top, int left, int right, int has_track)
{
    const struct qr_status* st = &u->st;
    int rpx = Z(u, 24);
    int bw = right - left, by = top + Z(u, 132);
    canvas_round_rect(c, left, by, bw, Z(u, 8), Z(u, 4), C_TRACK);
    /* The parts of the file loaded, lighter, as players show a stream. */
    for(int i = 0; has_track && i < 64;)
    {
        int j = i;
        while(j < 64 && (st->buffered >> j & 1))
            j++;
        if(j > i)
            canvas_round_rect(c, left + bw * i / 64, by, bw * (j - i) / 64, Z(u, 8), Z(u, 4), C_BUFFER);
        i = j + 1;
    }
    int64_t pos = has_track ? st->position_ms : 0, dur = has_track ? st->duration_ms : 0;
    if(dur > 0)
    {
        int fill = (int)((int64_t)bw * (pos > dur ? dur : pos) / dur);
        canvas_round_rect(c, left, by, fill, Z(u, 8), Z(u, 4), C_ACCENT);
        canvas_circle(c, left + fill, by + Z(u, 4), Z(u, 9), C_TEXT);
    }
    int ty = top + Z(u, 176);
    char t1[32], t2[32];
    fmt_time(t1, sizeof(t1), pos);
    font_draw(c, FONT_REGULAR, rpx, left, ty, t1, C_TEXT2);
    if(dur > 0)
    {
        fmt_time(t2, sizeof(t2), dur);
        font_draw(c, FONT_REGULAR, rpx, right - font_width(FONT_REGULAR, rpx, t2), ty, t2, C_TEXT2);
    }
    char line[256];
    int message = u->have_status && status_message(st, line, sizeof(line));
    if(!message && has_track && st->waiting)
    {
        snprintf(line, sizeof(line), "%s", T("card.waiting"));
        message = 2;
    }
    if(message)
    {
        int mw = font_width(FONT_REGULAR, rpx, line);
        int room = bw - Z(u, 300);
        int mx = left + (bw - (mw < room ? mw : room)) / 2;
        font_draw_fit(c, FONT_REGULAR, rpx, mx, ty, room, line, message == 1 ? C_ERROR : C_TEXT2);
    }
}

static void draw_now_playing(const struct ui* u, struct canvas* c, int top, int h)
{
    canvas_round_rect(c, SAFE_X, top, SAFE_W, h, Z(u, 18), C_CARD);
    const struct qr_status* st = &u->st;
    int surah = u->have_status ? (int)st->surah : 0;
    /* A track that stopped on an error stays named, next to its error. */
    int failed = surah && st->state == QR_STATE_STOPPED && st->error_site != QR_ERR_NONE;
    int has_track = surah >= 1 && surah <= SURAH_COUNT && (st->state != QR_STATE_STOPPED || failed);
    float icx = SAFE_X + Z(u, 64), icy = top + Z(u, 70), ir = Z(u, 36);
    int playing = has_track && (st->state == QR_STATE_PLAYING || st->state == QR_STATE_OPENING);
    canvas_circle(c, icx, icy, ir, playing ? C_ACCENT : C_NEUTRAL);
    /* As players do, the button shows what □ would do. */
    if(!has_track || failed)
        stop_icon(c, icx, icy, ir * 0.7f, C_ON_ACCENT);
    else if(playing)
        pause_icon(c, icx, icy, ir * 0.8f, C_ON_ACCENT);
    else
        play_icon(c, icx + ir * 0.06f, icy, ir * 0.8f, C_ON_ACCENT);
    /* A download under way of the track: its progress around the button. */
    const struct file_item* f = has_track ? data_file(u->data, st->recitation, surah) : NULL;
    if(f && (f->state == FILE_ACTIVE || f->state == FILE_WAITING))
        progress_ring(c, icx, icy, ir + Z(u, 7), Z(u, 5), f->size > 0 ? (float)f->held / (float)f->size : 0, C_GOOD);

    int right = SAFE_X + SAFE_W - Z(u, 32);
    int col_w = Z(u, 430);
    draw_levels(u, c, top, right, col_w);

    int tx = SAFE_X + Z(u, 128);
    int tw = right - col_w - Z(u, 24) - tx;
    if(has_track)
    {
        char title[200], sub[200];
        snprintf(title, sizeof(title), "%d. %s  %s", surah, surahs[surah].name, surahs[surah].name_ar);
        long r = data_recitation(u->data, st->recitation);
        snprintf(sub, sizeof(sub), "%s", r >= 0 ? u->data->catalog.list[r].reciter : st->recitation);
        font_draw_fit(c, FONT_MEDIUM, Z(u, 32), tx, top + Z(u, 58), tw, title, C_TEXT);
        font_draw_fit(c, FONT_REGULAR, Z(u, 24), tx, top + Z(u, 94), tw,
                      failed                               ? T("card.stopped")
                      : st->state == QR_STATE_PAUSED  ? T("card.paused")
                      : st->state == QR_STATE_OPENING ? T("card.opening")
                                                      : sub,
                      C_TEXT2);
    }
    else
    {
        font_draw_fit(c, FONT_MEDIUM, Z(u, 32), tx, top + Z(u, 58), tw, T("card.nothing"), C_TEXT);
        font_draw_fit(c, FONT_REGULAR, Z(u, 24), tx, top + Z(u, 94), tw, T("card.pick"), C_TEXT2);
    }
    draw_progress(u, c, top, tx, right, has_track);
}

/* ------------------------------------------------------------------ */
/* Screens                                                             */

/* The app's icon (tools/make_icon.py). */
static void draw_logo(const struct ui* u, struct canvas* c, float cx, float cy)
{
    float r = Z(u, 64);
    canvas_ring(c, cx, cy, r * 1.3f, r * 0.048f, (C_ACCENT & 0x00ffffffu) | 0x46000000u);
    canvas_circle(c, cx, cy, r, C_ACCENT);
    play_icon(c, cx + r * 0.08f, cy, r * 0.78f, C_ON_ACCENT);
}

static void draw_starting(const struct ui* u, struct canvas* c)
{
    int cy = SAFE_Y + SAFE_H / 2;
    draw_logo(u, c, SAFE_X + SAFE_W / 2, cy - Z(u, 120));
    draw_centred(c, FONT_MEDIUM, Z(u, 52), cy + Z(u, 30), T("app.name"), C_TEXT);
    draw_centred(c, FONT_REGULAR, Z(u, 28), cy + Z(u, 80), u->message, C_TEXT2);
}

static void draw_failed(const struct ui* u, struct canvas* c, int footer_top)
{
    int cy = (SAFE_Y + footer_top) / 2;
    float r = Z(u, 48);
    float cx = SAFE_X + SAFE_W / 2;
    canvas_circle(c, cx, cy - Z(u, 100), r, C_ERROR);
    canvas_round_rect(c, cx - r * 0.09f, cy - Z(u, 100) - r * 0.55f, r * 0.18f, r * 0.7f, r * 0.09f, C_TEXT);
    canvas_circle(c, cx, cy - Z(u, 100) + r * 0.45f, r * 0.11f, C_TEXT);
    draw_centred(c, FONT_MEDIUM, Z(u, 38), cy + Z(u, 10), u->message, C_TEXT);
    draw_centred(c, FONT_REGULAR, Z(u, 26), cy + Z(u, 58), u->detail, C_TEXT2);
}

void ui_draw(struct ui* u, struct canvas* c)
{
    canvas_gradient(c, C_BG_TOP, C_BG_BOTTOM);
    if(u->notice_open)
    {
        notice_draw(u, c, footer_draw(u, c));
        return;
    }
    if(u->screen == UI_STARTING)
    {
        draw_starting(u, c);
        return;
    }
    draw_header(u, c);
    int footer_top = footer_draw(u, c);
    if(u->screen == UI_FAILED)
    {
        draw_failed(u, c, footer_top);
        return;
    }
    /* The card keeps a clear gap above the hints. */
    int card_h = Z(u, 200);
    int card_top = footer_top - Z(u, 40) - card_h;
    int list_top = header_bottom(u) + Z(u, 12);
    int list_bottom = card_top - Z(u, 18);
    if(!ui_row_count(u, u->tab))
        draw_empty(u, c, list_top, list_bottom);
    else
        draw_list(u, c, list_top, list_bottom);
    draw_now_playing(u, c, card_top, card_h);
    if(u->options_open)
    {
        settings_draw(u, c, footer_top - Z(u, 16));
        footer_draw(u, c);
    }
    else if(u->menu_open)
    {
        menu_draw(u, c, footer_top - Z(u, 16));
        footer_draw(u, c);
    }
    else if(u->confirm)
    {
        confirm_draw(u, c, footer_top - Z(u, 16));
        footer_draw(u, c);
    }
}
