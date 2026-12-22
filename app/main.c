#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include "canvas.h"
#include "client.h"
#include "clock.h"
#include "conf.h"
#include "crash.h"
#include "font.h"
#include "data.h"
#include "file.h"
#include "i18n.h"
#include "inet.h"
#include "jailbreak.h"
#include "keyboard.h"
#include "pad.h"
#include "paths.h"
#include "repos.h"
#include "service.h"
#include "theme.h"
#include "trace.h"
#include "ui.h"
#include "video.h"

/* The app: lists the surahs, the reciters, the favourites and the
   downloads, sends commands to the background service and shows its
   status. Closing it, or starting a game, leaves the playback and the
   downloads going on in the service. */

/* The controller is read once per video frame while the app has the
   focus, four times a second otherwise; nothing is drawn while another
   screen has the focus. The focus is checked once per second. */
#define FRAME_US        16667
#define BACKGROUND_US   250000
#define FOCUS_CHECK_MS  1000
#define SYSMODULE_FREETYPE 0x009A
#define PARAM_LANG         1    /* the system's language (common/i18n.h) */
#define PARAM_ENTER_BUTTON 1000 /* 1: cross confirms */
#define LANG_SYSTEM_SAVED  -1   /* ui.conf's "lang" when the system's is followed */

/* The console's own interface fonts, read at run time: SST for Latin,
   Greek and Cyrillic, and a face for each script SST lacks, for the
   languages and the names in Arabic. */
static const struct
{
    int slot;
    const char* path;
} kFonts[] = {
    {FONT_REGULAR, "/preinst/common/font/SST-Roman.otf"},
    {FONT_MEDIUM, "/preinst/common/font/SST-Medium.otf"},
    {FONT_ARABIC, "/preinst/common/font/SSTArabic-Roman.otf"},
    {FONT_ARABIC_MEDIUM, "/preinst/common/font/SSTArabic-Medium.otf"},
    {FONT_JAPANESE, "/preinst/common/font/SSTJpPro-Regular.otf"},
    {FONT_CHINESE, "/preinst/common/font/DFHEI5-SONY.ttf"},
    {FONT_KOREAN, "/preinst/common/font/SCEPS4Yoongd-Medium.otf"},
};

int sceSystemServiceParamGetInt(int32_t id, int32_t* value);
int sceSystemServiceGetStatus(void* status);

/* The reciter chosen, kept between launches: its id. */
#define QR_RECITATION QR_HOME "/recitation"
/* Tracks a queue holds at most (daemon/session.h). */
#define QUEUE_MAX 1024

static struct canvas g_canvas;
static struct ui g_ui;
static struct data g_data;
static struct client g_client;
static int g_jailbroken;
/* The package's catalog, read before leaving the sandbox. */
static char* g_builtin;
static size_t g_builtin_len;
/* The system's keyboard is open for the search of the list shown. */
static int g_typing;
/* The status's numbers the lists were read at. */
static uint32_t g_catalog_seq, g_downloads_seq, g_favourites_seq, g_recent_seq;
static int g_seqs_known;

static void present(void)
{
    ui_draw(&g_ui, &g_canvas);
    memcpy(video_buffer(), g_canvas.px, (size_t)VIDEO_WIDTH * VIDEO_HEIGHT * 4);
    video_flip();
}

/* SceSystemServiceStatus: an int, then isSystemUiOverlaid and
   isInBackgroundExecution. */
static int in_background(void)
{
    unsigned char status[256];
    memset(status, 0, sizeof(status));
    return sceSystemServiceGetStatus(status) == 0 && status[5];
}

static void failed(const char* message, const char* detail)
{
    g_ui.screen = UI_FAILED;
    snprintf(g_ui.message, sizeof(g_ui.message), "%s", message);
    snprintf(g_ui.detail, sizeof(g_ui.detail), "%s", detail);
    trace("%s %s", message, detail);
}

/* The catalog, the favourites and the files, the lists after them. */
static void load_data(void)
{
    long long t0 = clock_now_ms();
    data_load_catalog(&g_data, g_builtin, g_builtin_len);
    data_load_favourites(&g_data);
    data_load_fav_reciters(&g_data);
    data_load_files(&g_data);
    data_load_recent(&g_data);
    size_t len;
    char* id = repos_read_file(QR_RECITATION, &len);
    ui_choose_recitation(&g_ui, id ? id : "");
    free(id);
    ui_data_changed(&g_ui);
    trace("%zu recitations, %zu favourites, %zu files, in %lld ms", g_data.catalog.count, g_data.nfav, g_data.nfiles,
          clock_now_ms() - t0);
}

