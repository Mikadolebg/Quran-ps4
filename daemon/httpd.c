#include "httpd.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "clock.h"
#include "inet.h"
#include "jbuf.h"
#include "net.h"
#include "trace.h"

/* After the alert, the rest of the hello is read and dropped until the
   browser closes: a socket closed with unread data resets the connection,
   which can discard the alert before the browser reads it. */
#define TLS_DRAIN_MS  1000
#define TLS_DRAIN_MAX 16384

static const char* reason(int code)
{
    switch(code)
    {
    case 200: return "OK";
    case 204: return "No Content";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 414: return "URI Too Long";
    case 431: return "Request Header Fields Too Large";
    default: return "Internal Server Error";
    }
}

/* cache: the Cache-Control value; etag, when not NULL, the answer's. */
static void respond(int fd, int code, const char* type, const char* cache, const char* etag, const char* body,
                    size_t len)
{
    /* A 204 or a 304 has no body, and so no length (RFC 9110). */
    char length[48] = "", tag[64] = "";
    if(code != 204 && code != 304)
        snprintf(length, sizeof(length), "Content-Length: %zu\r\n", len);
    if(etag)
        snprintf(tag, sizeof(tag), "ETag: %s\r\n", etag);
    char head[512];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\n"
                     "%s"
                     "%s%s%s"
                     "Cache-Control: %s\r\n"
                     "%s"
                     "X-Content-Type-Options: nosniff\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Connection: close\r\n\r\n",
                     code, reason(code), length, type ? "Content-Type: " : "", type ? type : "", type ? "\r\n" : "",
                     cache, tag);
    if(n > 0 && n < (int)sizeof(head) && net_send_all(fd, head, (size_t)n) == 0 && len && code != 304)
        net_send_all(fd, body, len);
}

void httpd_respond(int fd, int code, const char* type, const char* body, size_t len)
{
    respond(fd, code, type, "no-store", NULL, body, len);
}

void httpd_respond_tagged(int fd, const char* head, const char* type, const char* etag, const char* body,
                          size_t len)
{
    char want[160];
    int rc = httpd_header(head, "If-None-Match", want, sizeof(want));
    int same = rc == 0 && (strstr(want, etag) != NULL || !strcmp(want, "*"));
    respond(fd, same ? 304 : 200, type, "no-cache", etag, body, len);
}

void httpd_respond_code(int fd, int code)
{
    httpd_respond(fd, code, NULL, NULL, 0);
}

void httpd_respond_jbuf(int fd, int code, const char* type, struct jbuf* b)
{
    httpd_respond(fd, b->failed ? 500 : code, type, b->p, b->failed ? 0 : b->n);
    free(b->p);
}

int httpd_peek_first(int fd)
{
    unsigned char b;
    inet_recv_timeout(fd, HTTPD_HEAD_TIMEOUT_MS);
    for(;;)
    {
        ssize_t n = recv(fd, &b, 1, MSG_PEEK);
        if(n == 1)
            return b;
        if(n < 0 && errno == EINTR)
            continue;
        return n < 0 && errno == EAGAIN ? HTTPD_HEAD_LATE : HTTPD_PEEK_GONE;
    }
}

/* Up to len bytes within timeout_ms: their count, 0 at the end of the
   stream, HTTPD_HEAD_LATE, or -1 on an error. */
static int read_some(int fd, char* buf, size_t len, int timeout_ms)
{
    inet_recv_timeout(fd, timeout_ms > 0 ? timeout_ms : 1);
    for(;;)
    {
        ssize_t n = recv(fd, buf, len, 0);
        if(n >= 0)
            return (int)n;
        if(errno == EINTR)
            continue;
        return errno == EAGAIN ? HTTPD_HEAD_LATE : -1;
    }
}

int httpd_read_head(int fd, char* buf, size_t cap, size_t* got)
{
    long long deadline = clock_now_ms() + HTTPD_HEAD_TIMEOUT_MS;
    size_t n = 0;
    while(n + 1 < cap)
    {
        long long left = deadline - clock_now_ms();
        if(left <= 0)
            return HTTPD_HEAD_LATE;
        int some = read_some(fd, buf + n, cap - 1 - n, (int)left);
        if(some == HTTPD_HEAD_LATE)
            return HTTPD_HEAD_LATE;
        if(some <= 0)
            return HTTPD_HEAD_GONE;
        /* The blank line may straddle two reads. */
        size_t from = n > 3 ? n - 3 : 0;
        n += (size_t)some;
        buf[n] = 0;
        char* end = strstr(buf + from, "\r\n\r\n");
        if(end)
        {
            end[2] = 0;
            *got = n;
            return (int)(end + 2 - buf);
        }
    }
    return HTTPD_HEAD_TOO_BIG;
}

