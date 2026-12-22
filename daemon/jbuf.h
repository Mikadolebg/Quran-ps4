#ifndef QURAN_JBUF_H
#define QURAN_JBUF_H

#include <stddef.h>
#include <stdint.h>

/* JSON built into a growing buffer, for the remote control page
   (daemon/web.c). After an allocation failure the buffer stops growing
   and failed is set; p is freed by the caller. */
struct jbuf
{
    char* p;
    size_t n;
    size_t cap;
    int failed;
};

void jb_put(struct jbuf* b, const char* s, size_t n);
void jb_raw(struct jbuf* b, const char* s);
void jb_fmt(struct jbuf* b, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

/* A JSON string: quotes, backslashes and control characters escaped, and
   "<" too, so that the string may sit in a page's script without ending
   it; UTF-8 passes as it is. */
void jb_str(struct jbuf* b, const char* s);

/* A digest of n bytes at p (FNV-1a), to tell whether what a page was sent
   changed. */
uint64_t jb_digest(const char* p, size_t n);

#endif