/* The volume step ui.conf held before the service kept it, 0 when none
   (or once handed over). */
static int g_former_volume_step;
static void save_ui_settings(void);

/* Once connected: the remote control page shows in the app's language. */
static void greet_service(void)
{
    g_ui.service_up = 1;
    client_send(&g_client, QR_CMD_LANG, i18n_sony(ui_language(&g_ui)), NULL);
    /* The volume step was the app's before the service kept the playback
       settings: handed over once, then gone from ui.conf. */
    if(g_former_volume_step && client_send(&g_client, QR_CMD_VOLUME_STEP, g_former_volume_step, NULL) == 0)
    {
        g_former_volume_step = 0;
        save_ui_settings();
    }
    client_send(&g_client, QR_CMD_STATUS, 0, NULL);
}

/* Starts the service when needed and connects to it. */
static int connect_service(void)
{
    char err[256];
    if(service_start(err, sizeof(err)) != 0)
    {
        failed(T("app.no_start"), err);
        return -1;
    }
    if(client_connect(&g_client, QR_SOCKET) != 0)
    {
        snprintf(err, sizeof(err), T("app.refused"), errno);
        failed(T("app.no_answer"), err);
        return -1;
    }
    greet_service();
    return 0;
}

/* 1 when the service runs and the app is connected to it, connecting
   again if needed but never starting it: a service stopped from the
   settings stays stopped. */
static int service_running(void)
{
    if(client_connected(&g_client))
        return 1;
    if(client_connect(&g_client, QR_SOCKET) != 0)
        return 0;
    greet_service();
    return 1;
}

/* Starting or stopping the service blocks for up to several seconds (the
   system launches it, or it is given time to quit): the screen says so
   first. */
static void busy(const char* message)
{
    g_ui.screen = UI_STARTING;
    snprintf(g_ui.message, sizeof(g_ui.message), "%s", message);
    present();
}

static void start(void)
{
    busy(T("app.starting"));
    trace("start screen shown");
    if(!g_jailbroken)
    {
        failed(T("app.no_jailbreak"), T("app.start_goldhen"));
        return;
    }
    if(connect_service() == 0)
        g_ui.screen = UI_BROWSE;
}

static void send_command(const struct ui_action* a)
{
    /* A command after the service was stopped starts it again. */
    if(!client_connected(&g_client))
    {
        busy(T("app.starting"));
        if(connect_service() != 0)
            return;
        g_ui.screen = UI_BROWSE;
    }
    if(client_send(&g_client, a->command, a->arg, a->text) != 0)
    {
        g_ui.service_up = 0;
        trace("command %u not sent, service gone", a->command);
    }
}

/* This install of the package: the time the system wrote its package, 1
   when that cannot be read. The notice is acknowledged for one install. */
static int g_install;
static int g_notice_ack; /* the install whose notice was kept in mind (□), 0 for none */

static int install_mark(void)
{
    struct stat st;
    if(stat(QR_INSTALLED_PKG, &st) != 0 || st.st_mtime <= 1)
        return 1;
    return (int)(st.st_mtime & 0x7fffffff);
}

/* The app's own settings, kept between launches. The language is saved
   by its console number, LANG_SYSTEM_SAVED for the system's. */
static void save_ui_settings(void)
{
    static const char* const keys[] = {"text_px", "lang", "fav_order", "theme", "notice", "fav_filter"};
    int lang = g_ui.lang_choice >= 0 ? i18n_sony(g_ui.lang_choice) : LANG_SYSTEM_SAVED;
    int v[] = {g_ui.text_px, lang, g_data.fav_order, theme_in_use(), g_notice_ack, g_ui.fav_filter};
    if(conf_write_ints(QR_UI_CONF, keys, v, (int)(sizeof(v) / sizeof(v[0]))) != 0)
        trace("settings not saved (errno %d)", errno);
}

