#include <stdio.h>

#include "font.h"
#include "i18n.h"
#include "ui_parts.h"

/* The settings panel of app/ui.c (OPTIONS, then Settings): its tabs and
   rows, what their keys do, and how it is drawn over the dimmed screen. */

/* The tabs, L1/R1 going from one to the next: the app's look, the
   playback (the service keeps those settings, for the app and the remote
   control page alike), the service itself. */
enum settings_tab
{
    STAB_GENERAL,
    STAB_PLAYBACK,
    STAB_SERVICE,
    STAB_COUNT
};

static const char* const kTabLabels[STAB_COUNT] = {"settings.tab_general", "settings.tab_playback",
                                                   "settings.tab_service"};

/* The rows, in the order shown, tab by tab: the language first, the
   easiest to find. */
enum option
{
    OPT_LANG,
    OPT_THEME,
    OPT_RESUME,
    OPT_REPEAT,
    OPT_SEEK_BACK,
    OPT_SEEK_FORWARD,
    OPT_VOLUME_STEP,
    OPT_SCRUB_SOUND,
    OPT_REPOSITORIES,
    OPT_WEB,
    OPT_WEB_ADVANCED, /* shown while the remote control page runs */
    OPT_STOP,
    OPT_COUNT
};

/* What ←/→ and the confirm button do on a row. */
enum option_kind
{
    ROW_VALUE,  /* ←/→ go through values; confirming closes the panel */
    ROW_SWITCH, /* on or off: confirming turns it over, ← off, → on */
    ROW_ACTION  /* confirming acts */
};

/* By enum option: the label, the help line (NULL for the remote control's,
   which says the page's address: option_help), the kind, the tab. */
static const struct
{
    const char* label;
    const char* help;
    enum option_kind kind;
    enum settings_tab tab;
} kOptions[OPT_COUNT] = {
    [OPT_LANG] = {"settings.language", "settings.language_help", ROW_VALUE, STAB_GENERAL},
    [OPT_THEME] = {"settings.theme", "settings.theme_help", ROW_VALUE, STAB_GENERAL},
    [OPT_RESUME] = {"settings.resume", "settings.resume_help", ROW_SWITCH, STAB_PLAYBACK},
    [OPT_REPEAT] = {"settings.repeat", "settings.repeat_help", ROW_VALUE, STAB_PLAYBACK},
    [OPT_SEEK_BACK] = {"settings.seek_back", "settings.seek_back_help", ROW_VALUE, STAB_PLAYBACK},
    [OPT_SEEK_FORWARD] = {"settings.seek_forward", "settings.seek_forward_help", ROW_VALUE, STAB_PLAYBACK},
    [OPT_VOLUME_STEP] = {"settings.volume_step", "settings.volume_step_help", ROW_VALUE, STAB_PLAYBACK},
    [OPT_SCRUB_SOUND] = {"settings.scrub_sound", "settings.scrub_sound_help", ROW_VALUE, STAB_PLAYBACK},
    [OPT_REPOSITORIES] = {"settings.repositories", "settings.repositories_help", ROW_ACTION, STAB_SERVICE},
    [OPT_WEB] = {"settings.web", NULL, ROW_SWITCH, STAB_SERVICE},
    [OPT_WEB_ADVANCED] = {"settings.web_advanced", "settings.web_advanced_help", ROW_SWITCH, STAB_SERVICE},
    [OPT_STOP] = {"settings.stop", "settings.stop_help", ROW_ACTION, STAB_SERVICE},
};

/* By enum qr_scrub_sound. */
static const char* const kScrubSounds[QR_SCRUB_COUNT] = {"settings.scrub_silence", "settings.scrub_stream",
                                                         "settings.scrub_wind", "settings.scrub_waves"};

/* Shown for a value or a switch the service has not told yet. */
#define NO_VALUE "\xe2\x80\x94"

/* ←/→ on a jump: a second at a time. Held, the step grows: 5 s after
   SEEK_FASTER_MS, 10 s after SEEK_FASTEST_MS, the value landing on
   multiples of the step. */
#define SEEK_FASTER_MS  1500
#define SEEK_FASTEST_MS 4000

