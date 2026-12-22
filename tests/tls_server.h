#ifndef QURAN_TLS_SERVER_H
#define QURAN_TLS_SERVER_H

#include <stddef.h>

/* A TLS server for the host tests of the client (tests/test_http.c),
   taken from BackSound's remote control page: an ECDSA P-256 key made once
   in a folder, and a self-signed certificate naming an IP address, which
   the client under test is given as its only trusted root. */

struct tls;
struct tls_conn;

/* Loads or makes the key and the certificate in dir, for ip ("a.b.c.d").
   0, or -1 (traced). */
int tls_open(struct tls** out, const char* dir, const char* ip);
void tls_close(struct tls* t);

/* The certificate, DER: what a client trusts (the tests). */
const unsigned char* tls_certificate(const struct tls* t, size_t* len);

/* The handshake on an accepted socket, within timeout_ms in all: the
   connection, or NULL (traced). The socket stays the caller's. */
struct tls_conn* tls_accept(struct tls* t, int fd, int timeout_ms);

/* Reads up to len bytes within timeout_ms: their count, 0 at the end of
   the stream, TLS_TIMEOUT when the time passed, -1 on an error. */
#define TLS_TIMEOUT (-2)
int tls_read(struct tls_conn* c, void* buf, size_t len, int timeout_ms);

/* Writes everything, waiting as the socket's send timeout allows. 0 or -1. */
int tls_write(struct tls_conn* c, const void* buf, size_t len);

/* Writes without waiting: 0, or -1 when the socket is full or broken. After
   -1 a record may be half sent: the connection can only be ended. */
int tls_write_now(struct tls_conn* c, const void* buf, size_t len);

/* Says goodbye to the peer when possible, and frees the connection. */
void tls_end(struct tls_conn* c);

#endif
