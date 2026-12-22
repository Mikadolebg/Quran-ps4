#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "conf.h"
#include "conn.h"
#include "core.h"
#include "crash.h"
#include "decoder.h"
#include "favourites.h"
#include "file.h"
#include "i18n.h"
#include "jailbreak.h"
#include "jbuf.h"
#include "paths.h"
#include "player.h"
#include "positions.h"
#include "repos.h"
#include "server.h"
#include "session.h"
#include "trace.h"
#include "update.h"
#include "web.h"

/* The background service: the app's companion, launched by the system's
   audio server when the app signs up (daemon/core.h, app/service.c). It
   plays and downloads the recitations, serves the remote control page
   when it is on (daemon/web.h), lives on when the app closes or a game
   starts, and ends on QR_CMD_QUIT, when the audio server stops it, or at
   power-off. */

#define DEFAULT_VOLUME 70
/* The remote control page listens on the first free port of these. */
#define WEB_FIRST_PORT 8080
#define WEB_LAST_PORT  8089

/* Mozilla's roots, built in at build time (build/pins.env). */
extern const char ca_bundle[];
extern const size_t ca_bundle_size;

static const char* const kSettingKeys[] = {"volume",       "repeat", "seek_back",   "seek_forward", "web",
                                           "lang",         "web_advanced", "resume", "volume_step", "scrub_sound",
                                           "fav_classics"};
#define SETTING_COUNT (int)(sizeof(kSettingKeys) / sizeof(kSettingKeys[0]))

static struct server* g_server;
static struct player* g_player;
/* Commands from the app and from the page arrive on different threads.
   g_conf_lock: the settings file and the saved choice for the page.
   g_switch_lock: turning the page on or off, one at a time. Never held
   with g_conf_lock: a stop waits for the page's requests, which save
   settings.
   g_web_lock: g_web and g_web_port; a stop takes the page away under it
   before waiting for its requests, so no push reaches a freed page. */
static pthread_mutex_t g_conf_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_web_wanted;
/* The page has the app's lists: kept whether the page runs or not.
   Atomic: read under g_web_lock and under g_conf_lock. */
static int g_web_advanced;
/* The classic reciters were put among the favourites once: never again,
   so that those taken out stay out. */
static int g_fav_classics;
static pthread_mutex_t g_switch_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_web_lock = PTHREAD_MUTEX_INITIALIZER;
static struct web* g_web;
static int g_web_port;

/* The player's settings now, not s: when two commands cross, the last
   file written holds the latest values. */
static void save_settings(const struct player_settings* s)
{
    (void)s;
    pthread_mutex_lock(&g_conf_lock);
    struct player_settings now;
    player_get_settings(g_player, &now);
    int values[SETTING_COUNT] = {(int)now.volume,
                                 (int)now.repeat,
                                 (int)now.seek_back_s,
                                 (int)now.seek_forward_s,
                                 g_web_wanted,
                                 i18n_sony(i18n_in_use()),
                                 __atomic_load_n(&g_web_advanced, __ATOMIC_RELAXED),
                                 (int)now.resume,
                                 (int)now.volume_step,
                                 (int)now.scrub_sound,
                                 g_fav_classics};
    if(conf_write_ints(QR_SERVICE_CONF, kSettingKeys, values, SETTING_COUNT) != 0)
        trace("settings not saved (errno %d)", errno);
    pthread_mutex_unlock(&g_conf_lock);
}

/* player_notify_fn: the status goes to the app, to the pages and to the
   system's audio server. */
static void notify(void* ctx)
{
    (void)ctx;
    core_update();
    server_push(g_server);
    pthread_mutex_lock(&g_web_lock);
    web_push(g_web);
    pthread_mutex_unlock(&g_web_lock);
}

/* The downloads or the catalog changed: the app is told, and the pages
   when what they show changed. */
static void on_session(void)
{
    server_push(g_server);
    pthread_mutex_lock(&g_web_lock);
    web_push_changes(g_web);
    pthread_mutex_unlock(&g_web_lock);
}

/* server_status_fn: the session's part of a status, the page's port and
   lists, and the favourites' number. */