/* The switches: the service holds them, and says their state in its
   status; each is turned over by a command. */
static const struct
{
    int row;
    uint32_t command;
} kSwitches[] = {
    {OPT_RESUME, QR_CMD_RESUME},
    {OPT_WEB, QR_CMD_WEB},
    {OPT_WEB_ADVANCED, QR_CMD_WEB_ADVANCED},
};

/* A switch's state; -1 before the service has told it. */
static int toggle_state(const struct ui* u, int row)
{
    if(!u->have_status)
        return -1;
    switch(row)
    {
    case OPT_RESUME:
        return u->st.resume != 0;
    case OPT_WEB:
        return u->st.web_port != 0;
    default:
        return u->st.web_advanced != 0;
    }
}

static struct ui_action set_toggle(struct ui* u, int row, int on)
{
    int now = toggle_state(u, row);
    if(now < 0 || now == on)
        return ui_act(UA_NONE, 0);
    for(size_t i = 0; i < sizeof(kSwitches) / sizeof(kSwitches[0]); i++)
        if(kSwitches[i].row == row)
            return ui_command(kSwitches[i].command, on, NULL);
    return ui_act(UA_NONE, 0);
}

/* A row shown now: those of the tab shown, the page's lists only while
   the page runs, rather than greyed out. */
static int row_shown(const struct ui* u, int row)
{
    return (int)kOptions[row].tab == u->options_tab && (row != OPT_WEB_ADVANCED || toggle_state(u, OPT_WEB) == 1);
}

/* The settings shown, in order, into rows. Their count. */
static int option_rows(const struct ui* u, int rows[OPT_COUNT])
{
    int n = 0;
    for(int row = 0; row < OPT_COUNT; row++)
        if(row_shown(u, row))
            rows[n++] = row;
    return n;
}

/* The rows shown changed, the page's row coming or going with the page:
   the focus stays on its row, or on the page's switch when its own row
   went (rather than on the row below it, which stops the service). */
static void keep_focus(struct ui* u, int n)
{
    int web = -1, rows[OPT_COUNT];
    option_rows(u, rows);
    for(int i = 0; i < n; i++)
        if(rows[i] == OPT_WEB)
            web = i;
    if(web >= 0 && u->options_shown && n != u->options_shown && u->options_focus > web)
        u->options_focus += n - u->options_shown;
    if(u->options_focus >= n)
        u->options_focus = n - 1;
    if(u->options_focus < 0)
        u->options_focus = 0;
    u->options_shown = n;
}

/* The row options_focus (a place among the rows shown) designates. */
static int focused_row(const struct ui* u)
{
    int rows[OPT_COUNT];
    int n = option_rows(u, rows);
    return rows[u->options_focus < n ? u->options_focus : n - 1];
}

/* ←/→ on the language: the system's, then each language in turn. */
static struct ui_action language_step(struct ui* u, int step)
{
    int count = (int)i18n_lang_count + 1;
    int next = (u->lang_choice + 1 + step + count) % count - 1;
    ui_set_language(u, next, u->lang_system);
    return ui_act(UA_LANGUAGE, next);
}

/* ←/→ on a volume step: one percent a press; held, it repeats. The
   service keeps it: the value shows at once, its status confirms it. */
static struct ui_action volume_step_change(struct ui* u, int step)
{
    int next = u->volume_step + step;
    if(!u->have_status || next < QR_VOLUME_STEP_MIN || next > QR_VOLUME_STEP_MAX)
        return ui_act(UA_NONE, 0);
    u->volume_step = next;
    return ui_command(QR_CMD_VOLUME_STEP, next, NULL);
}

static struct ui_action seek_step_change(struct ui* u, int* setting, int dir)
{
    int step = u->held_ms >= SEEK_FASTEST_MS ? 10 : u->held_ms >= SEEK_FASTER_MS ? 5 : 1;
    int next = dir > 0 ? (*setting / step + 1) * step : (*setting - 1) / step * step;
    if(next < QR_SEEK_STEP_MIN)
        next = QR_SEEK_STEP_MIN;
    if(next > QR_SEEK_STEP_MAX)
        next = QR_SEEK_STEP_MAX;
    if(!u->have_status || next == *setting)
        return ui_act(UA_NONE, 0);
    *setting = next;
    return ui_command(QR_CMD_SEEK_STEPS, (int32_t)((uint32_t)u->seek_back_s | (uint32_t)u->seek_forward_s << 16),
                      NULL);
}

