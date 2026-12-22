#include "http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "trace.h"

#define HEAD_MAX   65536
#define LINE_MAX   8192 /* longer header lines are cut: none we read is that long */
#define BUF_SIZE   16384
#define USER_AGENT "Quran-PS4/1.0"

/* ------------------------------------------------------------------ */
/* URLs                                                                */

static int host_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

int http_parse_url(const char* url, struct http_url* out)
{
    memset(out, 0, sizeof(*out));
    const char* p;
    if(!strncasecmp(url, "https://", 8))
    {
        out->tls = 1;
        out->port = 443;
        p = url + 8;
    }
    else if(!strncasecmp(url, "http://", 7))
    {
        out->port = 80;
        p = url + 7;
    }
    else
        return -1;
    size_t hl = 0;
    while(p[hl] && p[hl] != '/' && p[hl] != '?' && p[hl] != '#' && p[hl] != ':')
    {
        if(!host_char(p[hl]) || hl + 1 >= sizeof(out->host))
            return -1;
        out->host[hl] = p[hl];
        hl++;
    }
    if(!hl)
        return -1;
    p += hl;
    if(*p == ':')
    {
        char* end;
        long port = strtol(p + 1, &end, 10);
        if(end == p + 1 || port < 1 || port > 65535)
            return -1;
        out->port = (int)port;
        p = end;
    }
    if(*p && *p != '/' && *p != '?' && *p != '#')
        return -1;
    size_t pl = strcspn(p, "#");
    int slash = *p != '/';
    if(pl + (size_t)slash + 1 > sizeof(out->path))
        return -1;
    if(slash)
        out->path[0] = '/';
    memcpy(out->path + slash, p, pl);
    out->path[pl + (size_t)slash] = 0;
    for(const char* c = out->path; *c; c++)
        if((unsigned char)*c <= ' ' || *c == 0x7f)
            return -1; /* the request line would break */
    return 0;
}

int http_resolve(const char* base, const char* location, char* out, size_t cap)
{
    struct http_url b, check;
    if(!strncasecmp(location, "https://", 8) || !strncasecmp(location, "http://", 7))
    {
        if((size_t)snprintf(out, cap, "%s", location) >= cap)
            return -1;
        return http_parse_url(out, &check);
    }
    if(http_parse_url(base, &b) != 0)
        return -1;
    const char* scheme = b.tls ? "https" : "http";
    int n;
    if(location[0] == '/' && location[1] == '/')
        n = snprintf(out, cap, "%s:%s", scheme, location);
    else if(location[0] == '/')
        n = snprintf(out, cap, "%s://%s:%d%s", scheme, b.host, b.port, location);
    else if(strcspn(location, ":/?#") < strlen(location) && location[strcspn(location, ":/?#")] == ':')
        return -1; /* another scheme */
    else
    {
        /* Relative to the base's directory. */
        char* q = strchr(b.path, '?');
        if(q)
            *q = 0;
        char* slash = strrchr(b.path, '/');
        slash[1] = 0;
        n = snprintf(out, cap, "%s://%s:%d%s%s", scheme, b.host, b.port, b.path, location);
    }
    if(n < 0 || (size_t)n >= cap)
        return -1;
    return http_parse_url(out, &check);
}

/* ------------------------------------------------------------------ */
/* Reading the answer                                                  */

struct reader
{
    struct conn* c;
    const struct http_request* rq;
    unsigned char buf[BUF_SIZE];
    size_t at, end;
};

static int read_error(const struct reader* r, long n)
{
    if(conn_slot_aborted(r->rq->slot))
        return HTTP_ERR_STOPPED;
    return n == CONN_TIMEOUT ? HTTP_ERR_TIMEOUT : HTTP_ERR_PROTOCOL;
}

/* More bytes into the buffer: their count, 0 at the end of the stream, or
   an enum http_result. */
static long fill(struct reader* r)
{
    if(r->at == r->end)
        r->at = r->end = 0;
    if(r->end == sizeof(r->buf))
        return HTTP_ERR_PROTOCOL;
    long n = conn_read(r->c, r->buf + r->end, sizeof(r->buf) - r->end, r->rq->timeout_ms);
    if(n < 0)
        return read_error(r, n);
    r->end += (size_t)n;
    return n;
}

/* A line ending in CRLF, without it, into out, cut to cap - 1 bytes: its
   length before the cut, or an enum http_result. */
static long read_line(struct reader* r, char* out, size_t cap)
{
    size_t n = 0, kept = 0; /* the line's bytes, those copied */
    char last = 0;
    for(;;)
    {
        while(r->at < r->end)
        {
            char ch = (char)r->buf[r->at++];
            if(ch == '\n')
            {
                if(last == '\r')
                {
                    n--;
                    if(kept > n)
                        kept = n;
                }
                out[kept] = 0;
                return (long)n;
            }
            if(++n > HEAD_MAX)
                return HTTP_ERR_PROTOCOL;
            last = ch;
            if(kept + 1 < cap)
                out[kept++] = ch;
        }
        long got = fill(r);
        if(got <= 0)
            return got == 0 ? HTTP_ERR_PROTOCOL : got;
    }
}