/* The settings save_ui_settings() wrote, and the system's language. */
static void load_ui_settings(int enter_cross)
{
    ui_init(&g_ui, &g_data, conf_get_int(QR_UI_CONF, "text_px", UI_TEXT_DEFAULT, UI_TEXT_MIN, 99), enter_cross);
    g_former_volume_step = conf_get_int(QR_UI_CONF, "volume_step", 0, 0, QR_VOLUME_STEP_MAX);
    g_data.fav_order = conf_get_int(QR_UI_CONF, "fav_order", FAV_BY_SURAH, 0, FAV_ORDER_COUNT - 1);
    g_ui.fav_filter = conf_get_int(QR_UI_CONF, "fav_filter", FAV_SHOW_ALL, 0, FAV_FILTER_COUNT - 1);
    /* Daylight on a first install, the user's choice after. */
    theme_use(conf_get_int(QR_UI_CONF, "theme", THEME_DAYLIGHT, 0, THEME_COUNT - 1));
    /* Every install shows the notice until □ keeps it in mind, a former
       install's settings or not. */
    g_install = install_mark();
    g_notice_ack = conf_get_int(QR_UI_CONF, "notice", 0, 0, 0x7fffffff);
    g_ui.notice_open = g_notice_ack != g_install;
    int32_t sony = 1;
    int rc = sceSystemServiceParamGetInt(PARAM_LANG, &sony);
    int saved = conf_get_int(QR_UI_CONF, "lang", LANG_SYSTEM_SAVED, LANG_SYSTEM_SAVED, 99);
    ui_set_language(&g_ui, saved == LANG_SYSTEM_SAVED ? -1 : i18n_from_sony(saved), i18n_from_sony(sony));
    trace("language %s (system's %d, 0x%x; saved %d)", i18n_langs[ui_language(&g_ui)].code, (int)sony,
          (unsigned)rc, saved);
}

/* Writes the queue of the focused list and plays it from the focused
   track. */
static void play_list(void)
{
    static char ids[QUEUE_MAX][QR_ID_MAX];
    static int surahs[QUEUE_MAX];
    size_t start, n = ui_queue(&g_ui, ids, surahs, QUEUE_MAX, &start);
    if(!n)
        return;
    if(data_write_queue((const char(*)[QR_ID_MAX])ids, surahs, n) != 0)
    {
        trace("queue not written (errno %d)", errno);
        return;
    }
    struct ui_action a;
    memset(&a, 0, sizeof(a));
    a.command = QR_CMD_PLAY_QUEUE;
    a.arg = (int32_t)start;
    send_command(&a);
}

/* "id:surah": 0, or -1. */
static int parse_track(const char* text, char id[QR_ID_MAX], int* surah)
{
    const char* colon = strchr(text, ':');
    if(!colon || colon == text || (size_t)(colon - text) >= QR_ID_MAX)
        return -1;
    memcpy(id, text, (size_t)(colon - text));
    id[colon - text] = 0;
    *surah = atoi(colon + 1);
    return 0;
}

/* A favourite added or removed (text "id:surah", or a reciter's id), or
   only their order changed (text ""). The service writes the favourites
   while it runs, for the remote control page too: it is told, and the
   lists are read again once it says they changed. Stopped, it reads the
   files when it starts. */
static void favourite_changed(const char* text)
{
    char id[QR_ID_MAX], track[QR_ID_MAX + 16];
    int surah = 0, on;
    if(!text[0])
        return;
    if(strchr(text, ':'))
    {
        if(parse_track(text, id, &surah) != 0)
            return;
        on = data_is_favourite(&g_data, id, surah);
    }
    else
    {
        snprintf(id, sizeof(id), "%s", text);
        on = data_is_fav_reciter(&g_data, id);
    }
    snprintf(track, sizeof(track), "%s:%d", id, surah);
    if(service_running() && client_send(&g_client, QR_CMD_FAVOURITE, on, track) == 0)
        return;
    g_ui.service_up = client_connected(&g_client);
    if(data_save_favourites(&g_data) != 0 || data_save_fav_reciters(&g_data) != 0)
        trace("favourites not saved (errno %d)", errno);
}

/* UA_SELECTION: action (enum qr_selection) for the tracks of the ui's
   batch, in one command. The favourites changed in the lists already;
   while the service is stopped, they and the deletions are done here,
   and a download or a cancel starts it, as one track's would. */
