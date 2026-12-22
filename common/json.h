#ifndef QURAN_JSON_H
#define QURAN_JSON_H

#include <stddef.h>
#include <stdint.h>

/* JSON (RFC 8259) read in place: tokens point into the text, nothing is
   copied until a value is asked for. The text must be strict JSON in
   UTF-8: no comments, no trailing commas, no byte order mark.

   Walking the tokens: an array's first element, or an object's first key,
   is token parent + 1 when its count is not 0; the sibling after token i
   is tok[i].next. An object member's value is its key + 1, and the key's
   next is its value's next, the following key. */

#define JSON_MAX_DEPTH 64 /* arrays and objects open at once */

enum json_type
{
    JSON_NULL = 1,
    JSON_FALSE,
    JSON_TRUE,
    JSON_NUMBER,
    JSON_STRING, /* start/len: between the quotes, escapes untouched */
    JSON_ARRAY,  /* start/len: from [ to ] included */
    JSON_OBJECT  /* the same from { to }; its members: a JSON_STRING key followed by its value */
};

struct json_token
{
    uint8_t type;   /* enum json_type */
    uint32_t start; /* offset in the text */
    uint32_t len;
    uint32_t next;  /* the token after this one's value, children included */
    uint32_t count; /* JSON_ARRAY: elements; JSON_OBJECT: members */
};

struct json
{
    const char* text;
    struct json_token* tok; /* tok[0] is the root value */
    uint32_t n;
};

#define JSON_NONE UINT32_MAX

/* Parses len bytes of text, which must stay valid while j is used: 0, or
   -1 when the text is not one JSON value (whitespace around allowed), is
   nested deeper than JSON_MAX_DEPTH, needs more than max_tokens tokens,
   is longer than UINT32_MAX - 1 bytes or memory runs out. After -1, j is
   zeroed. Escapes are checked as the grammar wants them; \u0000 and lone
   surrogates pass, and json_string refuses them. */
int json_parse(struct json* j, const char* text, size_t len, uint32_t max_tokens);

/* Frees the tokens and zeroes j; a zeroed j is accepted. */
void json_free(struct json* j);

/* The value of key in the object at token obj, or JSON_NONE when obj is
   not an object or lacks key. Keys are compared unescaped; when a key is
   there twice, the first wins. */
uint32_t json_get(const struct json* j, uint32_t obj, const char* key);

/* The string at token t, unescaped into out (cap bytes, NUL included) as
   UTF-8: its length, or -1 when t is not a string, holds \u0000 or a lone
   surrogate, or does not fit; out is then empty when cap is not 0. */
long json_string(const struct json* j, uint32_t t, char* out, size_t cap);

/* The number at token t as an integer: 0, or -1 when t is not a number,
   has a fraction or an exponent, or does not fit in int64_t. */
int json_int(const struct json* j, uint32_t t, int64_t* out);

#endif
