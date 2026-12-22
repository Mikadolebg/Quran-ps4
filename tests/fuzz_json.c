/* libFuzzer target for common/json.c. Catalogs come from the network, so
   any bytes must be refused or read within their bounds, and the tokens
   of a text that parses must describe it: each one walked from the root
   lies inside its parent's brackets after its previous sibling, its next
   and count agree with its children, every string is UTF-8 without
   control characters and unescapes to UTF-8 unless it holds an escape
   json_string refuses, every key leads json_get to its member or an
   earlier one with the same name, every number reads as strtoll reads
   it, and the parse needs exactly the tokens it made.

   clang -std=gnu11 -g -O1 -fsanitize=fuzzer,address,undefined -Icommon
       -o fuzz_json tests/fuzz_json.c common/json.c */
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "utf8.h"

#define MAX_TOKENS (1u << 20)
#define NUMBER_MAX 32 /* a longer integer cannot fit in int64_t */

static struct json g_j;
static const uint8_t* g_text;
static char* g_out;   /* an unescaped string: room for the whole input */
static char* g_other; /* the key json_get found, to compare with g_out */

static void need(int cond)
{
    if(!cond)
        abort();
}

/* The first byte of token t's text and the byte past its last: a string
   is counted with its quotes. */
static uint32_t text_start(uint32_t t)
{
    return g_j.tok[t].start - (g_j.tok[t].type == JSON_STRING);
}

static uint32_t text_end(uint32_t t)
{
    return g_j.tok[t].start + g_j.tok[t].len + (g_j.tok[t].type == JSON_STRING);
}

static int is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static void check_utf8(const char* s, size_t n)
{
    for(size_t i = 0; i < n;)
    {
        uint32_t cp;
        size_t k = utf8_decode((const unsigned char*)s + i, n - i, &cp);
        need(k > 1 || (unsigned char)s[i] < 0x80);
        i += k;
    }
}

/* Unescapes string t into g_out (empty when it is refused), checks the
   result and returns its length or -1. */
static long check_string(uint32_t t)
{
    const struct json_token* k = &g_j.tok[t];
    need(g_text[k->start - 1] == '"' && g_text[k->start + k->len] == '"');
    /* The raw text holds no control character and is UTF-8. */
    for(uint32_t i = 0; i < k->len; i++)
        need(g_text[k->start + i] >= 0x20);
    check_utf8((const char*)g_text + k->start, k->len);
    long n = json_string(&g_j, t, g_out, (size_t)k->len + 1);
    if(n < 0)
    {
        /* Only an escape can be refused: \u0000 or a lone surrogate. */
        need(g_out[0] == 0 && memchr(g_text + k->start, '\\', k->len));
        return -1;
    }
    need((size_t)n <= k->len && strlen(g_out) == (size_t)n);
    check_utf8(g_out, (size_t)n);
    /* One byte less leaves no room for the NUL. */
    need(json_string(&g_j, t, g_other, (size_t)n) == -1);
    return n;
}

/* json_get finds the key at token key in object obj, or an earlier key
   with the same name. */
static void check_key(uint32_t obj, uint32_t key)
{
    long n = check_string(key);
    if(n < 0)
        return;
    uint32_t v = json_get(&g_j, obj, g_out);
    need(v != JSON_NONE && v > obj + 1 && v <= key + 1);
    need(json_string(&g_j, v - 1, g_other, (size_t)n + 1) == n && !memcmp(g_out, g_other, (size_t)n));
}

static void check_number(uint32_t t)
{
    const struct json_token* k = &g_j.tok[t];
    const char* s = (const char*)g_text + k->start;
    need(k->len > 0 && (s[0] == '-' || (s[0] >= '0' && s[0] <= '9')) && s[k->len - 1] >= '0' &&
         s[k->len - 1] <= '9');
    int64_t v;
    int r = json_int(&g_j, t, &v);
    int integer = !memchr(s, '.', k->len) && !memchr(s, 'e', k->len) && !memchr(s, 'E', k->len);
    if(!integer || k->len >= NUMBER_MAX)
    {
        need(r == -1);
        return;
    }
    char copy[NUMBER_MAX];
    memcpy(copy, s, k->len);
    copy[k->len] = 0;
    char* end;
    errno = 0;
    long long want = strtoll(copy, &end, 10);
    need(end == copy + k->len);
    need(errno == 0 ? r == 0 && v == want : r == -1);
}

