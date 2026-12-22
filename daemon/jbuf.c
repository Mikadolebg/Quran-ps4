#include "jbuf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void jb_put(struct jbuf* b, const char* s, size_t n)
{
    if(b->failed)
        return;
    if(b->n + n + 1 > b->cap)
    {
        size_t cap = b->cap ? b->cap : 1024;
        while(b->n + n + 1 > cap)
            cap *= 2;
        char* p = realloc(b->p, cap);
        if(!p)
        {
            b->failed = 1;
            return;
        }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

void jb_raw(struct jbuf* b, const char* s)
{
    jb_put(b, s, strlen(s));
}

void jb_fmt(struct jbuf* b, const char* fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if(n > 0)
        jb_put(b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

void jb_str(struct jbuf* b, const char* s)
{
    jb_put(b, "\"", 1);
    for(const unsigned char* c = (const unsigned char*)s; *c; c++)
    {
        /* The characters that need no escape, at once. */
        size_t plain = 0;
        while(c[plain] >= 0x20 && c[plain] != '<' && c[plain] != '"' && c[plain] != '\\')
            plain++;
        jb_put(b, (const char*)c, plain);
        c += plain;
        if(!*c)
            break;
        if(*c == '<')
            jb_put(b, "\\u003c", 6);
        else if(*c == '"' || *c == '\\')
        {
            char e[2] = {'\\', (char)*c};
            jb_put(b, e, 2);
        }
        else
            jb_fmt(b, "\\u%04x", *c);
    }
    jb_put(b, "\"", 1);
}

uint64_t jb_digest(const char* p, size_t n)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for(size_t i = 0; i < n; i++)
        h = (h ^ (unsigned char)p[i]) * 0x100000001b3ull;
    return h;
}
