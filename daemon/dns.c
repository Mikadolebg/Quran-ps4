#include "dns.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "clock.h"
#include "inet.h"
#include "trace.h"

#ifdef QR_PS4
/* libSceNet's resolver, which OpenOrbis declares without parameters. Its
   memory comes from a libnet pool, made once. */
#define RESOLVER_POOL_BYTES 4096
int sceNetPoolCreate(const char* name, int size, int flags);
int sceNetResolverCreate(const char* name, int pool, int flags);
int sceNetResolverStartNtoa(int resolver, const char* host, uint32_t* addr, int timeout, int retry, int flags);
int sceNetResolverDestroy(int resolver);
#else
#include <netdb.h>
#include <netinet/in.h>
#endif

const uint32_t dns_public[DNS_PUBLIC_COUNT] = {0x01010101u, 0x09090909u, 0x08080808u};

#define DNS_PORT       53
#define DNS_HEADER     12
#define DNS_MAX_NAME   253
#define DNS_MAX_LABEL  63
#define DNS_TYPE_A     1
#define DNS_CLASS_IN   1
#define DNS_FLAG_RD    0x0100 /* recursion desired */
#define DNS_FLAG_QR    0x8000 /* a response */
#define DNS_FLAG_TC    0x0200 /* truncated */
#define DNS_MAX_UDP    512