static void check_word(uint32_t t)
{
    static const char* const words[] = {[JSON_NULL] = "null", [JSON_FALSE] = "false", [JSON_TRUE] = "true"};
    const struct json_token* k = &g_j.tok[t];
    const char* w = words[k->type];
    need(k->len == strlen(w) && !memcmp(g_text + k->start, w, k->len));
}

/* What each accessor gives a token of another type. */
static void check_others(uint32_t t)
{
    int64_t v;
    char c;
    uint8_t type = g_j.tok[t].type;
    if(type != JSON_OBJECT)
        need(json_get(&g_j, t, "") == JSON_NONE);
    if(type != JSON_STRING)
        need(json_string(&g_j, t, &c, 1) == -1 && c == 0);
    if(type != JSON_NUMBER)
        need(json_int(&g_j, t, &v) == -1);
}

static uint32_t walk(uint32_t t, uint32_t from, uint32_t to, int depth);

/* The members of the array or object t, which lie between its brackets
   one after the other; returns the token after its value. */
static uint32_t walk_children(uint32_t t, int depth)
{
    const struct json_token* k = &g_j.tok[t];
    int object = k->type == JSON_OBJECT;
    need(depth < JSON_MAX_DEPTH && k->len >= 2);
    need(g_text[k->start] == (object ? '{' : '[') && g_text[k->start + k->len - 1] == (object ? '}' : ']'));
    uint32_t i = t + 1, at = k->start + 1, end = k->start + k->len - 1;
    for(uint32_t c = 0; c < k->count; c++)
    {
        uint32_t v = i;
        if(object)
        {
            need(i + 1 < g_j.n && g_j.tok[i].type == JSON_STRING && g_j.tok[i].count == 0);
            need(text_start(i) >= at && text_end(i) <= end);
            check_key(t, i);
            at = text_end(i);
            v = i + 1;
        }
        uint32_t next = walk(v, at, end, depth + 1);
        need(next > v && (!object || g_j.tok[i].next == next));
        at = text_end(v);
        i = next;
    }
    need(i == k->next);
    return i;
}

/* Checks the value at token t, whose text lies in [from, to), and its
   children; returns the token after it. */
static uint32_t walk(uint32_t t, uint32_t from, uint32_t to, int depth)
{
    need(t < g_j.n);
    need(text_start(t) >= from && text_end(t) <= to && text_start(t) < text_end(t));
    check_others(t);
    const struct json_token* k = &g_j.tok[t];
    switch(k->type)
    {
    case JSON_ARRAY:
    case JSON_OBJECT: return walk_children(t, depth);
    case JSON_STRING: check_string(t); break;
    case JSON_NUMBER: check_number(t); break;
    case JSON_NULL:
    case JSON_FALSE:
    case JSON_TRUE: check_word(t); break;
    default: abort();
    }
    need(k->next == t + 1 && k->count == 0);
    return k->next;
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if(json_parse(&g_j, (const char*)data, size, MAX_TOKENS) != 0)
    {
        need(!g_j.tok && !g_j.n);
        return 0;
    }
    g_text = data;
    g_out = malloc(size + 1);
    g_other = malloc(size + 1);
    need(g_out && g_other);
    need(g_j.n > 0 && g_j.text == (const char*)data);
    need(walk(0, 0, (uint32_t)size, 0) == g_j.n);
    for(size_t i = 0; i < size; i++)
        need(is_space(data[i]) || (i >= text_start(0) && i < text_end(0)));
    need(json_get(&g_j, g_j.n, "") == JSON_NONE && json_get(&g_j, JSON_NONE, "") == JSON_NONE);

    uint32_t n = g_j.n;
    json_free(&g_j);
    need(json_parse(&g_j, (const char*)data, size, n) == 0 && g_j.n == n);
    json_free(&g_j);
    need(json_parse(&g_j, (const char*)data, size, n - 1) == -1 && !g_j.tok);
    free(g_out);
    free(g_other);
    return 0;
}
