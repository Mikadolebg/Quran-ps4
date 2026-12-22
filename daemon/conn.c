#include "conn.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/net_sockets.h>
#include <mbedtls/platform.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "clock.h"
#include "dns.h"
#include "inet.h"
#include "trace.h"

/* Waits use select() (common/inet.h) and never errno's value: the
   console's kernel gives FreeBSD's numbers, the OpenOrbis headers Linux's
   for most of them. errno is only traced. */

struct conn
{
    int fd;
    int way; /* how it was opened: enum way */
    int tls;
    mbedtls_ssl_context ssl;
    long long deadline; /* of the read or write under way, clock_now_ms() */
    struct conn_slot* slot;
};

static mbedtls_ssl_config g_conf;
static mbedtls_x509_crt g_roots;

/* ------------------------------------------------------------------ */
/* Random bytes                                                        */

#ifdef QR_PS4
/* FreeBSD's kern.arandom, in the console's kernels (10.50 to 14.02):
   at most 256 bytes a call. OpenOrbis declares no sysctl(). */
#define SYSCTL_CTL_KERN  1
#define SYSCTL_KERN_ARND 37
#define ARND_MAX         256
int sysctl(const int* name, unsigned int namelen, void* oldp, size_t* oldlenp, const void* newp, size_t newlen);

static int kernel_random(unsigned char* out, size_t len)
{
    while(len)
    {
        int mib[2] = {SYSCTL_CTL_KERN, SYSCTL_KERN_ARND};
        size_t n = len < ARND_MAX ? len : ARND_MAX;
        if(sysctl(mib, 2, out, &n, NULL, 0) != 0 || n == 0)
            return -1;
        out += n;
        len -= n;
    }
    return 0;
}
#else
#include <sys/random.h>

static int kernel_random(unsigned char* out, size_t len)
{
    while(len)
    {
        ssize_t n = getrandom(out, len, 0);
        if(n < 0 && errno == EINTR)
            continue;
        if(n <= 0)
            return -1;
        out += n;
        len -= (size_t)n;
    }
    return 0;
}
#endif

/* The entropy source of Mbed TLS (MBEDTLS_PSA_DRIVER_GET_ENTROPY). */
int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t* estimate_bits, unsigned char* output,
                                 size_t output_size)
{
    (void)flags;
    if(kernel_random(output, output_size) != 0)
    {
        trace("conn: no random bytes from the kernel");
        return PSA_ERROR_INSUFFICIENT_ENTROPY;
    }
    *estimate_bits = 8 * output_size;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Slots                                                               */

void conn_slot_init(struct conn_slot* s)
{
    pthread_mutex_init(&s->lock, NULL);
    s->fd = -1;
    s->aborted = 0;
}

void conn_slot_reset(struct conn_slot* s)
{
    pthread_mutex_lock(&s->lock);
    s->aborted = 0;
    pthread_mutex_unlock(&s->lock);
}

void conn_abort(struct conn_slot* s)
{
    pthread_mutex_lock(&s->lock);
    s->aborted = 1;
    if(s->fd >= 0)
        shutdown(s->fd, SHUT_RDWR);
    pthread_mutex_unlock(&s->lock);
}

/* Registers fd: 0, or -1 when the slot was aborted. */
static int slot_enter(struct conn_slot* s, int fd)
{
    if(!s)
        return 0;
    pthread_mutex_lock(&s->lock);
    int aborted = s->aborted;
    if(!aborted)
        s->fd = fd;
    pthread_mutex_unlock(&s->lock);
    return aborted ? -1 : 0;
}

static void slot_leave(struct conn_slot* s)
{
    if(!s)
        return;
    pthread_mutex_lock(&s->lock);
    s->fd = -1;
    pthread_mutex_unlock(&s->lock);
}

int conn_slot_aborted(struct conn_slot* s)
{
    if(!s)
        return 0;
    pthread_mutex_lock(&s->lock);
    int aborted = s->aborted;
    pthread_mutex_unlock(&s->lock);
    return aborted;
}

/* ------------------------------------------------------------------ */
/* TCP                                                                 */

/* Waits for events on fd until deadline: 1 when they came, 0 when the
   time is over, -1 on an error. */
static int wait_fd(int fd, int writing, long long deadline)
{
    for(;;)
    {
        long long left = deadline - clock_now_ms();
        if(left <= 0)
            return 0;
        int n = inet_wait(fd, writing, left);
        if(n >= 0)
            return n;
        if(errno != EINTR) /* 4 for both kernels */
            return -1;
    }
}

/* The ways a connection is opened, tried in this order until one works;
   the first that worked is tried first after. The console's first test
   (2026-12-22) had every connect() fail within milliseconds, with no
   detail: each way says why it failed. */
enum way
{
    WAY_NONBLOCKING, /* connect() without blocking, select() for its end */
    WAY_BLOCKING,    /* connect() that blocks until it ends */
#ifdef QR_PS4
    WAY_SCE,         /* sceNetSocket() and sceNetConnect(), Sony's library */
#endif
    WAY_COUNT
};

static const char* const kWays[WAY_COUNT] = {"non-blocking", "blocking",
#ifdef QR_PS4
                                             "libSceNet"
#endif
};

static int g_way; /* the one that worked last; atomic */

/* fd without blocking (on 1) or blocking again (on 0): 0, or -1. The
   console refuses fcntl(F_SETFL) on the service's sockets (EACCES, test
   of 2026-12-22): Sony's SO_NBIO option then, as libSceNet sets it. */
static int set_nonblocking(int fd, int on)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags >= 0 && fcntl(fd, F_SETFL, on ? flags | INET_O_NONBLOCK : flags & ~INET_O_NONBLOCK) == 0)
        return 0;