/* ←/→ (step -1 or 1) on a value row. */
static struct ui_action value_change(struct ui* u, int row, int step)
{
    switch(row)
    {
    case OPT_LANG:
        return language_step(u, step);
    case OPT_THEME:
    {
        int next = (theme_in_use() + step + THEME_COUNT) % THEME_COUNT;
        theme_use(next);
        return ui_act(UA_THEME, next);
    }
    case OPT_REPEAT:
        if(!u->have_status)
            return ui_act(UA_NONE, 0);
        return ui_command(QR_CMD_REPEAT, (int32_t)((u->st.repeat + 3 + step) % 3), NULL);
    case OPT_SEEK_BACK:
        return seek_step_change(u, &u->seek_back_s, step);
    case OPT_SEEK_FORWARD:
        return seek_step_change(u, &u->seek_forward_s, step);
    case OPT_SCRUB_SOUND:
        if(!u->have_status)
            return ui_act(UA_NONE, 0);
        return ui_command(QR_CMD_SCRUB_SOUND, (int32_t)((u->st.scrub_sound + QR_SCRUB_COUNT + step) % QR_SCRUB_COUNT),
                          NULL);
    default:
        return volume_step_change(u, step);
    }
}

/* A value applies as soon as ←/→ change it, as in the system's settings:
   validating a value row closes the settings, like going back. */
struct ui_action settings_key(struct ui* u, enum ui_key key, int confirm, int back)
{
    int rows[OPT_COUNT];
    int n = option_rows(u, rows);
    keep_focus(u, n);
    int row = focused_row(u);
    enum option_kind kind = kOptions[row].kind;
    if(back || key == KEY_OPTIONS || (confirm && kind == ROW_VALUE))
    {
        u->options_open = 0;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_L1 || key == KEY_R1)
    {
        u->options_tab = (u->options_tab + (key == KEY_L1 ? STAB_COUNT - 1 : 1)) % STAB_COUNT;
        u->options_focus = u->options_top = u->options_shown = 0;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_UP && u->options_focus > 0)
    {
        u->options_focus--;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_DOWN && u->options_focus < n - 1)
    {
        u->options_focus++;
        return ui_act(UA_REDRAW, 0);
    }
    int step = key == KEY_LEFT ? -1 : key == KEY_RIGHT ? 1 : 0;
    if(kind == ROW_SWITCH && (confirm || step))
        return set_toggle(u, row, confirm ? toggle_state(u, row) == 0 : step > 0);
    if(kind == ROW_VALUE && step)
        return value_change(u, row, step);
    if(kind == ROW_ACTION && confirm)
    {
        u->options_open = 0;
        /* Every repository fetched again now. */
        if(row == OPT_REPOSITORIES)
            return ui_command(QR_CMD_REPOSITORIES, 1, NULL);
        return ui_act(UA_STOP_SERVICE, 0);
    }
    return ui_act(UA_NONE, 0);
}

int settings_value_row(const struct ui* u)
{
    return kOptions[focused_row(u)].kind == ROW_VALUE;
}

int settings_toggle_row(const struct ui* u)
{
    return kOptions[focused_row(u)].kind == ROW_SWITCH;
}

/* The help line under a setting: the repositories' says how many
   recitations they give, the remote control's the address to open once
   the page runs. */
static const char* option_help(const struct ui* u, int row, char* buf, size_t n)
{
    if(row == OPT_REPOSITORIES)
    {
        snprintf(buf, n, TN(kOptions[row].help, u->data->catalog.count), u->data->catalog.count);
        return buf;
    }
    if(row != OPT_WEB)
        return T(kOptions[row].help);
    if(!u->have_status || !u->st.web_port)
        return T("settings.web_help_off");
    snprintf(buf, n, T("settings.web_help_on"), u->address[0] ? u->address : T("settings.address_unknown"),
             (unsigned)u->st.web_port);
    return buf;
}

