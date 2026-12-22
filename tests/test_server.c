/* The control socket, end to end: the app's client against the service's
   server and player (with the fake decoder and output).

   usage: test_server DATA_DIR */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "client.h"
#include "fake.h"
#include "net.h"
#include "server.h"

#define STEP_US    2000
#define TIMEOUT_US 10000000
/* The queue here: the one track. */
#define QUEUE_LENGTH 1

static char g_socket[128];
static char g_track[512];
static int g_track_fd = -1;
static struct player* g_player;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct player_settings g_saved;
static int g_saves;

static void on_settings(const struct player_settings* s)
{
    pthread_mutex_lock(&g_lock);
    g_saved = *s;
    g_saves++;
    pthread_mutex_unlock(&g_lock);
}

/* The queue the player reads: the test's file, read from disk, where no
   read waits for the network and there is nothing to interrupt. */
static int queue_count(void* ctx)
{
    (void)ctx;
    return QUEUE_LENGTH;
}

static int queue_open(void* ctx, int i, int* fd, uint32_t* site)
{
    (void)ctx;
    g_track_fd = i == 0 ? open(g_track, O_RDONLY) : -1;
    *fd = g_track_fd;
    if(g_track_fd >= 0)
        return 0;
    *site = QR_ERR_OPEN;
    return -1;
}

static void queue_close(void* ctx)
{
    (void)ctx;
    close(g_track_fd);
    g_track_fd = -1;
}

static void nothing_to_interrupt(void* ctx)
{
    (void)ctx;
}

static uint32_t g_command;
static int32_t g_arg;
static char g_text[QR_ARG_MAX];
static int g_commands;

/* The commands the service applies itself: noted, and a play of the queue
   handed to the player, as the service hands it. */
static void on_command(uint32_t command, int32_t arg, const char* text)
{
    pthread_mutex_lock(&g_lock);
    g_command = command;
    g_arg = arg;
    snprintf(g_text, sizeof(g_text), "%s", text);
    g_commands++;
    pthread_mutex_unlock(&g_lock);
    if(command == QR_CMD_PLAY_QUEUE)
        player_request(g_player, command, arg);
}

/* The service's part of a status: the queue's length, and the downloads'
   number, which here counts the commands the service applied. */
static void on_status(struct qr_status* st)
{
    st->queue_length = QUEUE_LENGTH;
    pthread_mutex_lock(&g_lock);
    st->downloads_seq = (uint32_t)g_commands;
    pthread_mutex_unlock(&g_lock);
}

static void* run_server(void* arg)
{
    server_run(arg);
    return NULL;
}

/* Reads statuses until pred holds; 1 when it did. */
static int wait_status(struct client* c, int (*pred)(const struct qr_status*), struct qr_status* st)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        int r = client_poll(c, st);
        if(r < 0)
            return 0;
        if(r > 0 && pred(st))
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

/* Reads statuses until one shows n commands applied by the service; 1 when
   one did. */
static int wait_applied(struct client* c, uint32_t n, struct qr_status* st)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        int r = client_poll(c, st);
        if(r < 0)
            return 0;
        if(r > 0 && st->downloads_seq == n)
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static int any(const struct qr_status* st)
{
    (void)st;
    return 1;
}

static int playing(const struct qr_status* st)
{
    return st->state == QR_STATE_PLAYING;
}

static int stopped_after_play(const struct qr_status* st)
{
    return st->state == QR_STATE_STOPPED && st->position_ms == 0 && st->queue_index == 0;
}

static int volume_40(const struct qr_status* st)
{
    return st->volume == 40;
}

static int repeat_queue(const struct qr_status* st)
{
    return st->repeat == QR_REPEAT_QUEUE;
}

static int seeks_15_90(const struct qr_status* st)
{
    return st->seek_back_s == 15 && st->seek_forward_s == 90;
}

static int playback_set(const struct qr_status* st)
{
    return st->resume == 0 && st->volume_step == 12 && st->scrub_sound == QR_SCRUB_WIND;
}

