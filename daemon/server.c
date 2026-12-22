#include "server.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "net.h"
#include "protocol.h"
#include "trace.h"

#define LISTEN_BACKLOG 4
/* After an accept() failure other than an interruption, before the next
   try: a persistent error must not spin the CPU. */
#define ACCEPT_RETRY_US 100000
/* Client threads alive at once: the current one, plus replaced ones still
   ending. A connection beyond that is refused. */
#define MAX_READERS 8
#define READER_STACK (64 * 1024)

struct server
{
    char path[256];
    int listen_fd;
    pthread_mutex_t lock;
    pthread_cond_t idle;      /* readers reached 0 */
    int client_fd;            /* the current client, -1 if none */
    int reader_fd[MAX_READERS]; /* descriptors of the live client threads, -1 for free slots */
    int readers;
    int quitting;
    uint32_t seq;
    struct player* player;
    player_settings_fn on_settings;
    server_command_fn on_command;
    server_status_fn on_status;
};

struct reader_arg
{
    struct server* s;
    int fd;
    int slot; /* in reader_fd */
};

int server_open(struct server** out, const char* path)
{
    struct server* s = calloc(1, sizeof(*s));
    if(!s)
        return -1;
    snprintf(s->path, sizeof(s->path), "%s", path);
    s->client_fd = -1;
    for(int i = 0; i < MAX_READERS; i++)
        s->reader_fd[i] = -1;
    s->listen_fd = net_listen(path, LISTEN_BACKLOG);
    if(s->listen_fd < 0)
    {
        trace("server: cannot listen on %s (errno %d)", path, errno);
        free(s);
        return -1;
    }
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->idle, NULL);
    *out = s;
    return 0;
}

void server_set_player(struct server* s, struct player* p, player_settings_fn on_settings)
{
    pthread_mutex_lock(&s->lock);
    s->player = p;
    s->on_settings = on_settings;
    pthread_mutex_unlock(&s->lock);
}

void server_set_service(struct server* s, server_command_fn on_command, server_status_fn on_status)
{
    pthread_mutex_lock(&s->lock);
    s->on_command = on_command;
    s->on_status = on_status;
    pthread_mutex_unlock(&s->lock);
}

void server_push(void* server)
{
    struct server* s = server;
    pthread_mutex_lock(&s->lock);
    struct player* p = s->player;
    server_status_fn on_status = s->on_status;
    pthread_mutex_unlock(&s->lock);
    if(!p)
        return;
    struct qr_status st;
    player_status(p, &st);
    if(on_status)
        on_status(&st);
    st.magic = QR_MAGIC;
    st.version = QR_VERSION;
    st.pid = (uint32_t)getpid();
    /* Sent under the lock: statuses from several threads never interleave
       on the stream. */
    pthread_mutex_lock(&s->lock);
    st.seq = ++s->seq;
    if(s->client_fd >= 0)
    {
        ssize_t n = send(s->client_fd, &st, sizeof(st), NET_MSG_DONTWAIT | NET_MSG_NOSIGNAL);
        if(n >= 0 && n < (ssize_t)sizeof(st))
        {
            /* Part of a status went out: the stream is out of step. The
               client is dropped; the app reconnects. */
            trace("server: client not reading, dropped");
            shutdown(s->client_fd, SHUT_RDWR);
            s->client_fd = -1;
        }
        /* EAGAIN: the app is busy, this status is skipped (the next one
           supersedes it). Other errors: the client is gone, its thread
           cleans up. */
    }
    pthread_mutex_unlock(&s->lock);
}

/* Wakes server_run() out of accept() by connecting to the socket. */
static void wake_accept(struct server* s)
{
    int fd = net_connect(s->path);
    if(fd >= 0)
        close(fd);
}

static void handle(struct server* s, const struct qr_request* rq)
{
    switch(rq->command)
    {
    case QR_CMD_STATUS:
        server_push(s);
        return;
    case QR_CMD_QUIT:
        trace("server: quit requested");
        pthread_mutex_lock(&s->lock);
        s->quitting = 1;
        pthread_mutex_unlock(&s->lock);
        wake_accept(s);
        return;
    case QR_CMD_PLAY_QUEUE:
    case QR_CMD_DOWNLOAD:
    case QR_CMD_CANCEL:
    case QR_CMD_REPOSITORIES:
    case QR_CMD_WEB:
    case QR_CMD_LANG:
    case QR_CMD_WEB_ADVANCED:
    case QR_CMD_FAVOURITE:
    case QR_CMD_DELETE:
    case QR_CMD_SELECTION:
    {
        pthread_mutex_lock(&s->lock);
        server_command_fn on_command = s->on_command;
        pthread_mutex_unlock(&s->lock);
        if(on_command)
            on_command(rq->command, rq->arg, rq->text);
        server_push(s);
        return;
    }
    case QR_CMD_TOGGLE_PAUSE:
    case QR_CMD_STOP:
    case QR_CMD_SEEK:
    case QR_CMD_SKIP:
    case QR_CMD_VOLUME:
    case QR_CMD_REPEAT:
    case QR_CMD_SEEK_STEPS:
    case QR_CMD_RESUME:
    case QR_CMD_VOLUME_STEP:
    case QR_CMD_SCRUB:
    case QR_CMD_SCRUB_SOUND:
    case QR_CMD_PLAY:
    case QR_CMD_PAUSE:
        break;
    default:
        trace("server: unknown command %u", rq->command);
        return;
    }
    player_request(s->player, rq->command, rq->arg);
    if(rq->command == QR_CMD_VOLUME || rq->command == QR_CMD_REPEAT || rq->command == QR_CMD_SEEK_STEPS ||
       rq->command == QR_CMD_RESUME || rq->command == QR_CMD_VOLUME_STEP || rq->command == QR_CMD_SCRUB_SOUND)
    {
        struct player_settings set;
        player_get_settings(s->player, &set);
        if(s->on_settings)
            s->on_settings(&set);
    }
}