static int deliver(const struct http_request* rq, const void* data, size_t len)
{
    return rq->body && len && rq->body(rq->ctx, data, len) != 0 ? HTTP_ERR_STOPPED : 0;
}

/* Exactly len bytes of body (len < 0: up to the end of the stream). */
static int read_body(struct reader* r, int64_t len)
{
    for(;;)
    {
        size_t have = r->end - r->at;
        if(len >= 0 && (int64_t)have > len)
            have = (size_t)len;
        int rc = deliver(r->rq, r->buf + r->at, have);
        if(rc)
            return rc;
        r->at += have;
        if(len >= 0)
        {
            len -= (int64_t)have;
            if(!len)
                return HTTP_OK;
        }
        long got = fill(r);
        if(got == 0)
            return len < 0 ? HTTP_OK : HTTP_ERR_PROTOCOL;
        if(got < 0)
            return (int)got;
    }
}

static int read_chunked(struct reader* r)
{
    char line[256];
    for(;;)
    {
        long rc = read_line(r, line, sizeof(line));
        if(rc < 0)
            return (int)rc;
        char* end;
        unsigned long long size = strtoull(line, &end, 16);
        if(end == line || (*end && *end != ';' && *end != ' ' && *end != '\t') || size > (1ull << 40))
            return HTTP_ERR_PROTOCOL;
        if(!size)
            break;
        int body = read_body(r, (int64_t)size);
        if(body)
            return body;
        rc = read_line(r, line, sizeof(line));
        if(rc != 0)
            return rc < 0 ? (int)rc : HTTP_ERR_PROTOCOL; /* the CRLF after the data */
    }
    /* Trailers, up to the empty line. */
    for(int i = 0; i < 64; i++)
    {
        long rc = read_line(r, line, sizeof(line));
        if(rc <= 0)
            return (int)rc;
    }
    return HTTP_ERR_PROTOCOL;
}

struct head
{
    int status;
    int chunked;
    int64_t length;
    int64_t range_from, range_total;
    char location[HTTP_MAX_URL];
};

static const char* header_value(const char* line, const char* name)
{
    size_t n = strlen(name);
    if(strncasecmp(line, name, n) != 0 || line[n] != ':')
        return NULL;
    line += n + 1;
    while(*line == ' ' || *line == '\t')
        line++;
    return line;
}

/* 1 when word is in the comma-separated list v, any case. */
static int has_word(const char* v, const char* word)
{
    size_t n = strlen(word);
    for(const char* p = v; *p; p++)
        if(!strncasecmp(p, word, n) && (p == v || p[-1] == ' ' || p[-1] == ',') &&
           (!p[n] || p[n] == ' ' || p[n] == ',' || p[n] == ';'))
            return 1;
    return 0;
}

static void copy_value(char* out, size_t cap, const char* v)
{
    snprintf(out, cap, "%s", v);
    size_t n = strlen(out);
    while(n && (out[n - 1] == ' ' || out[n - 1] == '\t'))
        out[--n] = 0;
}

static int read_head(struct reader* r, struct head* h, struct http_response* rs)
{
    char line[LINE_MAX];
    memset(h, 0, sizeof(*h));
    h->length = h->range_from = h->range_total = -1;
    long rc = read_line(r, line, sizeof(line));
    if(rc < 0)
        return (int)rc;
    int major, minor, status;
    if(sscanf(line, "HTTP/%d.%d %3d", &major, &minor, &status) != 3 || major != 1 || status < 100 || status > 599)
        return HTTP_ERR_PROTOCOL;
    h->status = status;
    long total = rc;
    for(;;)
    {
        if((rc = read_line(r, line, sizeof(line))) < 0)
            return (int)rc;
        total += rc + 2;
        if(total > HEAD_MAX)
            return HTTP_ERR_PROTOCOL;
        if(!rc)
            return 0;
        const char* v;
        if((v = header_value(line, "Content-Length")))
        {
            char* end;
            long long n = strtoll(v, &end, 10);
            if(end == v || n < 0)
                return HTTP_ERR_PROTOCOL;
            h->length = n;
        }
        else if((v = header_value(line, "Transfer-Encoding")))
            h->chunked = has_word(v, "chunked");
        else if((v = header_value(line, "Content-Range")))
        {
            long long a, b, t;
            if(sscanf(v, "bytes %lld-%lld/%lld", &a, &b, &t) == 3 && a >= 0 && b >= a && t > b)
            {
                h->range_from = a;
                h->range_total = t;
            }
        }
        else if((v = header_value(line, "Location")))
        {
            if(strlen(v) >= sizeof(h->location))
                return HTTP_ERR_PROTOCOL;
            copy_value(h->location, sizeof(h->location), v);
        }
        else if((v = header_value(line, "ETag")))
            copy_value(rs->etag, sizeof(rs->etag), v);
        else if((v = header_value(line, "Content-Type")))
            copy_value(rs->type, sizeof(rs->type), v);
    }
}