#ifdef QR_PS4
    if(setsockopt(fd, INET_SOL_SOCKET, INET_SO_NBIO, &on, sizeof(on)) == 0)
        return 0;
#endif
    return -1;
}

#ifdef QR_PS4
/* libSceNet: its sockets are descriptors of the kernel; its errors are
   0x80410100 plus errno. Declared here: <orbis/Net.h> clashes with the
   BSD headers. */
int sceNetSocket(const char* name, int family, int type, int protocol);
int sceNetConnect(int s, const void* addr, uint32_t len);
int sceNetSocketClose(int s);
#endif

static void close_socket(int fd, int way)
{
#ifdef QR_PS4
    if(way == WAY_SCE)
    {
        sceNetSocketClose(fd);
        return;
    }
#endif
    (void)way;
    close(fd);
}

/* A connected socket by one way: fd, or -1 with the reason traced. */
static int open_way(int way, const struct inet_addr4* a, int timeout_ms, struct conn_slot* slot)
{
#ifdef QR_PS4
    int fd = way == WAY_SCE ? sceNetSocket("quran", AF_INET, SOCK_STREAM, 0) : socket(AF_INET, SOCK_STREAM, 0);
#else
    int fd = socket(AF_INET, SOCK_STREAM, 0);
#endif
    if(fd < 0)
    {
        trace("conn: %s: no socket (0x%x, errno %d)", kWays[way], (unsigned)fd, errno);
        return -1;
    }
    if(slot_enter(slot, fd) != 0)
    {
        close_socket(fd, way);
        return -1;
    }
    int ok = 0;
    if(way == WAY_NONBLOCKING)
    {
        ok = set_nonblocking(fd, 1) == 0;
        if(!ok)
            trace("conn: %s: refused (errno %d)", kWays[way], errno);
        if(ok && connect(fd, (const struct sockaddr*)a, sizeof(*a)) != 0)
        {
            /* In progress, or failed: the wait, then SO_ERROR, tell which. */
            int connect_errno = errno, err = 0, got = -1;
            socklen_t el = sizeof(err);
            int w = wait_fd(fd, 1, clock_now_ms() + timeout_ms);
            if(w == 1)
                got = getsockopt(fd, INET_SOL_SOCKET, INET_SO_ERROR, &err, &el);
            ok = w == 1 && got == 0 && err == 0;
            if(!ok)
                trace("conn: %s: connect errno %d, wait %d (errno %d), SO_ERROR %d (getsockopt %d)", kWays[way],
                      connect_errno, w, w < 0 ? errno : 0, err, got);
        }
        if(ok)
            ok = set_nonblocking(fd, 0) == 0;
    }
#ifdef QR_PS4
    else if(way == WAY_SCE)
    {
        int rc = sceNetConnect(fd, a, sizeof(*a));
        ok = rc == 0;
        if(!ok)
            trace("conn: %s: sceNetConnect 0x%x", kWays[way], (unsigned)rc);
    }
#endif
    else
    {
        ok = connect(fd, (const struct sockaddr*)a, sizeof(*a)) == 0;
        if(!ok)
            trace("conn: %s: connect errno %d", kWays[way], errno);
    }
    if(ok && conn_slot_aborted(slot))
        ok = 0;
    if(!ok)
    {
        slot_leave(slot);
        close_socket(fd, way);
        return -1;
    }
    return fd;
}