static void* reader_main(void* arg)
{
    struct reader_arg a = *(struct reader_arg*)arg;
    free(arg);
    struct server* s = a.s;
    struct qr_request* rq = malloc(sizeof(*rq));
    while(rq && net_recv_all(a.fd, rq, sizeof(*rq)) == 0)
    {
        if(rq->magic != QR_MAGIC || rq->version != QR_VERSION)
        {
            trace("server: request of another version (magic 0x%x, version %u), client dropped", rq->magic,
                  rq->version);
            break;
        }
        rq->text[QR_ARG_MAX - 1] = 0;
        handle(s, rq);
        if(rq->command == QR_CMD_QUIT)
            break;
    }
    free(rq);
    /* The descriptor leaves the table and is closed under the lock: under
       that lock, a number in the table is always an open client socket,
       never one closed and maybe reused since. */
    pthread_mutex_lock(&s->lock);
    if(s->client_fd == a.fd)
        s->client_fd = -1;
    s->reader_fd[a.slot] = -1;
    close(a.fd);
    if(--s->readers == 0)
        pthread_cond_broadcast(&s->idle);
    pthread_mutex_unlock(&s->lock);
    return NULL;
}

void server_run(struct server* s)
{
    for(;;)
    {
        int fd = accept(s->listen_fd, NULL, NULL);
        pthread_mutex_lock(&s->lock);
        int quitting = s->quitting;
        pthread_mutex_unlock(&s->lock);
        if(quitting)
        {
            if(fd >= 0)
                close(fd);
            break;
        }
        if(fd < 0)
        {
            if(errno != EINTR && errno != ECONNABORTED)
            {
                trace("server: accept failed (errno %d)", errno);
                usleep(ACCEPT_RETRY_US);
            }
            continue;
        }
        pthread_mutex_lock(&s->lock);
        int slot = -1;
        for(int i = 0; i < MAX_READERS && slot < 0; i++)
            if(s->reader_fd[i] < 0)
                slot = i;
        if(slot < 0)
        {
            pthread_mutex_unlock(&s->lock);
            close(fd);
            trace("server: too many clients, connection refused");
            continue;
        }
        int old = s->client_fd;
        s->reader_fd[slot] = fd;
        s->client_fd = fd;
        s->readers++;
        /* The previous client's thread sees the end of its stream and ends.
           Its descriptor is still open here: threads close theirs under
           this lock. */
        if(old >= 0)
            shutdown(old, SHUT_RDWR);
        pthread_mutex_unlock(&s->lock);
        struct reader_arg* a = malloc(sizeof(*a));
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, READER_STACK);
        if(a)
        {
            a->s = s;
            a->fd = fd;
            a->slot = slot;
        }
        if(!a || pthread_create(&th, &attr, reader_main, a) != 0)
        {
            free(a);
            pthread_mutex_lock(&s->lock);
            if(s->client_fd == fd)
                s->client_fd = -1;
            s->reader_fd[slot] = -1;
            close(fd);
            if(--s->readers == 0)
                pthread_cond_broadcast(&s->idle);
            pthread_mutex_unlock(&s->lock);
            trace("server: no thread for the client");
        }
        pthread_attr_destroy(&attr);
        server_push(s);
    }
    pthread_mutex_lock(&s->lock);
    if(s->client_fd >= 0)
        shutdown(s->client_fd, SHUT_RDWR);
    while(s->readers > 0)
        pthread_cond_wait(&s->idle, &s->lock);
    pthread_mutex_unlock(&s->lock);
}

void server_close(struct server* s)
{
    if(!s)
        return;
    close(s->listen_fd);
    unlink(s->path);
    pthread_cond_destroy(&s->idle);
    pthread_mutex_destroy(&s->lock);
    free(s);
}