/* The value ←/→ go through, or NULL for a row without one. */
static const char* option_value(const struct ui* u, int row, char* buf, size_t n)
{
    static const char* const kRepeat[] = {"settings.repeat_off", "settings.repeat_track", "settings.repeat_queue"};
    switch(row)
    {
    case OPT_LANG:
        if(u->lang_choice >= 0)
            return i18n_langs[u->lang_choice].name;
        snprintf(buf, n, T("settings.language_system"), i18n_langs[u->lang_system].name);
        return buf;
    case OPT_THEME:
        return T(current_theme->name);
    case OPT_REPEAT:
        return u->have_status && u->st.repeat < 3 ? T(kRepeat[u->st.repeat]) : NO_VALUE;
    case OPT_SEEK_BACK:
    case OPT_SEEK_FORWARD:
        if(!u->have_status)
            return NO_VALUE;
        ui_duration(buf, n, row == OPT_SEEK_BACK ? u->seek_back_s : u->seek_forward_s);
        return buf;
    case OPT_VOLUME_STEP:
        if(!u->have_status)
            return NO_VALUE;
        snprintf(buf, n, T("settings.percent"), u->volume_step);
        return buf;
    case OPT_SCRUB_SOUND:
        return u->have_status && u->st.scrub_sound < QR_SCRUB_COUNT ? T(kScrubSounds[u->st.scrub_sound]) : NO_VALUE;
    default:
        return NULL;
    }
}

/* A switch with its right edge at right, centred on cy: the knob on the
   right and the track blue when on. A dash before the service has said
   which. Returns its left edge. */
static int draw_switch(const struct ui* u, struct canvas* c, int right, int cy, int state)
{
    if(state < 0)
    {
        int w = font_width(FONT_MEDIUM, u->text_px, NO_VALUE);
        font_draw(c, FONT_MEDIUM, u->text_px, right - w, centred_baseline(cy, u->text_px), NO_VALUE, C_TEXT);
        return right - w;
    }
    int w = Z(u, 64), h = Z(u, 34);
    int x = right - w;
    canvas_round_rect(c, x, cy - h / 2, w, h, h / 2.0f, state ? C_ACCENT : C_NEUTRAL);
    float knob = h / 2.0f - Z(u, 4);
    canvas_circle(c, state ? x + w - h / 2.0f : x + h / 2.0f, cy, knob, C_ON_ACCENT);
    return x;
}

/* A row of height ih (88 at 30-pixel text, less when the rows are
   tightened): its text keeps its place in it. */
static void draw_option(const struct ui* u, struct canvas* c, int row, int focused, int ix, int iy, int iw, int ih)
{
    int label_y = iy + ih * 40 / 88, help_y = iy + ih * 74 / 88;
    if(focused)
    {
        canvas_round_rect(c, ix, iy, iw, ih, Z(u, 14), C_FOCUS_TINT);
        canvas_round_frame(c, ix, iy, iw, ih, Z(u, 14), Z(u, 3), C_FOCUS);
    }
    char help[256], value_buf[96];
    const char* value = option_value(u, row, value_buf, sizeof(value_buf));
    int label_w = iw - Z(u, 40);
    if(value)
    {
        int vw = font_width(FONT_MEDIUM, u->text_px, value);
        int vx = ix + iw - Z(u, 56) - vw;
        font_draw(c, FONT_MEDIUM, u->text_px, vx, label_y, value, C_TEXT);
        float ty = iy + ih * 30 / 88;
        ui_triangle(c, vx - Z(u, 22), ty, Z(u, 8), 3, C_TEXT2);
        ui_triangle(c, ix + iw - Z(u, 34), ty, Z(u, 8), 1, C_TEXT2);
        label_w = vx - Z(u, 48) - (ix + Z(u, 20));
    }
    else if(kOptions[row].kind == ROW_SWITCH)
    {
        int left = draw_switch(u, c, ix + iw - Z(u, 24), label_y - u->text_px * 35 / 100, toggle_state(u, row));
        label_w = left - Z(u, 24) - (ix + Z(u, 20));
    }
    font_draw_fit(c, FONT_REGULAR, u->text_px, ix + Z(u, 20), label_y, label_w, T(kOptions[row].label),
                  row == OPT_STOP ? C_ERROR : C_TEXT);
    font_draw_fit(c, FONT_REGULAR, Z(u, 22), ix + Z(u, 20), help_y, iw - Z(u, 40),
                  option_help(u, row, help, sizeof(help)), C_TEXT2);
}