/* ------------------------------------------------------------------ */
/* Requests                                                            */

static int send_request(struct conn* c, const struct http_request* rq, const struct http_url* u)
{
    char req[HTTP_MAX_URL + 512], host[300], range[64] = "", match[160] = "";
    if((u->tls && u->port == 443) || (!u->tls && u->port == 80))
        snprintf(host, sizeof(host), "%s", u->host);
    else
        snprintf(host, sizeof(host), "%s:%d", u->host, u->port);
    if(rq->from >= 0 && rq->to >= rq->from)
        snprintf(range, sizeof(range), "Range: bytes=%lld-%lld\r\n", (long long)rq->from, (long long)rq->to);
    else if(rq->from >= 0)
        snprintf(range, sizeof(range), "Range: bytes=%lld-\r\n", (long long)rq->from);
    if(rq->if_none_match && rq->if_none_match[0] && strlen(rq->if_none_match) < 128 &&
       !strpbrk(rq->if_none_match, "\r\n"))
        snprintf(match, sizeof(match), "If-None-Match: %s\r\n", rq->if_none_match);
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT
                     "\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n%s%s\r\n",
                     u->path, host, range, match);
    if(n < 0 || (size_t)n >= sizeof(req))
        return HTTP_ERR_URL;
    long rc = conn_write(c, req, (size_t)n, rq->timeout_ms);
    return rc == 0 ? 0 : conn_slot_aborted(rq->slot) ? HTTP_ERR_STOPPED : rc == CONN_TIMEOUT ? HTTP_ERR_TIMEOUT
                                                                                                : HTTP_ERR_CONNECT;
}

/* One request to url: enum http_result; a redirect leaves its target in
   *next and returns 1. */
static int exchange(const struct http_request* rq, const char* url, struct http_response* rs, char* next)
{
    struct http_url u;
    if(http_parse_url(url, &u) != 0)
        return HTTP_ERR_URL;
    int why;
    struct conn* c = conn_open(u.host, u.port, u.tls, rq->timeout_ms, rq->slot, &why);
    if(!c)
        return why == CONN_FAIL_ABORTED ? HTTP_ERR_STOPPED : HTTP_ERR_CONNECT;
    struct reader* r = calloc(1, sizeof(*r));
    if(!r)
    {
        conn_close(c);
        return HTTP_ERR_CONNECT;
    }
    r->c = c;
    r->rq = rq;
    struct head h = {0};
    int rc = send_request(c, rq, &u);
    if(!rc)
        rc = read_head(r, &h, rs);
    /* 1xx answers before the real one. */
    for(int i = 0; !rc && h.status < 200 && i < 4; i++)
        rc = read_head(r, &h, rs);
    if(!rc)
    {
        rs->status = h.status;
        snprintf(rs->url, sizeof(rs->url), "%s", url);
        if(h.status >= 300 && h.status < 400 && h.status != 304 && h.location[0])
            rc = http_resolve(url, h.location, next, HTTP_MAX_URL) == 0 ? 1 : HTTP_ERR_PROTOCOL;
        else if(h.status == 304)
            rc = HTTP_OK;
        else if(h.status < 200 || h.status >= 300)
            rc = HTTP_ERR_STATUS;
        else
        {
            rs->length = h.chunked ? -1 : h.length;
            if(h.status == 206 && h.range_from >= 0)
            {
                rs->from = h.range_from;
                rs->total = h.range_total;
            }
            else
            {
                rs->from = 0;
                rs->total = h.chunked ? -1 : h.length;
            }
            if(rq->head && rq->head(rq->ctx, rs) != 0)
                rc = HTTP_ERR_STOPPED;
            else
                rc = h.chunked ? read_chunked(r) : read_body(r, h.length);
        }
    }
    free(r);
    conn_close(c);
    return rc;
}

int http_get(const struct http_request* rq, struct http_response* rs)
{
    memset(rs, 0, sizeof(*rs));
    rs->length = rs->total = -1;
    char* url = malloc(2 * HTTP_MAX_URL);
    if(!url)
        return HTTP_ERR_CONNECT;
    char* next = url + HTTP_MAX_URL;
    snprintf(url, HTTP_MAX_URL, "%s", rq->url);
    int rc = HTTP_ERR_REDIRECTS;
    for(int i = 0; i <= HTTP_MAX_REDIRECT; i++)
    {
        rc = exchange(rq, url, rs, next);
        if(rc != 1)
            break;
        memcpy(url, next, HTTP_MAX_URL);
        rc = HTTP_ERR_REDIRECTS;
    }
    if(rc != HTTP_OK && rc != HTTP_ERR_STOPPED)
        trace("http: %s: %d (status %d)", rq->url, rc, rs->status);
    free(url);
    return rc;
}