char* httpd_read_body(int fd, const char* head, int head_len, size_t got, size_t max, size_t* len, int* code)
{
    char value[24];
    char* end;
    errno = 0;
    if(httpd_header(head, "Content-Length", value, sizeof(value)) != 0 || value[0] < '0' || value[0] > '9')
    {
        *code = 411;
        return NULL;
    }
    unsigned long long want = strtoull(value, &end, 10);
    if(errno || *end)
    {
        *code = 400;
        return NULL;
    }
    if(want > max)
    {
        *code = 413;
        return NULL;
    }
    char* body = malloc((size_t)want + 1);
    if(!body)
    {
        *code = 500;
        return NULL;
    }
    /* What came with the head, after its blank line. */
    size_t start = (size_t)head_len + 2, n = got > start ? got - start : 0;
    if(n > want)
        n = (size_t)want;
    memcpy(body, head + start, n);
    long long deadline = clock_now_ms() + HTTPD_HEAD_TIMEOUT_MS;
    while(n < want)
    {
        long long left = deadline - clock_now_ms();
        int some = left > 0 ? read_some(fd, body + n, (size_t)want - n, (int)left) : HTTPD_HEAD_LATE;
        if(some <= 0)
        {
            free(body);
            *code = some == HTTPD_HEAD_LATE ? 408 : 0;
            return NULL;
        }
        n += (size_t)some;
    }
    body[n] = 0;
    *len = n;
    return body;
}

int httpd_header(const char* head, const char* name, char* out, size_t len)
{
    size_t nl = strlen(name);
    for(const char* line = strstr(head, "\r\n"); line && line[2]; line = strstr(line + 2, "\r\n"))
    {
        const char* s = line + 2;
        if(strncasecmp(s, name, nl) != 0 || s[nl] != ':')
            continue;
        s += nl + 1;
        while(*s == ' ' || *s == '\t')
            s++;
        size_t n = strcspn(s, "\r\n");
        if(n >= len)
            return -2;
        memcpy(out, s, n);
        out[n] = 0;
        return 0;
    }
    return -1;
}

int httpd_request_line(const char* head, char* method, size_t method_len, char* target, size_t target_len)
{
    size_t line = strcspn(head, "\r\n");
    size_t m = strcspn(head, " ");
    if(m == 0 || m >= method_len || m >= line)
        return 400;
    const char* t = head + m + 1;
    size_t tl = strcspn(t, " \r\n");
    if(tl == 0 || t[tl] != ' ' || strncmp(t + tl + 1, "HTTP/", 5) != 0)
        return 400;
    if(tl >= target_len)
        return 414;
    memcpy(method, head, m);
    method[m] = 0;
    memcpy(target, t, tl);
    target[tl] = 0;
    return 0;
}

int httpd_origin_allowed(const char* head, const char* host)
{
    char origin[160];
    int rc = httpd_header(head, "Origin", origin, sizeof(origin));
    if(rc == -1)
        return 1;
    static const char kScheme[] = "http://";
    return rc == 0 && !strncmp(origin, kScheme, sizeof(kScheme) - 1) && !strcasecmp(origin + sizeof(kScheme) - 1, host);
}

int httpd_host_allowed(const char* host)
{
    if(!strncasecmp(host, "localhost", 9) && (host[9] == 0 || host[9] == ':'))
        return 1;
    if(!host[0])
        return 0;
    for(const char* c = host; *c; c++)
        if(!((*c >= '0' && *c <= '9') || *c == '.' || *c == ':'))
            return 0;
    return 1;
}

int httpd_query_long(const char* query, const char* name, long* out)
{
    size_t nl = strlen(name);
    for(const char* p = query; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL)
    {
        if(strncmp(p, name, nl) != 0 || p[nl] != '=')
            continue;
        char* end;
        errno = 0;
        long v = strtol(p + nl + 1, &end, 10);
        if(errno || end == p + nl + 1 || (*end && *end != '&'))
            return -1;
        *out = v;
        return 0;
    }
    return -1;
}

int httpd_query_has(const char* query, const char* name)
{
    size_t nl = strlen(name);
    for(const char* p = query; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL)
        if(strncmp(p, name, nl) == 0 && p[nl] == '=')
            return 1;
    return 0;
}

int httpd_query_text(const char* query, const char* name, char* out, size_t len)
{
    size_t nl = strlen(name);
    for(const char* p = query; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL)
    {
        if(strncmp(p, name, nl) != 0 || p[nl] != '=')
            continue;
        const char* v = p + nl + 1;
        size_t n = strcspn(v, "&");
        if(n >= len)
            return -1;
        memcpy(out, v, n);
        out[n] = 0;
        return 0;
    }
    return -1;
}

void httpd_refuse(int fd, int code, const char* ip, const char* why)
{
    trace("web: %d to %s: %s", code, ip, why);
    httpd_respond_code(fd, code);
}

void httpd_refuse_tls(int fd, const char* ip)
{
    static const unsigned char kAlert[] = {0x15, 0x03, 0x01, 0x00, 0x02, 0x02, 0x28};
    trace("web: %s tried https://, refused", ip);
    if(net_send_all(fd, kAlert, sizeof(kAlert)) != 0)
        return;
    shutdown(fd, SHUT_WR);
    /* TLS_DRAIN_MS in all: a client sending a byte at a time must not hold
       the connection. */
    long long deadline = clock_now_ms() + TLS_DRAIN_MS;
    char drop[512];
    for(size_t n = 0; n < TLS_DRAIN_MAX;)
    {
        long long left = deadline - clock_now_ms();
        if(left <= 0)
            break;
        inet_recv_timeout(fd, (int)left);
        ssize_t got = recv(fd, drop, sizeof(drop), 0);
        if(got <= 0)
            break;
        n += (size_t)got;
    }
}
