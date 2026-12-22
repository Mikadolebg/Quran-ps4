#include "json.h"

#include <stdlib.h>
#include <string.h>

#include "utf8.h"

#define FIRST_TOKENS 64 /* the token array's first size, doubled as needed */

/* Up to UINT32_MAX tokens can be asked for: their size must not wrap. */
_Static_assert(SIZE_MAX / sizeof(struct json_token) >= UINT32_MAX, "the token array's size needs a 64-bit size_t");

struct parser
{
    struct json* j;
    const unsigned char* s;
    uint32_t len;
    uint32_t pos;
    uint32_t cap; /* tokens allocated */
    uint32_t max; /* tokens allowed */
    uint32_t open[JSON_MAX_DEPTH]; /* the arrays and objects being read */
    uint32_t depth;
};

/* The value of four hexadecimal digits, or -1. */
static int32_t hex4(const unsigned char* s)
{
    int32_t v = 0;
    for(int i = 0; i < 4; i++)
    {
        int c = s[i], lower = c | 0x20;
        if(c >= '0' && c <= '9')
            v = v << 4 | (c - '0');
        else if(lower >= 'a' && lower <= 'f')
            v = v << 4 | (lower - 'a' + 10);
        else
            return -1;
    }
    return v;
}

/* The escape whose letter is at s[*i] (past the backslash; len bytes in
   all), moving *i past it: the character it stands for, a \u escape's
   16-bit value as it is, surrogate or not, or -1 when RFC 8259 does not
   define it. */
static int32_t escape(const unsigned char* s, uint32_t len, uint32_t* i)
{
    if(*i >= len)
        return -1;
    unsigned char c = s[(*i)++];
    switch(c)
    {
    case '"':
    case '\\':
    case '/': return c;
    case 'b': return '\b';
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'u':
        if(len - *i < 4)
            return -1;
        *i += 4;
        return hex4(s + *i - 4);
    default: return -1;
    }
}

/* The character at s[*i] of a string's raw text (len bytes), written into
   out as UTF-8, moving *i past it: its byte count, or -1 for \u0000 and
   lone surrogates. Bytes other than escapes are copied one at a time: the
   parser checked that they are UTF-8. */
static int unescape_one(const unsigned char* s, uint32_t len, uint32_t* i, char out[4])
{
    if(s[*i] != '\\')
    {
        out[0] = (char)s[(*i)++];
        return 1;
    }
    (*i)++;
    int32_t cp = escape(s, len, i);
    if(cp >= 0xd800 && cp < 0xdc00)
    {
        uint32_t at = *i + 1;
        if(len - *i < 2 || s[*i] != '\\' || s[at] != 'u')
            return -1;
        int32_t low = escape(s, len, &at);
        if(low < 0xdc00 || low >= 0xe000)
            return -1;
        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
        *i = at;
    }
    if(cp <= 0 || (cp >= 0xdc00 && cp < 0xe000))
        return -1;
    return (int)utf8_encode((uint32_t)cp, out);
}

static void skip_space(struct parser* p)
{
    while(p->pos < p->len)
    {
        unsigned char c = p->s[p->pos];
        if(c != ' ' && c != '\t' && c != '\n' && c != '\r')
            return;
        p->pos++;
    }
}

/* 1 when the next byte, after whitespace, is c. */
static int next_is(struct parser* p, unsigned char c)
{
    skip_space(p);
    return p->pos < p->len && p->s[p->pos] == c;
}

/* A new token, or JSON_NONE when the limit or memory is reached. Its next
   is set when its value ends. */
static uint32_t add_token(struct parser* p, uint8_t type, uint32_t start, uint32_t len)
{
    struct json* j = p->j;
    if(j->n == p->cap)
    {
        if(p->cap == p->max)
            return JSON_NONE;
        uint32_t cap = p->cap ? p->cap : FIRST_TOKENS / 2;
        cap = cap > p->max / 2 ? p->max : cap * 2;
        struct json_token* tok = realloc(j->tok, (size_t)cap * sizeof(struct json_token));
        if(!tok)
            return JSON_NONE;
        j->tok = tok;
        p->cap = cap;
    }
    j->tok[j->n] = (struct json_token){type, start, len, j->n + 1, 0};
    return j->n++;
}

/* The innermost open array or object, or JSON_NONE at the top level. */
static uint32_t parent(const struct parser* p)
{
    return p->depth ? p->open[p->depth - 1] : JSON_NONE;
}

/* Counts a new value in its array; an object counts its keys instead. */
static void count_value(struct parser* p)
{
    uint32_t up = parent(p);
    if(up != JSON_NONE && p->j->tok[up].type == JSON_ARRAY)
        p->j->tok[up].count++;
}

