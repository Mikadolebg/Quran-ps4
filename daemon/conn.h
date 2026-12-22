#ifndef QURAN_CONN_H
#define QURAN_CONN_H

#include <pthread.h>
#include <stddef.h>

/* A TCP connection to a server, through TLS for https, the server's
   certificate checked against the trusted roots and its name: what the
   HTTP client (daemon/http.h) reads and writes. Every wait has a deadline,
   and another thread can end a connection at once (conn_abort). */

struct conn;

/* conn_read() and conn_write() */
#define CONN_ERROR   -1
#define CONN_TIMEOUT -2

/* Why conn_open() failed. */
enum conn_failure
{
    CONN_FAIL_NAME = 1, /* the name did not resolve */
    CONN_FAIL_CONNECT,  /* refused, unreachable or too slow */
    CONN_FAIL_TLS,      /* handshake or certificate */
    CONN_FAIL_ABORTED,
    CONN_FAIL_MEMORY
};

/* Mbed TLS and the trusted roots (PEM certificates, len bytes, NUL not
   counted), once per process before any connection: 0, or -1 (traced). */
int conn_global_init(const char* roots_pem, size_t len);

/* A connection to host:port, through TLS when tls, each step within
   timeout_ms: the connection, or NULL with *why set (enum conn_failure,
   traced). The connection is registered with *slot while it opens and
   until it is closed, so that conn_abort(slot) can end it; slot may be
   NULL. */
struct conn_slot;
struct conn* conn_open(const char* host, int port, int tls, int timeout_ms, struct conn_slot* slot, int* why);

/* Up to len bytes within timeout_ms: their count, 0 at the end of the
   stream, CONN_TIMEOUT, or CONN_ERROR. */
long conn_read(struct conn* c, void* buf, size_t len, int timeout_ms);

/* All len bytes within timeout_ms: 0, CONN_TIMEOUT, or CONN_ERROR. */
int conn_write(struct conn* c, const void* buf, size_t len, int timeout_ms);

void conn_close(struct conn* c);

/* Where a connection under way can be ended from another thread. The
   socket is shut down under the lock and closed only once it has left the
   slot, so that conn_abort() never reaches a socket that took its number. */
struct conn_slot
{
    pthread_mutex_t lock;
    int fd;      /* -1 when none */
    int aborted; /* set by conn_abort(), kept until conn_slot_reset() */
};

void conn_slot_init(struct conn_slot* s);
void conn_slot_reset(struct conn_slot* s);

/* Ends the connection registered with s, and those opened with it later,
   until conn_slot_reset(): the waits under way return at once. */
void conn_abort(struct conn_slot* s);

/* 1 once conn_abort(s) was called, until conn_slot_reset(s). */
int conn_slot_aborted(struct conn_slot* s);

#endif