static void service_status(struct qr_status* st)
{
    session_status(st);
    pthread_mutex_lock(&g_web_lock);
    st->web_port = (uint32_t)g_web_port;
    pthread_mutex_unlock(&g_web_lock);
    st->web_advanced = (uint32_t)__atomic_load_n(&g_web_advanced, __ATOMIC_RELAXED);
    st->favourites_seq = favourites_seq();
    st->recent_seq = positions_writes();
}

/* The page's hooks for its lists (daemon/web.h). */

static uint32_t list_seq(int list)
{
    if(list == WEB_LIST_FAVOURITES)
        return favourites_seq();
    if(list == WEB_LIST_RECENT)
        return positions_writes();
    uint32_t catalog, downloads, wholes;
    session_seqs(&catalog, &downloads, &wholes);
    return list == WEB_LIST_CATALOG ? catalog : list == WEB_LIST_FILES ? wholes : downloads;
}

static void list_json(int list, struct jbuf* b)
{
    switch(list)
    {
    case WEB_LIST_CATALOG:
        session_recitations_json(b);
        return;
    case WEB_LIST_FAVOURITES:
        favourites_json(b);
        return;
    case WEB_LIST_FILES:
        session_files_json(b);
        return;
    case WEB_LIST_RECENT:
        positions_recent_json(b, QR_RECENT_MAX);
        return;
    default:
        session_jobs_json(b);
        return;
    }
}

/* The page's download and cancel: the app is told, as after its own. */
static void page_download(const char* track)
{
    session_download(track);
    on_session();
}

static void page_cancel(const char* track)
{
    session_cancel(track);
    on_session();
}

/* A favourite from the app or the page: both are told when it changed. */
static int set_favourite(const char* id, int surah, int on)
{
    int rc = favourites_set(id, surah, on, (int64_t)time(NULL));
    if(rc > 0)
        on_session();
    return rc;
}

/* QR_CMD_SELECTION: action done to the tracks of QR_SELECTION, the app
   and the pages told once. */
static void apply_selection(int32_t action)
{
    size_t len;
    char* text = repos_read_file(QR_SELECTION, &len);
    if(!text)
    {
        trace("selection: %s not read (errno %d)", QR_SELECTION, errno);
        return;
    }
    switch(action)
    {
    case QR_SEL_FAVOURITE:
    case QR_SEL_UNFAVOURITE:
        if(favourites_set_list(text, action == QR_SEL_FAVOURITE, (int64_t)time(NULL)) != 0)
            on_session();
        break;
    case QR_SEL_DOWNLOAD:
        session_download(text);
        break;
    case QR_SEL_CANCEL:
        session_cancel(text);
        break;
    case QR_SEL_DELETE:
        session_delete(text);
        break;
    default:
        trace("selection: unknown action %d", (int)action);
        break;
    }
    free(text);
}

/* Under g_switch_lock. */
static void web_turn_on(void)
{
    if(g_web)
        return;
    static const struct web_hooks kHooks = {
        .on_settings = save_settings,
        .on_status = session_status,
        .titles = session_track_titles,
        .list_seq = list_seq,
        .list_json = list_json,
        .known = session_known,
        .set_queue = session_set_queue,
        .download = page_download,
        .cancel = page_cancel,
        .favourite = set_favourite,
    };
    struct web* w;
    if(web_start(&w, g_player, WEB_FIRST_PORT, WEB_LAST_PORT, &kHooks) != 0)
        return;
    pthread_mutex_lock(&g_web_lock);
    g_web = w;
    g_web_port = web_port(w);
    web_set_advanced(w, __atomic_load_n(&g_web_advanced, __ATOMIC_RELAXED));
    pthread_mutex_unlock(&g_web_lock);
}

/* Under g_switch_lock. */
static void web_turn_off(void)
{
    pthread_mutex_lock(&g_web_lock);
    struct web* w = g_web;
    g_web = NULL;
    g_web_port = 0;
    pthread_mutex_unlock(&g_web_lock);
    web_stop(w);
}