/* The rows that fit in room, and their height: 96 (at 30-pixel text),
   down to 80 when that holds them all; past that, as many as fit at 96,
   and the panel scrolls with the focus. */
static int rows_shown(const struct ui* u, int n, int room, int* item_h)
{
    *item_h = Z(u, 96);
    if(n * *item_h <= room)
        return n;
    if(room / n >= Z(u, 80))
    {
        *item_h = room / n;
        return n;
    }
    int shown = room / *item_h;
    return shown < 1 ? 1 : shown;
}

/* The tabs under the title, the one shown on a tinted pill, as the
   lists' tabs. */
static void draw_tabs(const struct ui* u, struct canvas* c, int x, int base)
{
    int px = Z(u, 26);
    for(int t = 0; t < STAB_COUNT; t++)
    {
        const char* label = T(kTabLabels[t]);
        int w = font_width(FONT_MEDIUM, px, label);
        if(t == u->options_tab)
        {
            canvas_round_rect(c, x - Z(u, 14), base - Z(u, 30), w + Z(u, 28), Z(u, 42), Z(u, 21), C_FOCUS_TINT);
            canvas_round_frame(c, x - Z(u, 14), base - Z(u, 30), w + Z(u, 28), Z(u, 42), Z(u, 21), Z(u, 2), C_FOCUS);
        }
        font_draw(c, FONT_MEDIUM, px, x, base, label, t == u->options_tab ? C_TEXT : C_TEXT2);
        x += w + Z(u, 44);
    }
}

void settings_draw(struct ui* u, struct canvas* c, int bottom)
{
    canvas_rect(c, 0, 0, c->w, c->h, C_DIM);
    int w = Z(u, 1040);
    if(w > SAFE_W)
        w = SAFE_W;
    int rows[OPT_COUNT];
    int n = option_rows(u, rows);
    keep_focus(u, n);
    /* The title, the tabs, then the rows. */
    int tabs_h = Z(u, 60), rows_y = Z(u, 104) + tabs_h;
    int room = bottom - SAFE_Y, frame = Z(u, 130) + tabs_h, item_h;
    int shown = rows_shown(u, n, room - frame, &item_h);
    int focus = u->options_focus < n ? u->options_focus : n - 1;
    if(focus < u->options_top)
        u->options_top = focus;
    if(focus >= u->options_top + shown)
        u->options_top = focus - shown + 1;
    if(u->options_top > n - shown)
        u->options_top = n - shown;
    int h = frame + shown * item_h;
    int x = SAFE_X + (SAFE_W - w) / 2;
    int y = SAFE_Y + (room - h) / 2;
    canvas_round_rect(c, x, y, w, h, Z(u, 20), C_PANEL);
    font_draw_fit(c, FONT_MEDIUM, Z(u, 40), x + Z(u, 40), y + Z(u, 64), w - Z(u, 80), T("settings.title"), C_TEXT);
    draw_tabs(u, c, x + Z(u, 40), y + Z(u, 64) + tabs_h);
    for(int i = 0; i < shown; i++)
    {
        int r = u->options_top + i;
        draw_option(u, c, rows[r], r == focus, x + Z(u, 20), y + rows_y + i * item_h, w - Z(u, 40), item_h - Z(u, 8));
    }
    if(shown < n)
    {
        /* Where the rows shown sit among all of them. */
        int track_y = y + rows_y, track_h = shown * item_h - Z(u, 8);
        int thumb_h = track_h * shown / n;
        int thumb_y = track_y + (track_h - thumb_h) * u->options_top / (n - shown);
        canvas_round_rect(c, x + w - Z(u, 14), track_y, Z(u, 6), track_h, Z(u, 3), C_TRACK);
        canvas_round_rect(c, x + w - Z(u, 14), thumb_y, Z(u, 6), thumb_h, Z(u, 3), C_TEXT2);
    }
}