/* A TCP connection to ip:port within timeout_ms: fd, or -1, and the way
   in *way. The socket is left blocking: every read and write waits in
   select() first. */
static int tcp_connect(uint32_t ip, int port, int timeout_ms, struct conn_slot* slot, int* way)
{
    struct inet_addr4 a;
    inet_addr_set(&a, ip, port);
    int first = __atomic_load_n(&g_way, __ATOMIC_RELAXED);
    for(int i = 0; i < WAY_COUNT && !conn_slot_aborted(slot); i++)
    {
        int w = (first + i) % WAY_COUNT;
        int fd = open_way(w, &a, timeout_ms, slot);
        if(fd < 0)
            continue;
        if(w != first)
        {
            trace("conn: connections open %s from now on", kWays[w]);
            __atomic_store_n(&g_way, w, __ATOMIC_RELAXED);
        }
        *way = w;
        return fd;
    }
    return -1;
}

static long raw_read(struct conn* c, void* buf, size_t len)
{
    for(;;)
    {
        int w = wait_fd(c->fd, 0, c->deadline);
        if(w <= 0)
        {
            if(w < 0)
                trace("conn: %s: wait to read failed (errno %d)", kWays[c->way], errno);
            return w == 0 ? CONN_TIMEOUT : CONN_ERROR;
        }
        ssize_t n = recv(c->fd, buf, len, 0);
        if(n >= 0)
            return conn_slot_aborted(c->slot) ? CONN_ERROR : (long)n;
        if(errno != EINTR)
        {
            trace("conn: %s: recv failed (errno %d)", kWays[c->way], errno);
            return CONN_ERROR;
        }
    }
}

static long raw_write(struct conn* c, const void* buf, size_t len)
{
    for(;;)
    {
        int w = wait_fd(c->fd, 1, c->deadline);
        if(w <= 0)
        {
            if(w < 0)
                trace("conn: %s: wait to write failed (errno %d)", kWays[c->way], errno);
            return w == 0 ? CONN_TIMEOUT : CONN_ERROR;
        }
        ssize_t n = send(c->fd, buf, len, INET_MSG_NOSIGNAL);
        if(n > 0)
            return (long)n;
        if(n < 0 && errno == EINTR)
            continue;
        trace("conn: %s: send failed (%ld, errno %d)", kWays[c->way], (long)n, errno);
        return CONN_ERROR;
    }
}

/* ------------------------------------------------------------------ */
/* TLS                                                                 */

static int bio_send(void* ctx, const unsigned char* buf, size_t len)
{
    long n = raw_write(ctx, buf, len);
    return n > 0 ? (int)n : n == CONN_TIMEOUT ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int bio_recv(void* ctx, unsigned char* buf, size_t len)
{
    long n = raw_read(ctx, buf, len);
    return n >= 0 ? (int)n : n == CONN_TIMEOUT ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_RECV_FAILED;
}

int conn_global_init(const char* roots_pem, size_t len)
{
    psa_status_t st = psa_crypto_init();
    if(st != PSA_SUCCESS)
    {
        trace("conn: crypto not started (%d)", (int)st);
        return -1;
    }
    mbedtls_x509_crt_init(&g_roots);
    mbedtls_ssl_config_init(&g_conf);
    /* Mbed TLS reads PEM from a buffer whose length counts its NUL. */
    char* pem = malloc(len + 1);
    if(!pem)
        return -1;
    memcpy(pem, roots_pem, len);
    pem[len] = 0;
    int skipped = mbedtls_x509_crt_parse(&g_roots, (const unsigned char*)pem, len + 1);
    free(pem);
    int count = 0;
    for(const mbedtls_x509_crt* c = &g_roots; c && c->raw.len; c = c->next)
        count++;
    trace("conn: %d trusted roots (%d skipped)", count, skipped > 0 ? skipped : 0);
    int rc;
    if(skipped < 0 || !count ||
       (rc = mbedtls_ssl_config_defaults(&g_conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT)) != 0)
    {
        trace("conn: TLS not ready (roots -0x%04x)", (unsigned)(skipped < 0 ? -skipped : 0));
        return -1;
    }
    mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&g_conf, &g_roots, NULL);
    return 0;
}