/* QR_CMD_WEB: the choice is kept for the next launches. */
static void switch_web(int on)
{
    pthread_mutex_lock(&g_switch_lock);
    if(on)
        web_turn_on();
    else
        web_turn_off();
    pthread_mutex_unlock(&g_switch_lock);
    pthread_mutex_lock(&g_conf_lock);
    g_web_wanted = on;
    pthread_mutex_unlock(&g_conf_lock);
    save_settings(NULL);
}

/* QR_CMD_WEB_ADVANCED: kept for the next launches, the page running or
   not. */
static void switch_advanced(int on)
{
    __atomic_store_n(&g_web_advanced, on != 0, __ATOMIC_RELAXED);
    pthread_mutex_lock(&g_web_lock);
    web_set_advanced(g_web, on);
    pthread_mutex_unlock(&g_web_lock);
    save_settings(NULL);
}

/* QR_CMD_LANG: the app's language, for the page; kept for the next
   launches, which the page may see before the app tells it again. */
static void command_lang(int32_t sony)
{
    int lang = i18n_from_sony(sony);
    if(lang == i18n_in_use())
        return;
    i18n_use(lang);
    trace("page language %s", i18n_langs[lang].code);
    save_settings(NULL);
    pthread_mutex_lock(&g_web_lock);
    web_push(g_web);
    pthread_mutex_unlock(&g_web_lock);
}

/* A repository's copy changed. */
static void on_repositories(void)
{
    session_catalog_changed();
}

static void on_command(uint32_t command, int32_t arg, const char* text)
{
    switch(command)
    {
    case QR_CMD_PLAY_QUEUE:
        session_read_queue();
        player_request(g_player, QR_CMD_PLAY_QUEUE, arg);
        break;
    case QR_CMD_DOWNLOAD:
        session_download(text);
        break;
    case QR_CMD_CANCEL:
        session_cancel(text);
        break;
    case QR_CMD_REPOSITORIES:
        update_now(arg == 1);
        break;
    case QR_CMD_WEB:
        switch_web(arg != 0);
        break;
    case QR_CMD_LANG:
        command_lang(arg);
        break;
    case QR_CMD_WEB_ADVANCED:
        switch_advanced(arg != 0);
        break;
    case QR_CMD_FAVOURITE:
    {
        char id[QR_ID_MAX];
        int surah;
        if(session_parse_track(text, id, &surah) == 0)
            set_favourite(id, surah, arg != 0);
        break;
    }
    case QR_CMD_DELETE:
        session_delete(text);
        break;
    case QR_CMD_SELECTION:
        apply_selection(arg);
        break;
    }
}

/* The app checks this file to know whether the service runs, and whether
   it runs from the package installed now (digest of its eboot2.bin). */