/* Value t has ended: its next, and its key's in an object, is the token
   that comes after it. */
static void end_value(struct parser* p, uint32_t t)
{
    uint32_t up = parent(p);
    p->j->tok[t].next = p->j->n;
    if(up != JSON_NONE && p->j->tok[up].type == JSON_OBJECT)
        p->j->tok[t - 1].next = p->j->n;
}

/* The string whose opening quote is at pos, as a token: checks its
   escapes and UTF-8 and refuses control characters. 0 or -1. */
static int read_string(struct parser* p)
{
    uint32_t start = ++p->pos;
    while(p->pos < p->len)
    {
        unsigned char c = p->s[p->pos];
        if(c == '"')
        {
            uint32_t len = p->pos++ - start;
            return add_token(p, JSON_STRING, start, len) == JSON_NONE ? -1 : 0;
        }
        if(c < 0x20)
            return -1;
        if(c == '\\')
        {
            p->pos++;
            if(escape(p->s, p->len, &p->pos) < 0)
                return -1;
        }
        else if(c >= 0x80)
        {
            /* utf8_decode moves one byte only past a malformed sequence:
               overlong, cut, a surrogate or past U+10FFFF. */
            uint32_t cp;
            size_t n = utf8_decode(p->s + p->pos, p->len - p->pos, &cp);
            if(n == 1)
                return -1;
            p->pos += (uint32_t)n;
        }
        else
            p->pos++;
    }
    return -1;
}

/* Moves past digits: 1 when there was at least one. */
static int skip_digits(struct parser* p)
{
    uint32_t from = p->pos;
    while(p->pos < p->len && p->s[p->pos] >= '0' && p->s[p->pos] <= '9')
        p->pos++;
    return p->pos > from;
}

/* -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)? as a token. A digit after
   a leading 0 is left for the caller, which refuses it. 0 or -1. */