static uint16_t be16(const uint8_t* p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

/* "a.b.c.d" with each part 0 to 255 and nothing else: 1. */
static int ipv4_literal(const char* s, uint32_t* ip)
{
    uint32_t v = 0;
    for(int part = 0; part < 4; part++)
    {
        if(*s < '0' || *s > '9')
            return 0;
        unsigned n = 0, digits = 0;
        while(*s >= '0' && *s <= '9' && digits < 4)
        {
            n = n * 10 + (unsigned)(*s++ - '0');
            digits++;
        }
        if(n > 255 || digits > 3)
            return 0;
        v = v << 8 | n;
        if(part < 3 && *s++ != '.')
            return 0;
    }
    if(*s)
        return 0;
    *ip = v;
    return 1;
}

size_t dns_query(uint8_t* out, size_t cap, const char* host, uint16_t id)
{
    size_t hl = strlen(host);
    if(!hl || hl > DNS_MAX_NAME || cap < DNS_HEADER + hl + 2 + 4)
        return 0;
    memset(out, 0, DNS_HEADER);
    out[0] = (uint8_t)(id >> 8);
    out[1] = (uint8_t)id;
    out[2] = DNS_FLAG_RD >> 8;
    out[5] = 1; /* one question */
    size_t at = DNS_HEADER;
    for(const char* label = host; *label;)
    {
        const char* dot = strchr(label, '.');
        size_t n = dot ? (size_t)(dot - label) : strlen(label);
        if(!n || n > DNS_MAX_LABEL)
            return 0;
        out[at++] = (uint8_t)n;
        memcpy(out + at, label, n);
        at += n;
        label += n;
        if(*label)
            label++; /* the dot; a trailing dot ends the name as well */
    }
    out[at++] = 0;
    out[at++] = 0;
    out[at++] = DNS_TYPE_A;
    out[at++] = 0;
    out[at++] = DNS_CLASS_IN;
    return at;
}

/* Skips the name at *at: its labels up to the empty one, or to a pointer
   to an earlier name. 0, or -1 past the end. */
static int skip_name(const uint8_t* msg, size_t len, size_t* at)
{
    for(int labels = 0; labels < 128; labels++)
    {
        if(*at >= len)
            return -1;
        uint8_t n = msg[*at];
        if((n & 0xc0) == 0xc0)
        {
            if(*at + 2 > len)
                return -1;
            *at += 2;
            return 0;
        }
        if(n & 0xc0)
            return -1;
        *at += 1u + n;
        if(!n)
            return 0;
    }
    return -1;
}

int dns_answer(const uint8_t* msg, size_t len, uint16_t id, uint32_t* ip)
{
    if(len < DNS_HEADER || be16(msg) != id)
        return -1;
    uint16_t flags = be16(msg + 2);
    if(!(flags & DNS_FLAG_QR) || (flags & DNS_FLAG_TC) || (flags & 0x000f) != 0)
        return -1;
    unsigned questions = be16(msg + 4), answers = be16(msg + 6);
    size_t at = DNS_HEADER;
    for(unsigned i = 0; i < questions; i++)
    {
        if(skip_name(msg, len, &at) != 0 || at + 4 > len)
            return -1;
        at += 4;
    }
    for(unsigned i = 0; i < answers; i++)
    {
        if(skip_name(msg, len, &at) != 0 || at + 10 > len)
            return -1;
        uint16_t type = be16(msg + at), cls = be16(msg + at + 2), rdlen = be16(msg + at + 8);
        at += 10;
        if(at + rdlen > len)
            return -1;
        if(type == DNS_TYPE_A && cls == DNS_CLASS_IN && rdlen == 4)
        {
            *ip = (uint32_t)msg[at] << 24 | (uint32_t)msg[at + 1] << 16 | (uint32_t)msg[at + 2] << 8 | msg[at + 3];
            return 0;
        }
        at += rdlen; /* a CNAME before the address, for one */
    }
    return -1;
}

/* Asks the resolver at server (host order) over UDP: 0, or -1. */
static int ask_public(uint32_t server, const char* host, uint32_t* ip, int timeout_ms)
{
    uint8_t q[DNS_MAX_UDP], r[DNS_MAX_UDP];
    uint16_t id = (uint16_t)((uint32_t)clock_now_ms() * 2654435761u >> 7);
    size_t qn = dns_query(q, sizeof(q), host, id);
    if(!qn)
        return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if(fd < 0)
        return -1;
    struct inet_addr4 a;
    inet_addr_set(&a, server, DNS_PORT);
    int rc = -1;
    if(connect(fd, (struct sockaddr*)&a, sizeof(a)) == 0 && send(fd, q, qn, 0) == (ssize_t)qn)
    {
        long long deadline = clock_now_ms() + timeout_ms;
        for(long long left = timeout_ms; rc != 0 && left > 0; left = deadline - clock_now_ms())
        {
            if(inet_wait(fd, 0, left) <= 0)
                break;
            ssize_t n = recv(fd, r, sizeof(r), 0);
            if(n <= 0)
                break;
            rc = dns_answer(r, (size_t)n, id, ip); /* a stray answer is skipped */
        }
    }
    close(fd);
    return rc;
}

#ifdef QR_PS4
static int g_pool = -1;

static void make_pool(void)
{
    g_pool = sceNetPoolCreate("quran", RESOLVER_POOL_BYTES, 0);
    if(g_pool < 0)
        trace("dns: no libnet pool (0x%x)", (unsigned)g_pool);
}
#endif

/* The console's own resolver (the host's in tests): 0, or -1. */
static int ask_system(const char* host, uint32_t* ip)
{
#ifdef QR_PS4
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, make_pool);
    if(g_pool < 0)
        return -1;
    int rid = sceNetResolverCreate("quran", g_pool, 0);
    if(rid < 0)
        return -1;
    uint32_t addr = 0; /* network order */
    int rc = sceNetResolverStartNtoa(rid, host, &addr, 0, 0, 0);
    sceNetResolverDestroy(rid);
    if(rc < 0 || !addr)
        return -1;
    *ip = inet_order32(addr);
    return 0;
#else
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if(getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
        return -1;
    *ip = inet_order32(((struct sockaddr_in*)res->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(res);
    return 0;
#endif
}

/* The names resolved lately: a download asks again every few megabytes,
   and the console's resolver cannot be interrupted while it waits. */
#define CACHE_SIZE 16
#define CACHE_MS   (10 * 60 * 1000)

static struct
{
    char host[DNS_MAX_NAME + 1];
    uint32_t ip;
    long long until;
} g_cache[CACHE_SIZE];
static pthread_mutex_t g_cache_lock = PTHREAD_MUTEX_INITIALIZER;

static int cached(const char* host, uint32_t* ip)
{
    int found = 0;
    long long now = clock_now_ms();
    pthread_mutex_lock(&g_cache_lock);
    for(int i = 0; i < CACHE_SIZE && !found; i++)
        if(g_cache[i].until > now && !strcmp(g_cache[i].host, host))
        {
            *ip = g_cache[i].ip;
            found = 1;
        }
    pthread_mutex_unlock(&g_cache_lock);
    return found;
}

static void remember(const char* host, uint32_t ip)
{
    if(strlen(host) > DNS_MAX_NAME)
        return;
    long long now = clock_now_ms();
    pthread_mutex_lock(&g_cache_lock);
    int slot = 0;
    for(int i = 0; i < CACHE_SIZE; i++)
    {
        if(!strcmp(g_cache[i].host, host))
        {
            slot = i;
            break;
        }
        if(g_cache[i].until < g_cache[slot].until)
            slot = i;
    }
    snprintf(g_cache[slot].host, sizeof(g_cache[slot].host), "%s", host);
    g_cache[slot].ip = ip;
    g_cache[slot].until = now + CACHE_MS;
    pthread_mutex_unlock(&g_cache_lock);
}

void dns_forget(const char* host)
{
    pthread_mutex_lock(&g_cache_lock);
    for(int i = 0; i < CACHE_SIZE; i++)
        if(!strcmp(g_cache[i].host, host))
            g_cache[i].until = 0;
    pthread_mutex_unlock(&g_cache_lock);
}

int dns_resolve(const char* host, uint32_t* ip, int timeout_ms)
{
    if(ipv4_literal(host, ip) || cached(host, ip))
        return 0;
    if(ask_system(host, ip) == 0)
    {
        remember(host, *ip);
        return 0;
    }
    int each = timeout_ms / DNS_PUBLIC_COUNT;
    for(int i = 0; i < DNS_PUBLIC_COUNT; i++)
        if(ask_public(dns_public[i], host, ip, each) == 0)
        {
            trace("dns: %s through a public resolver (the console's failed)", host);
            remember(host, *ip);
            return 0;
        }
    trace("dns: %s not resolved", host);
    return -1;
}