static void selection(int action)
{
    const struct track_ref* t = g_ui.batch;
    size_t n = g_ui.nbatch;
    int favourites = action == QR_SEL_FAVOURITE || action == QR_SEL_UNFAVOURITE;
    trace("selection: action %d for %zu tracks", action, n);
    if(action == QR_SEL_DELETE)
        for(size_t i = 0; i < n; i++)
            data_forget_file(&g_data, t[i].id, t[i].surah);
    int up = favourites || action == QR_SEL_DELETE ? service_running() : 1;
    if(up && data_write_selection(t, n) == 0)
    {
        struct ui_action a;
        memset(&a, 0, sizeof(a));
        a.command = QR_CMD_SELECTION;
        a.arg = action;
        send_command(&a);
        if(client_connected(&g_client))
            return;
    }
    else if(up)
        trace("selection not written (errno %d)", errno);
    if(favourites && (data_save_favourites(&g_data) != 0 || data_save_fav_reciters(&g_data) != 0))
        trace("favourites not saved (errno %d)", errno);
    for(size_t i = 0; action == QR_SEL_DELETE && i < n; i++)
    {
        char path[300];
        snprintf(path, sizeof(path), "%s/%s/%03d.mp3", QR_DATA, t[i].id, t[i].surah);
        if(unlink(path) != 0)
            trace("%s not deleted (errno %d)", path, errno);
    }
}

static int handle(const struct ui_action* a)
{
    switch(a->kind)
    {
    case UA_NONE:
        return 0;
    case UA_REDRAW:
        return 1;
    case UA_SEARCH:
        if(keyboard_open(T(a->arg == TAB_SURAHS ? "search.surahs" : "search.reciters"), g_ui.query[a->arg]) == 0)
            g_typing = 1;
        return 0;
    case UA_NOTICE_LATER:
        trace("notice read, to be shown again");
        return 1;
    case UA_NOTICE_NEVER:
        g_notice_ack = g_install;
        trace("notice kept in mind for install %d", g_install);
        save_ui_settings();
        return 1;
    case UA_TEXT_SIZE:
    case UA_THEME:
        save_ui_settings();
        return 1;
    case UA_LANGUAGE:
        save_ui_settings();
        /* A stopped service learns it when it starts again. */
        if(client_connected(&g_client) &&
           client_send(&g_client, QR_CMD_LANG, i18n_sony(ui_language(&g_ui)), NULL) != 0)
            g_ui.service_up = 0;
        return 1;
    case UA_FAVOURITES:
        favourite_changed(a->text);
        save_ui_settings(); /* their order */
        return 1;
    case UA_RECITATION:
        if(file_replace(QR_RECITATION, g_ui.recitation, strlen(g_ui.recitation), 0644) != 0)
            trace("reciter not saved (errno %d)", errno);
        return 1;
    case UA_PLAY:
        play_list();
        return 1;
    case UA_SELECTION:
        selection(a->arg);
        ui_data_changed(&g_ui);
        return 1;
    case UA_DELETE:
    {
        /* The service deletes it while it runs, for the remote control
           page to know. */
        char id[QR_ID_MAX];
        int surah;
        if(parse_track(a->text, id, &surah) != 0)
            return 1;
        if(service_running() && client_send(&g_client, QR_CMD_DELETE, 0, a->text) == 0)
            data_forget_file(&g_data, id, surah);
        else if(data_delete_file(&g_data, id, surah) != 0)
            trace("%s not deleted (errno %d)", a->text, errno);
        ui_data_changed(&g_ui);
        return 1;
    }
    case UA_COMMAND:
        send_command(a);
        return 1;
    case UA_STOP_SERVICE:
        busy(T("app.stopping"));
        client_close(&g_client);
        service_stop();
        g_ui.service_up = 0;
        g_ui.have_status = 0;
        g_ui.volume_target = -1;
        g_ui.screen = UI_BROWSE;
        trace("service stopped from the menu");
        return 1;
    case UA_RETRY:
        start();
        return 1;
    }
    return 0;
}