static int read_number(struct parser* p)
{
    uint32_t start = p->pos;
    if(p->s[p->pos] == '-')
        p->pos++;
    if(p->pos < p->len && p->s[p->pos] == '0')
        p->pos++;
    else if(!skip_digits(p))
        return -1;
    if(p->pos < p->len && p->s[p->pos] == '.')
    {
        p->pos++;
        if(!skip_digits(p))
            return -1;
    }
    if(p->pos < p->len && (p->s[p->pos] | 0x20) == 'e')
    {
        p->pos++;
        if(p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-'))
            p->pos++;
        if(!skip_digits(p))
            return -1;
    }
    return add_token(p, JSON_NUMBER, start, p->pos - start) == JSON_NONE ? -1 : 0;
}

static int read_word(struct parser* p, const char* word, uint8_t type)
{
    uint32_t n = (uint32_t)strlen(word);
    if(p->len - p->pos < n || memcmp(p->s + p->pos, word, n))
        return -1;
    p->pos += n;
    return add_token(p, type, p->pos - n, n) == JSON_NONE ? -1 : 0;
}

/* A value other than an array or an object, at pos. 0 or -1. */
static int read_scalar(struct parser* p)
{
    unsigned char c = p->s[p->pos];
    count_value(p);
    if(c == '"')
        return read_string(p);
    if(c == '-' || (c >= '0' && c <= '9'))
        return read_number(p);
    if(c == 'n')
        return read_word(p, "null", JSON_NULL);
    if(c == 'f')
        return read_word(p, "false", JSON_FALSE);
    if(c == 't')
        return read_word(p, "true", JSON_TRUE);
    return -1;
}

/* An object's key and the colon after it. 0 or -1. */
static int read_key(struct parser* p)
{
    if(!next_is(p, '"'))
        return -1;
    p->j->tok[parent(p)].count++;
    if(read_string(p) != 0 || !next_is(p, ':'))
        return -1;
    p->pos++;
    return 0;
}

/* Ends the innermost array or object, whose closing bracket is at pos. */
static void close_container(struct parser* p)
{
    uint32_t t = p->open[--p->depth];
    p->pos++;
    p->j->tok[t].len = p->pos - p->j->tok[t].start;
    end_value(p, t);
}

/* Reads a value; an array or an object is opened, and so are the ones it
   starts with, down to its first scalar value or an empty one, which ends
   there. 0 or -1. */
static int begin_value(struct parser* p)
{
    for(;;)
    {
        skip_space(p);
        if(p->pos == p->len)
            return -1;
        unsigned char c = p->s[p->pos];
        if(c != '[' && c != '{')
        {
            if(read_scalar(p) != 0)
                return -1;
            end_value(p, p->j->n - 1);
            return 0;
        }
        if(p->depth == JSON_MAX_DEPTH)
            return -1;
        count_value(p);
        uint32_t t = add_token(p, c == '[' ? JSON_ARRAY : JSON_OBJECT, p->pos, 0);
        if(t == JSON_NONE)
            return -1;
        p->open[p->depth++] = t;
        p->pos++;
        if(next_is(p, c == '[' ? ']' : '}'))
        {
            close_container(p);
            return 0;
        }
        if(c == '{' && read_key(p) != 0)
            return -1;
    }
}

/* After a value: ends the arrays and objects closed there, then reads the
   comma, and in an object the next key, that lead to the next value. 1
   when a value follows, 0 when the top level is reached, -1 on an error. */
static int end_values(struct parser* p)
{
    while(p->depth)
    {
        uint32_t t = parent(p);
        int object = p->j->tok[t].type == JSON_OBJECT;
        if(next_is(p, ','))
        {
            p->pos++;
            if(object && read_key(p) != 0)
                return -1;
            return 1;
        }
        if(!next_is(p, object ? '}' : ']'))
            return -1;
        close_container(p);
    }
    return 0;
}

static int parse(struct parser* p)
{
    int more;
    do
    {
        if(begin_value(p) != 0)
            return -1;
        more = end_values(p);
    } while(more == 1);
    if(more < 0)
        return -1;
    skip_space(p);
    return p->pos == p->len ? 0 : -1;
}

int json_parse(struct json* j, const char* text, size_t len, uint32_t max_tokens)
{
    memset(j, 0, sizeof(*j));
    if(len > UINT32_MAX - 1)
        return -1;
    struct parser p = {.j = j, .s = (const unsigned char*)text, .len = (uint32_t)len, .max = max_tokens};
    j->text = text;
    if(parse(&p) != 0)
    {
        json_free(j);
        return -1;
    }
    return 0;
}

void json_free(struct json* j)
{
    free(j->tok);
    memset(j, 0, sizeof(*j));
}

/* 1 when the string at token t, unescaped, is key. */
static int key_is(const struct json* j, uint32_t t, const char* key)
{
    const unsigned char* s = (const unsigned char*)j->text + j->tok[t].start;
    uint32_t len = j->tok[t].len, i = 0;
    size_t k = 0;
    while(i < len)
    {
        char c[4];
        int n = unescape_one(s, len, &i, c);
        /* strncmp stops at the end of key; c holds no NUL. */
        if(n < 0 || strncmp(key + k, c, (size_t)n))
            return 0;
        k += (size_t)n;
    }
    return key[k] == 0;
}

uint32_t json_get(const struct json* j, uint32_t obj, const char* key)
{
    if(obj >= j->n || j->tok[obj].type != JSON_OBJECT)
        return JSON_NONE;
    uint32_t t = obj + 1;
    for(uint32_t m = 0; m < j->tok[obj].count; m++, t = j->tok[t].next)
        if(key_is(j, t, key))
            return t + 1;
    return JSON_NONE;
}

long json_string(const struct json* j, uint32_t t, char* out, size_t cap)
{
    if(!cap)
        return -1;
    out[0] = 0;
    if(t >= j->n || j->tok[t].type != JSON_STRING)
        return -1;
    const unsigned char* s = (const unsigned char*)j->text + j->tok[t].start;
    uint32_t len = j->tok[t].len, i = 0;
    size_t n = 0;
    while(i < len)
    {
        char c[4];
        int k = unescape_one(s, len, &i, c);
        if(k < 0 || (size_t)k >= cap - n)
        {
            out[0] = 0;
            return -1;
        }
        memcpy(out + n, c, (size_t)k);
        n += (size_t)k;
    }
    out[n] = 0;
    return (long)n;
}

int json_int(const struct json* j, uint32_t t, int64_t* out)
{
    if(t >= j->n || j->tok[t].type != JSON_NUMBER)
        return -1;
    const char* s = j->text + j->tok[t].start;
    uint32_t len = j->tok[t].len;
    int negative = s[0] == '-';
    uint64_t most = negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    uint64_t v = 0;
    for(uint32_t i = (uint32_t)negative; i < len; i++)
    {
        if(s[i] < '0' || s[i] > '9')
            return -1; /* a fraction or an exponent */
        unsigned d = (unsigned)(s[i] - '0');
        if(v > (most - d) / 10)
            return -1;
        v = v * 10 + d;
    }
    /* -(v - 1) - 1 reaches INT64_MIN without overflowing. */
    *out = negative && v ? -(int64_t)(v - 1) - 1 : (int64_t)v;
    return 0;
}
