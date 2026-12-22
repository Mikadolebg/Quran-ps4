#ifndef QURAN_HTTPD_H
#define QURAN_HTTPD_H

#include <stddef.h>

/* HTTP/1.1 as the remote control page's server speaks it (daemon/web.c),
   in plain HTTP on the console's network: reading a request's head, its
   line, headers and body, the checks that keep other sites out, and the
   answers. daemon/http.h is the other side: the client that fetches the
   recitations. */

#define HTTPD_MAX_REQUEST 8192 /* request line and headers */
#define HTTPD_MAX_METHOD  8
#define HTTPD_MAX_TARGET  512
/* For the whole request line and headers: a client sending them a byte at
   a time must not hold a connection. */
#define HTTPD_HEAD_TIMEOUT_MS 5000

/* The first byte of a TLS record carrying a handshake (a ClientHello). */
#define HTTPD_TLS_HANDSHAKE 0x16

#define HTTPD_HEAD_GONE    0
#define HTTPD_HEAD_TOO_BIG (-1)
#define HTTPD_HEAD_LATE    (-2)
#define HTTPD_PEEK_GONE    (-3)

/* The first byte the client sends, left in the socket: a browser trying
   https:// starts with HTTPD_TLS_HANDSHAKE. The byte, or HTTPD_PEEK_GONE,
   HTTPD_HEAD_LATE. */
int httpd_peek_first(int fd);

/* The request line and headers, cut after the last header's line end: what
   follows the blank line is a body, and a header written in it must not
   count (a page of another site can send a body without a preflight).
   The head's length, with the bytes read in all, the start of a body
   included, in *got; or HTTPD_HEAD_GONE, HTTPD_HEAD_TOO_BIG,
   HTTPD_HEAD_LATE when it took longer than HTTPD_HEAD_TIMEOUT_MS in
   all. */
int httpd_read_head(int fd, char* buf, size_t cap, size_t* got);

/* The body of the request whose head httpd_read_head() read into head
   (head_len, got): its Content-Length bytes, max at most, within
   HTTPD_HEAD_TIMEOUT_MS, into a new buffer (NUL ended, to free), its
   length in *len. NULL with the code to answer in *code: 411 without a
   length, 400 for a length that is no number, 413 past max, 408 late,
   500 without memory, 0 when the client went away. */
char* httpd_read_body(int fd, const char* head, int head_len, size_t got, size_t max, size_t* len, int* code);

/* The value of header name in head (lines after the request line), copied
   into out; 0, -1 when absent, -2 when longer than out (never cut: a cut
   host name could look like an address). */
int httpd_header(const char* head, const char* name, char* out, size_t len);

/* "METHOD TARGET HTTP/x" on the first line; 0, 400 when malformed, 414 when
   the target is longer than target_len. */
int httpd_request_line(const char* head, char* method, size_t method_len, char* target, size_t target_len);

/* A browser names the page's site in Origin (on every POST): only the
   console's own page may send commands. No Origin: not a browser's
   cross-site request, allowed. 1 when allowed. */
int httpd_origin_allowed(const char* head, const char* host);

/* The console named by an address (digits, dots, a port) or as localhost:
   never by a host name that could point elsewhere. */
int httpd_host_allowed(const char* host);

/* The integer value of name in a query string; 0, or -1 when absent or not
   a whole number. */
int httpd_query_long(const char* query, const char* name, long* out);

/* 1 when a query string names name, whatever its value. */
int httpd_query_has(const char* query, const char* name);

/* The value of name in a query string as it is, not decoded: 0, or -1
   when absent or not shorter than len. */
int httpd_query_text(const char* query, const char* name, char* out, size_t len);

/* Answers and lets the connection close; the socket's send timeout bounds
   the wait. */
void httpd_respond(int fd, int code, const char* type, const char* body, size_t len);
void httpd_respond_code(int fd, int code);

/* An answer the browser keeps and asks for again with its tag: 304
   without the body when the request's If-None-Match has etag (quoted,
   "\"...\""), else 200 with it. */
void httpd_respond_tagged(int fd, const char* head, const char* type, const char* etag, const char* body,
                          size_t len);

/* Answers with b's text, or 500 when it could not be built, and frees
   it. */
struct jbuf;
void httpd_respond_jbuf(int fd, int code, const char* type, struct jbuf* b);

/* Refusals are traced with the client's address: they are what tells why a
   phone or a computer does not reach the page. */
void httpd_refuse(int fd, int code, const char* ip, const char* why);

/* A browser trying https://, typed or upgraded on its own, gets a fatal
   TLS alert (handshake_failure) at once: it falls back to http:// or says
   why, instead of waiting for an answer that never comes. */
void httpd_refuse_tls(int fd, const char* ip);

#endif