static void write_pid(uint64_t digest)
{
    int fd = open(QR_SERVICE_PID, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if(fd < 0)
    {
        trace("pid file not written (errno %d)", errno);
        return;
    }
    char buf[40];
    int n = snprintf(buf, sizeof(buf), "%d %016llx\n", (int)getpid(), (unsigned long long)digest);
    if(file_write_all(fd, buf, (size_t)n) != 0)
        trace("pid file incomplete (errno %d)", errno);
    close(fd);
}

/* The app sends QR_CMD_QUIT; SIGTERM is its last resort. The kernel
   releases the port and the socket when the process ends; the pid file goes
   too, so that no later process is taken for the service. */
static void on_sigterm(int sig)
{
    (void)sig;
    unlink(QR_SERVICE_PID);
    _exit(0);
}

int main(void)
{
    /* First: the audio server connects to the companion's library once,
       within 10 s of the launch. */
    int core = core_load();
    /* Read from the package before leaving the sandbox, where /app0 is. */
    uint64_t digest = file_digest(QR_SERVICE_EBOOT_SELF);
    size_t builtin_len = 0;
    char* builtin = repos_read_file(QR_CATALOG_SELF, &builtin_len);
    trace_init("service", 1);
    /* Nothing outside the sandbox can be written before it. The service
       keeps its own identity (common/jailbreak.h). */
    int jb = jailbreak(0);
    mkdir(QR_HOME, 0777);
    trace_console();
    crash_report_install("service");
    trace("started, pid %d, jailbreak %d, companion library 0x%x, eboot2.bin %016llx, catalog %zu bytes", (int)getpid(),
          jb, (unsigned)core, (unsigned long long)digest, builtin_len);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sigterm);
    write_pid(digest);
    decoder_global_init();
    if(conn_global_init(ca_bundle, ca_bundle_size) != 0)
        trace("no TLS: only the files on disk play");
    struct player_settings set = {
        .volume = (uint32_t)conf_get_int(QR_SERVICE_CONF, "volume", DEFAULT_VOLUME, 0, 100),
        .repeat = (uint32_t)conf_get_int(QR_SERVICE_CONF, "repeat", QR_REPEAT_OFF, QR_REPEAT_OFF, QR_REPEAT_QUEUE),
        .seek_back_s = (uint32_t)conf_get_int(QR_SERVICE_CONF, "seek_back", QR_SEEK_STEP_DEFAULT, QR_SEEK_STEP_MIN,
                                              QR_SEEK_STEP_MAX),
        .seek_forward_s = (uint32_t)conf_get_int(QR_SERVICE_CONF, "seek_forward", QR_SEEK_STEP_DEFAULT,
                                                 QR_SEEK_STEP_MIN, QR_SEEK_STEP_MAX),
        .resume = (uint32_t)conf_get_int(QR_SERVICE_CONF, "resume", 1, 0, 1),
        .volume_step = (uint32_t)conf_get_int(QR_SERVICE_CONF, "volume_step", QR_VOLUME_STEP_DEFAULT,
                                              QR_VOLUME_STEP_MIN, QR_VOLUME_STEP_MAX),
        .scrub_sound = (uint32_t)conf_get_int(QR_SERVICE_CONF, "scrub_sound", QR_SCRUB_WAVES, 0, QR_SCRUB_COUNT - 1),
    };
    i18n_use(i18n_from_sony(conf_get_int(QR_SERVICE_CONF, "lang", i18n_sony(0), 0, 99)));
    int web_wanted = conf_get_int(QR_SERVICE_CONF, "web", 0, 0, 1);
    g_web_wanted = web_wanted;
    g_web_advanced = conf_get_int(QR_SERVICE_CONF, "web_advanced", 0, 0, 1);
    favourites_load();
    positions_start();
    if(server_open(&g_server, QR_SOCKET) != 0)
    {
        trace("no control socket, stopping");
        positions_stop();
        unlink(QR_SERVICE_PID);
        return 1;
    }
    if(session_start(builtin, builtin_len, on_session) != 0 ||
       player_create(&g_player, &set, session_tracks(), notify, NULL) != 0)
    {
        trace("session or player not started, stopping");
        session_stop();
        positions_stop();
        server_close(g_server);
        unlink(QR_SERVICE_PID);
        return 1;
    }
    server_set_player(g_server, g_player, save_settings);
    server_set_service(g_server, on_command, service_status);
    /* The tracks played last change with the places' file. */
    positions_on_write(on_session);
    g_fav_classics = conf_get_int(QR_SERVICE_CONF, "fav_classics", 0, 0, 1);
    if(!g_fav_classics)
    {
        favourites_add_classics();
        g_fav_classics = 1;
        save_settings(NULL);
    }
    if(update_start(on_repositories) != 0)
        trace("repositories not kept up to date: no thread");
    /* A page that does not start (no free port) is tried again at the
       next launch: the saved choice stays. */
    pthread_mutex_lock(&g_switch_lock);
    if(web_wanted)
        web_turn_on();
    pthread_mutex_unlock(&g_switch_lock);
    /* Started once the player answers: the quick menu's buttons go to it. */
    core_start(g_player, save_settings, session_track_titles);
    server_run(g_server);
    core_stop();
    pthread_mutex_lock(&g_switch_lock);
    web_turn_off();
    pthread_mutex_unlock(&g_switch_lock);
    update_stop();
    /* The places' writer tells the server no more: the player it reads
       the status from goes. */
    positions_on_write(NULL);
    player_destroy(g_player);
    positions_stop();
    session_stop();
    favourites_free();
    server_close(g_server);
    free(builtin);
    unlink(QR_SERVICE_PID);
    trace("stopped");
    return 0;
}
