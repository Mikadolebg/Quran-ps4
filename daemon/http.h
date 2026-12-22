#ifndef QURAN_HTTP_H
#define QURAN_HTTP_H

#include <stddef.h>
#include <stdint.h>

#include "conn.h"

/* HTTP/1.1 GET over daemon/conn.h, for the recitations' files and the
   repositories' catalogs: redirects followed, a byte range asked for when
   wanted, the body handed over as it arrives (Content-Length, chunked, or
   up to the end of the connection). One request per connection. */

#define HTTP_MAX_URL      1024
#define HTTP_MAX_REDIRECT 5

struct http_response;

struct http_request
{
    const char* url;
    /* A Range from byte `from` to `to` included (to < 0: to the end), or
       none when from < 0. */
    int64_t from;
    int64_t to;
    const char* if_none_match; /* an ETag, or NULL */
    /* The answer's head, before its body, or NULL: 0 to go on, anything
       else to stop. */
    int (*head)(void* ctx, const struct http_response* rs);
    /* The body as it arrives: 0 to go on, anything else to stop. */
    int (*body)(void* ctx, const void* data, size_t len);
    void* ctx;
    struct conn_slot* slot; /* where another thread can stop the request, or NULL */
    int timeout_ms;         /* for each step: name, connection, each read */
};

struct http_response
{
    int status;          /* of the last answer, redirects followed */
    int64_t length;      /* of the body sent, -1 when unknown */
    int64_t total;       /* the whole file's size, -1 when unknown */
    int64_t from;        /* where the body starts in the file */
    char etag[96];       /* empty when none */
    char type[64];       /* Content-Type, empty when none */
    char url[HTTP_MAX_URL]; /* the URL that answered */
};

enum http_result
{
    HTTP_OK = 0,           /* a 2xx with its whole body, or a 304 */
    HTTP_ERR_URL = -1,     /* not an http:// or https:// URL we take */
    HTTP_ERR_CONNECT = -2, /* name, connection or TLS (traced) */
    HTTP_ERR_TIMEOUT = -3,
    HTTP_ERR_PROTOCOL = -4, /* an answer we cannot read, or cut short */
    HTTP_ERR_STATUS = -5,   /* not 2xx nor 304: status says which */
    HTTP_ERR_STOPPED = -6,  /* by the body callback, or by conn_abort() */
    HTTP_ERR_REDIRECTS = -7
};

/* Sends rq: enum http_result, with what is known of the answer in rs. */
int http_get(const struct http_request* rq, struct http_response* rs);

/* The parts of an http:// or https:// URL. */
struct http_url
{
    int tls;
    int port;
    char host[256];
    char path[HTTP_MAX_URL]; /* from its "/", query included */
};

/* 0, or -1 when url is not one we take (userinfo, fragment-only, IPv6
   literal, too long, no host). */
int http_parse_url(const char* url, struct http_url* out);

/* The absolute URL a Location resolves to from base: 0, or -1. */
int http_resolve(const char* base, const char* location, char* out, size_t cap);

#endif