/* The service's news: 1 when the screen changed. */
static int poll_service(void)
{
    if(!client_connected(&g_client))
        return 0;
    struct qr_status st;
    int r = client_poll(&g_client, &st);
    if(r > 0)
    {
        ui_status(&g_ui, &st);
        g_ui.service_up = 1;
        /* The address shown for the remote control page. */
        if(st.web_port && !g_ui.address[0] && inet_local_address(g_ui.address, sizeof(g_ui.address)) != 0)
            g_ui.address[0] = 0;
        /* The lists follow the repositories and the downloads, read again
           only when the service says they changed. */
        if(!g_seqs_known || st.catalog_seq != g_catalog_seq)
        {
            data_load_catalog(&g_data, g_builtin, g_builtin_len);
            ui_data_changed(&g_ui);
        }
        if(!g_seqs_known || st.downloads_seq != g_downloads_seq)
        {
            data_load_files(&g_data);
            ui_data_changed(&g_ui);
        }
        /* Changed on the remote control page too. */
        if(!g_seqs_known || st.favourites_seq != g_favourites_seq)
        {
            data_load_favourites(&g_data);
            data_load_fav_reciters(&g_data);
            ui_data_changed(&g_ui);
        }
        /* The tracks played last, with where each was left. */
        if(!g_seqs_known || st.recent_seq != g_recent_seq)
        {
            data_load_recent(&g_data);
            ui_data_changed(&g_ui);
        }
        g_catalog_seq = st.catalog_seq;
        g_downloads_seq = st.downloads_seq;
        g_favourites_seq = st.favourites_seq;
        g_recent_seq = st.recent_seq;
        g_seqs_known = 1;
        return 1;
    }
    if(r < 0)
    {
        trace("connection to the service lost");
        g_ui.service_up = 0;
        g_seqs_known = 0;
        return 1;
    }
    return 0;
}

int main(void)
{
    trace_init("app", 1);
    signal(SIGPIPE, SIG_IGN);
    int rc = sceSysmoduleLoadModule(SYSMODULE_FREETYPE);
    /* The package's catalog, from the sandbox, before leaving it. */
    g_builtin = repos_read_file(QR_CATALOG_SELF, &g_builtin_len);
    g_jailbroken = jailbreak(1) == 0;
    mkdir(QR_HOME, 0777);
    trace_console();
    crash_report_install("app");
    trace("started, jailbroken %d, FreeType module 0x%x, catalog %zu bytes", g_jailbroken, (unsigned)rc,
          g_builtin_len);
    /* Each start-up step is traced: a crash between two lines shows where
       it happened, along with the crash report. */
    rc = font_init();
    trace("FreeType init 0x%x", (unsigned)rc);
    for(size_t i = 0; i < sizeof(kFonts) / sizeof(kFonts[0]) && rc == 0; i++)
        trace("font %s: 0x%x", kFonts[i].path, (unsigned)font_add(kFonts[i].slot, kFonts[i].path));
    g_canvas.w = g_canvas.stride = VIDEO_WIDTH;
    g_canvas.h = VIDEO_HEIGHT;
    g_canvas.px = malloc((size_t)VIDEO_WIDTH * VIDEO_HEIGHT * 4);
    rc = video_init();
    trace("video init 0x%x, canvas %s", (unsigned)rc, g_canvas.px ? "allocated" : "not allocated");
    if(rc != 0 || !g_canvas.px)
        return 1;
    rc = pad_init();
    trace("controller 0x%x", (unsigned)rc);
    int32_t enter = 1;
    sceSystemServiceParamGetInt(PARAM_ENTER_BUTTON, &enter);
    client_init(&g_client);
    load_ui_settings(enter == 1);
    load_data();
    start();
    int dirty = 1, background = 0;
    long long next_focus_check = 0;
    for(;;)
    {
        enum ui_key keys[16];
        int n = pad_poll(keys, 16);
        g_ui.held_ms = pad_held_ms();
        if(g_typing)
        {
            /* The keyboard has the controller: its presses are not the
               lists'. What it closed with is searched. */
            char typed[SEARCH_MAX];
            int done = keyboard_poll(typed, sizeof(typed));
            if(done)
            {
                g_typing = 0;
                if(done > 0)
                    ui_search(&g_ui, typed);
                dirty = 1;
            }
            n = 0;
        }
        for(int i = 0; i < n; i++)
        {
            struct ui_action a = ui_key(&g_ui, keys[i]);
            dirty |= handle(&a);
        }
        dirty |= poll_service();
        long long now = clock_now_ms();
        if(now >= next_focus_check)
        {
            int bg = in_background();
            if(bg != background)
                trace("%s", bg ? "in the background" : "in the foreground");
            if(!bg && background)
                dirty = 1;
            background = bg;
            next_focus_check = now + FOCUS_CHECK_MS;
        }
        if(dirty && !background)
        {
            present();
            dirty = 0;
        }
        sceKernelUsleep(background ? BACKGROUND_US : FRAME_US);
    }
}