int main(int argc, char** argv)
{
    const char* data = argc > 1 ? argv[1] : "tests/data";
    snprintf(g_socket, sizeof(g_socket), "/tmp/qr_server_%d.sock", (int)getpid());
    snprintf(g_track, sizeof(g_track), "%s/cbr44.mp3", data);
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 1000);

    struct server* srv;
    CHECK_EQ_INT(server_open(&srv, g_socket), 0);
    struct player_settings set = {70, QR_REPEAT_OFF,          QR_SEEK_STEP_DEFAULT, QR_SEEK_STEP_DEFAULT,
                                  1,  QR_VOLUME_STEP_DEFAULT, QR_SCRUB_WAVES};
    struct player_tracks tracks = {
        .count = queue_count,
        .open = queue_open,
        .close = queue_close,
        .interrupt = nothing_to_interrupt,
        .resume = nothing_to_interrupt,
    };
    CHECK_EQ_INT(player_create(&g_player, &set, &tracks, server_push, srv), 0);
    server_set_player(srv, g_player, on_settings);
    server_set_service(srv, on_command, on_status);
    pthread_t th;
    pthread_create(&th, NULL, run_server, srv);

    /* A client gets a status as soon as it connects, with the service's
       part. */
    struct client c;
    client_init(&c);
    CHECK_EQ_INT(client_connect(&c, g_socket), 0);
    struct qr_status st;
    CHECK(wait_status(&c, any, &st));
    CHECK_EQ_INT(st.magic, QR_MAGIC);
    CHECK_EQ_INT(st.state, QR_STATE_STOPPED);
    CHECK_EQ_INT(st.volume, 70);
    CHECK_EQ_INT(st.pid, getpid());
    CHECK_EQ_INT(st.queue_index, -1);
    CHECK_EQ_INT(st.queue_length, QUEUE_LENGTH);

    /* A play of the queue goes through the service, then the pushes follow
       the playback to its end. */
    uint32_t seq = st.seq;
    CHECK_EQ_INT(client_send(&c, QR_CMD_PLAY_QUEUE, 0, NULL), 0);
    CHECK(wait_status(&c, playing, &st));
    CHECK(st.seq > seq);
    CHECK_EQ_INT(st.queue_index, 0);
    CHECK_EQ_INT(st.queue_length, QUEUE_LENGTH);
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_commands, 1);
    CHECK_EQ_INT(g_command, QR_CMD_PLAY_QUEUE);
    CHECK_EQ_INT(g_arg, 0);
    pthread_mutex_unlock(&g_lock);
    CHECK(wait_status(&c, stopped_after_play, &st));

    /* Settings come back in the status and are saved. */
    CHECK_EQ_INT(client_send(&c, QR_CMD_VOLUME, 40, NULL), 0);
    CHECK(wait_status(&c, volume_40, &st));
    CHECK_EQ_INT(client_send(&c, QR_CMD_REPEAT, QR_REPEAT_QUEUE, NULL), 0);
    CHECK(wait_status(&c, repeat_queue, &st));
    pthread_mutex_lock(&g_lock);
    CHECK(g_saves >= 2);
    CHECK_EQ_INT(g_saved.volume, 40);
    CHECK_EQ_INT(g_saved.repeat, QR_REPEAT_QUEUE);
    pthread_mutex_unlock(&g_lock);

    /* The jumps: back in the low 16 bits, forward in the high ones; out of
       range, the pair is kept as it was. */
    CHECK_EQ_INT(st.seek_back_s, QR_SEEK_STEP_DEFAULT);
    CHECK_EQ_INT(client_send(&c, QR_CMD_SEEK_STEPS, 15 | 90 << 16, NULL), 0);
    CHECK(wait_status(&c, seeks_15_90, &st));
    CHECK_EQ_INT(client_send(&c, QR_CMD_SEEK_STEPS, 0 | 90 << 16, NULL), 0);
    CHECK_EQ_INT(client_send(&c, QR_CMD_SEEK_STEPS, 15 | (QR_SEEK_STEP_MAX + 1) << 16, NULL), 0);
    CHECK_EQ_INT(client_send(&c, QR_CMD_STATUS, 0, NULL), 0);
    CHECK(wait_status(&c, any, &st));
    CHECK(seeks_15_90(&st));
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_saved.seek_back_s, 15);
    CHECK_EQ_INT(g_saved.seek_forward_s, 90);
    pthread_mutex_unlock(&g_lock);

    /* The other playback settings: in the status, and saved. */
    CHECK_EQ_INT(st.resume, 1);
    CHECK_EQ_INT(st.scrub_sound, QR_SCRUB_WAVES);
    CHECK_EQ_INT(client_send(&c, QR_CMD_RESUME, 0, NULL), 0);
    CHECK_EQ_INT(client_send(&c, QR_CMD_VOLUME_STEP, 12, NULL), 0);
    CHECK_EQ_INT(client_send(&c, QR_CMD_SCRUB_SOUND, QR_SCRUB_WIND, NULL), 0);
    CHECK_EQ_INT(client_send(&c, QR_CMD_STATUS, 0, NULL), 0);
    CHECK(wait_status(&c, playback_set, &st));
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_saved.resume, 0);
    CHECK_EQ_INT(g_saved.volume_step, 12);
    CHECK_EQ_INT(g_saved.scrub_sound, QR_SCRUB_WIND);
    pthread_mutex_unlock(&g_lock);

    /* The service's other commands reach its handler with their argument
       and text, each followed by a status. */
    static const struct
    {
        uint32_t command;
        int32_t arg;
        const char* text;
    } kService[] = {{QR_CMD_DOWNLOAD, 0, "reciter:2"},
                    {QR_CMD_CANCEL, 0, "reciter:0"},
                    {QR_CMD_REPOSITORIES, 1, NULL},
                    {QR_CMD_WEB, 1, NULL},
                    {QR_CMD_LANG, 2, NULL}};
    for(int i = 0; i < (int)(sizeof(kService) / sizeof(kService[0])); i++)
    {
        CHECK_EQ_INT(client_send(&c, kService[i].command, kService[i].arg, kService[i].text), 0);
        CHECK(wait_applied(&c, (uint32_t)i + 2, &st));
        pthread_mutex_lock(&g_lock);
        CHECK_EQ_INT(g_command, kService[i].command);
        CHECK_EQ_INT(g_arg, kService[i].arg);
        CHECK(!strcmp(g_text, kService[i].text ? kService[i].text : ""));
        pthread_mutex_unlock(&g_lock);
    }

    /* A second client replaces the first, which is disconnected. */
    struct client c2;
    client_init(&c2);
    CHECK_EQ_INT(client_connect(&c2, g_socket), 0);
    CHECK(wait_status(&c2, any, &st));
    int lost = 0;
    for(int t = 0; t < TIMEOUT_US && !lost; t += STEP_US)
    {
        lost = client_poll(&c, &st) < 0;
        usleep(STEP_US);
    }
    CHECK(lost);
    CHECK_EQ_INT(client_send(&c2, QR_CMD_STATUS, 0, NULL), 0);
    CHECK(wait_status(&c2, any, &st));

    /* A text that fills its field without a NUL reaches the handler cut
       before its last byte. */
    int raw = net_connect(g_socket);
    CHECK(raw >= 0);
    struct qr_status pushed;
    CHECK_EQ_INT(net_recv_all(raw, &pushed, sizeof(pushed)), 0); /* the status on connection */
    struct qr_request rq;
    memset(&rq, 0, sizeof(rq));
    rq.magic = QR_MAGIC;
    rq.version = QR_VERSION;
    rq.command = QR_CMD_DOWNLOAD;
    memset(rq.text, 'x', sizeof(rq.text));
    CHECK_EQ_INT(net_send_all(raw, &rq, sizeof(rq)), 0);
    CHECK_EQ_INT(net_recv_all(raw, &pushed, sizeof(pushed)), 0);
    CHECK_EQ_INT(pushed.downloads_seq, 7);
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(strlen(g_text), QR_ARG_MAX - 1);
    pthread_mutex_unlock(&g_lock);

    /* A request of another protocol is refused: that client is dropped,
       the service goes on. */
    rq.magic = 0x12345678;
    CHECK_EQ_INT(net_send_all(raw, &rq, sizeof(rq)), 0);
    char sink[sizeof(struct qr_status) * 4];
    ssize_t n;
    while((n = recv(raw, sink, sizeof(sink), 0)) > 0)
    {
    }
    CHECK_EQ_INT(n, 0);
    close(raw);
    struct client c3;
    client_init(&c3);
    CHECK_EQ_INT(client_connect(&c3, g_socket), 0);
    CHECK(wait_status(&c3, any, &st));

    /* QUIT ends the server loop. */
    CHECK_EQ_INT(client_send(&c3, QR_CMD_QUIT, 0, NULL), 0);
    pthread_join(th, NULL);
    player_destroy(g_player);
    server_close(srv);
    client_close(&c2);
    client_close(&c3);
    CHECK(access(g_socket, F_OK) != 0);
    return check_report("test_server");
}