static int tls_handshake(struct conn* c, const char* host, int timeout_ms)
{
    mbedtls_ssl_init(&c->ssl);
    c->tls = 1;
    c->deadline = clock_now_ms() + timeout_ms;
    int rc = mbedtls_ssl_setup(&c->ssl, &g_conf);
    if(rc == 0)
        rc = mbedtls_ssl_set_hostname(&c->ssl, host);
    if(rc == 0)
    {
        mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);
        rc = mbedtls_ssl_handshake(&c->ssl);
    }
    if(rc == 0)
        return 0;
    uint32_t flags = mbedtls_ssl_get_verify_result(&c->ssl);
    if(rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && flags)
    {
        char why[256];
        mbedtls_x509_crt_verify_info(why, sizeof(why), "", flags);
        for(char* p = why; *p; p++)
            if(*p == '\n')
                *p = ' ';
        trace("conn: %s's certificate refused: %s", host, why);
    }
    else
        trace("conn: TLS with %s failed (-0x%04x)", host, (unsigned)-rc);
    return -1;
}

/* ------------------------------------------------------------------ */
/* Connections                                                         */

/* A step of conn_open() that took long, as the console showed waits of
   20 s without a trace (2026-12-22). */
#define SLOW_MS 3000

struct conn* conn_open(const char* host, int port, int tls, int timeout_ms, struct conn_slot* slot, int* why)
{
    uint32_t ip;
    long long t0 = clock_now_ms();
    if(dns_resolve(host, &ip, timeout_ms) != 0)
    {
        *why = CONN_FAIL_NAME;
        return NULL;
    }
    long long t1 = clock_now_ms();
    struct conn* c = calloc(1, sizeof(*c));
    if(!c)
    {
        *why = CONN_FAIL_MEMORY;
        return NULL;
    }
    c->slot = slot;
    c->fd = tcp_connect(ip, port, timeout_ms, slot, &c->way);
    if(c->fd < 0)
    {
        *why = conn_slot_aborted(slot) ? CONN_FAIL_ABORTED : CONN_FAIL_CONNECT;
        if(*why == CONN_FAIL_CONNECT)
        {
            char text[16];
            inet_ip_text(ip, text, sizeof(text));
            trace("conn: %s (%s) port %d not reached", host, text, port);
            dns_forget(host);
        }
        free(c);
        return NULL;
    }
    long long t2 = clock_now_ms();
    if(tls && tls_handshake(c, host, timeout_ms) != 0)
    {
        *why = conn_slot_aborted(slot) ? CONN_FAIL_ABORTED : CONN_FAIL_TLS;
        conn_close(c);
        return NULL;
    }
    long long t3 = clock_now_ms();
    if(t3 - t0 >= SLOW_MS)
        trace("conn: %s slow: name %lld ms, connection %lld ms (%s), TLS %lld ms", host, t1 - t0, t2 - t1,
              kWays[c->way], t3 - t2);
    return c;
}

long conn_read(struct conn* c, void* buf, size_t len, int timeout_ms)
{
    c->deadline = clock_now_ms() + timeout_ms;
    if(!c->tls)
        return raw_read(c, buf, len);
    for(;;)
    {
        int rc = mbedtls_ssl_read(&c->ssl, buf, len);
        if(rc > 0)
            return rc;
        if(rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || rc == MBEDTLS_ERR_SSL_CONN_EOF)
            return 0;
        if(rc == MBEDTLS_ERR_SSL_TIMEOUT)
            return CONN_TIMEOUT;
        /* A record without data for the caller (a TLS 1.3 session ticket,
           for one): read on. */
        if(rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
            return CONN_ERROR;
    }
}

int conn_write(struct conn* c, const void* buf, size_t len, int timeout_ms)
{
    c->deadline = clock_now_ms() + timeout_ms;
    const unsigned char* p = buf;
    while(len)
    {
        long n;
        if(c->tls)
        {
            int rc = mbedtls_ssl_write(&c->ssl, p, len);
            n = rc > 0 ? rc : rc == MBEDTLS_ERR_SSL_TIMEOUT ? CONN_TIMEOUT : CONN_ERROR;
        }
        else
            n = raw_write(c, p, len);
        if(n < 0)
            return (int)n;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

void conn_close(struct conn* c)
{
    if(!c)
        return;
    if(c->tls)
        mbedtls_ssl_free(&c->ssl);
    slot_leave(c->slot);
    close_socket(c->fd, c->way);
    free(c);
}
