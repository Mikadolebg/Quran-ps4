/* common/json.c: values of every type and their tokens, nested arrays and
   objects walked by their next links, keys looked up (the first of two
   equal ones wins), strings unescaped, integers up to their limits, and
   each refusal: grammar, escapes, control characters, UTF-8, truncated
   texts, depth, token count and text length. Ends with an excerpt of the
   mp3quran.net list of reciters, the kind of catalog the console reads.

   usage: test_json */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "json.h"

#define MAX_TOKENS 1024
#define TEXT(s)    {s, sizeof(s) - 1}

/* "Bismillah" in Arabic, as UTF-8. */
#define BISMILLAH "\xd8\xa8\xd8\xb3\xd9\x85 \xd8\xa7\xd9\x84\xd9\x84\xd9\x87"

struct text
{
    const char* s;
    size_t len;
};

static struct json g_j;

/* Parses len bytes of text into g_j: 0 or -1. */
static int parse_n(const char* text, size_t len, uint32_t max_tokens)
{
    json_free(&g_j);
    return json_parse(&g_j, text, len, max_tokens);
}

static int parse(const char* text)
{
    return parse_n(text, strlen(text), MAX_TOKENS);
}

/* 1 when text parses into a single token as described. */
static int one_token(const char* text, int type, uint32_t start, uint32_t len)
{
    if(parse(text) != 0 || g_j.n != 1)
        return 0;
    const struct json_token* t = &g_j.tok[0];
    return t->type == type && t->start == start && t->len == len && t->next == 1 && t->count == 0;
}

/* 1 when token t exists, has the given type and counts count children. */
static int container_is(uint32_t t, int type, uint32_t count)
{
    return t < g_j.n && g_j.tok[t].type == type && g_j.tok[t].count == count;
}

/* 1 when token t unescapes to want. */
static int string_is(uint32_t t, const char* want)
{
    char out[512];
    long n = json_string(&g_j, t, out, sizeof(out));
    return n == (long)strlen(want) && !strcmp(out, want);
}

static int int_is(uint32_t t, int64_t want)
{
    int64_t v;
    return json_int(&g_j, t, &v) == 0 && v == want;
}

/* Checks that len bytes of s, copied to a buffer of their exact size so
   that a read past them is caught, are refused and leave g_j zeroed. */
static void check_refused(const char* s, size_t len)
{
    char* copy = malloc(len ? len : 1);
    if(!copy)
        abort();
    memcpy(copy, s, len);
    int r = parse_n(copy, len, MAX_TOKENS);
    CHECK(r == -1 && !g_j.tok && !g_j.n && !g_j.text);
    if(r == 0)
        fprintf(stderr, "  accepted: %.*s\n", (int)len, s);
    free(copy);
}

static void test_values(void)
{
    CHECK(one_token("null", JSON_NULL, 0, 4));
    CHECK(one_token("false", JSON_FALSE, 0, 5));
    CHECK(one_token("true", JSON_TRUE, 0, 4));
    CHECK(one_token("0", JSON_NUMBER, 0, 1));
    CHECK(one_token("-12.5e+3", JSON_NUMBER, 0, 8));
    CHECK(one_token("\"ab\"", JSON_STRING, 1, 2));
    CHECK(one_token("\"\"", JSON_STRING, 1, 0));
    CHECK(one_token("[]", JSON_ARRAY, 0, 2));
    CHECK(one_token("{}", JSON_OBJECT, 0, 2));
    CHECK(one_token(" \t\r\n[ ] \n", JSON_ARRAY, 4, 3));
    CHECK(one_token("{\n}", JSON_OBJECT, 0, 3));
    /* Numbers in every form RFC 8259 allows. */
    static const char* const numbers[] = {"-0", "0.0", "0e0", "1E+2", "-1.5e-7", "2e-0", "123456789012345678901234567890"};
    for(size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++)
        CHECK(one_token(numbers[i], JSON_NUMBER, 0, (uint32_t)strlen(numbers[i])));
}

static void test_nested(void)
{
    static const struct
    {
        uint8_t type;
        uint32_t next, count;
    } want[] = {
        {JSON_OBJECT, 11, 3}, /* the root */
        {JSON_STRING, 7, 0},  /* "a": its next skips its value */
        {JSON_ARRAY, 7, 2},
        {JSON_NUMBER, 4, 0},
        {JSON_OBJECT, 7, 1},
        {JSON_STRING, 7, 0}, /* "b" */
        {JSON_NULL, 7, 0},
        {JSON_STRING, 9, 0}, /* "c" */
        {JSON_OBJECT, 9, 0},
        {JSON_STRING, 11, 0}, /* "d" */
        {JSON_STRING, 11, 0},
    };
    const char* text = "{\"a\":[1,{\"b\":null}],\"c\":{},\"d\":\"x\"}";
    CHECK_EQ_INT(parse(text), 0);
    CHECK_EQ_INT(g_j.n, 11);
    if(g_j.n != 11)
        return;
    for(uint32_t i = 0; i < 11; i++)
    {
        CHECK_EQ_INT(g_j.tok[i].type, want[i].type);
        CHECK_EQ_INT(g_j.tok[i].next, want[i].next);
        CHECK_EQ_INT(g_j.tok[i].count, want[i].count);
    }
    /* An array or an object spans its brackets. */
    CHECK_EQ_INT(g_j.tok[0].len, strlen(text));
    CHECK_EQ_INT(g_j.tok[2].len, 14);
    CHECK(!memcmp(text + g_j.tok[2].start, "[1,{\"b\":null}]", 14));
    /* The root's keys, walked as json.h says. */
    static const char* const keys[] = {"a", "c", "d"};
    uint32_t t = 1;
    for(int m = 0; m < 3; m++, t = g_j.tok[t].next)
        CHECK(string_is(t, keys[m]));
    CHECK_EQ_INT(t, g_j.n);
    CHECK_EQ_INT(json_get(&g_j, 4, "b"), 6);
    CHECK(string_is(json_get(&g_j, 0, "d"), "x"));

    /* Arrays in arrays: full, empty, and holding one array. */
    CHECK_EQ_INT(parse("[[1,2],[],[[3]]]"), 0);
    CHECK_EQ_INT(g_j.n, 8);
    CHECK(container_is(0, JSON_ARRAY, 3));
    CHECK(container_is(1, JSON_ARRAY, 2));
    CHECK(container_is(4, JSON_ARRAY, 0));
    CHECK(container_is(5, JSON_ARRAY, 1));
    CHECK(container_is(6, JSON_ARRAY, 1));
    static const uint32_t elements[] = {1, 4, 5, 8};
    t = 1;
    for(int i = 0; i < 3 && t < g_j.n; i++, t = g_j.tok[t].next)
        CHECK_EQ_INT(t, elements[i]);
    CHECK_EQ_INT(t, elements[3]);
    CHECK(int_is(7, 3));
    CHECK_EQ_INT(g_j.tok[6].next, 8);
}

static void test_get(void)
{
    CHECK_EQ_INT(parse("{\"id\":7,\"name\":\"A\",\"id\":8,\"n\\u0061me2\":\"B\",\"\":\"empty\","
                       "\"a\\\\b\":1,\"a\\bb\":2,\"x\\u0000y\":3}"),
                 0);
    CHECK_EQ_INT(g_j.tok[0].count, 8);
    CHECK(int_is(json_get(&g_j, 0, "id"), 7)); /* the first of two */
    CHECK(string_is(json_get(&g_j, 0, "name"), "A"));
    CHECK(string_is(json_get(&g_j, 0, "name2"), "B")); /* an escaped key */
    CHECK(string_is(json_get(&g_j, 0, ""), "empty"));
    CHECK(int_is(json_get(&g_j, 0, "a\\b"), 1));
    CHECK(int_is(json_get(&g_j, 0, "a\bb"), 2));
    CHECK_EQ_INT(json_get(&g_j, 0, "x"), JSON_NONE); /* a key holding \u0000 matches nothing */
    CHECK_EQ_INT(json_get(&g_j, 0, "nam"), JSON_NONE);
    CHECK_EQ_INT(json_get(&g_j, 0, "name22"), JSON_NONE);
    CHECK_EQ_INT(json_get(&g_j, 0, "Name"), JSON_NONE);
    CHECK_EQ_INT(json_get(&g_j, 0, "missing"), JSON_NONE);
    CHECK_EQ_INT(json_get(&g_j, 2, "id"), JSON_NONE); /* not an object */
    CHECK_EQ_INT(json_get(&g_j, g_j.n, "id"), JSON_NONE);
    CHECK_EQ_INT(json_get(&g_j, JSON_NONE, "id"), JSON_NONE); /* a failed lookup can be chained */
}

static void test_strings(void)
{
    static const char* const want[] = {"\"\\/\b\f\n\r\t", "\xc3\xa9\xc3\xa9", "\xe4\xb8\xad", "\xf0\x9f\x98\x80",
                                       "\xf4\x8f\xbf\xbf", "A\x7f", BISMILLAH " x", "\xef\xbf\xbd", ""};
    CHECK_EQ_INT(parse("[\"\\\"\\\\\\/\\b\\f\\n\\r\\t\",\"\\u00e9\\u00E9\",\"\\u4e2d\",\"\\ud83d\\ude00\","
                       "\"\\udbff\\udfff\",\"\\u0041\\u007f\",\"" BISMILLAH " \\u0078\",\"\xef\xbf\xbd\",\"\"]"),
                 0);
    CHECK(container_is(0, JSON_ARRAY, 9));
    uint32_t t = 1;
    for(size_t i = 0; i < sizeof(want) / sizeof(want[0]) && t < g_j.n; i++, t = g_j.tok[t].next)
        CHECK(string_is(t, want[i]));

    /* Room for the text and its NUL, and one byte less. */
    char out[8];
    CHECK_EQ_INT(json_string(&g_j, 3, out, 4), 3);
    memset(out, 'x', sizeof(out));
    CHECK_EQ_INT(json_string(&g_j, 3, out, 3), -1);
    CHECK_EQ_INT(out[0], 0);
    CHECK_EQ_INT(json_string(&g_j, 9, out, 1), 0);
    CHECK_EQ_INT(json_string(&g_j, 9, out, 0), -1);
    CHECK_EQ_INT(json_string(&g_j, 0, out, sizeof(out)), -1); /* an array */
    CHECK_EQ_INT(json_string(&g_j, g_j.n, out, sizeof(out)), -1);

    /* The grammar allows these; json_string refuses them. */
    static const char* const refused[] = {
        "\"\\ud83d\"",        /* a high surrogate alone */
        "\"\\ud83dx\"",       /* followed by a character */
        "\"\\ud83d\\n\"",     /* by another escape */
        "\"\\ud83d\\u0041\"", /* by a character that is not a surrogate */
        "\"\\ud83d\\ud83d\"", /* by a high surrogate */
        "\"\\ud83d\\ue000\"", /* by a character past the low surrogates */
        "\"\\ude00\"",        /* a low surrogate alone */
        "\"\\ude00\\ud83d\"", /* a pair the wrong way round */
        "\"\\u0000\"",        /* NUL */
        "\"a\\u0000b\"",
    };
    for(size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
    {
        CHECK_EQ_INT(parse(refused[i]), 0);
        memset(out, 'x', sizeof(out));
        CHECK_EQ_INT(json_string(&g_j, 0, out, sizeof(out)), -1);
        CHECK_EQ_INT(out[0], 0);
    }
}

static void test_refusals(void)
{
    static const struct text bad[] = {
        /* Not one value. */
        TEXT(""), TEXT(" \n"), TEXT("1 2"), TEXT("{} x"), TEXT("[1]]"), TEXT("nulll"), TEXT("truex"),
        TEXT("\"a\"\"b\""),
        /* Commas: trailing, leading, doubled, missing. */
        TEXT("[1,]"), TEXT("{\"a\":1,}"), TEXT("[,1]"), TEXT("{,}"), TEXT("[1,,2]"), TEXT(","), TEXT("[1 2]"),
        TEXT("{\"a\":1 \"b\":2}"),
        /* Numbers: leading zeros, missing digits, signs, other notations. */
        TEXT("01"), TEXT("-01"), TEXT("00"), TEXT("-"), TEXT("+1"), TEXT(".5"), TEXT("1."), TEXT("1.e3"),
        TEXT("1e"), TEXT("1e+"), TEXT("--1"), TEXT("0x10"), TEXT("1_000"), TEXT("NaN"), TEXT("Infinity"),
        TEXT("-Infinity"),
        /* Words. */
        TEXT("nul"), TEXT("True"), TEXT("NULL"), TEXT("undefined"),
        /* Comments. */
        TEXT("/* c */ 1"), TEXT("1 // c"), TEXT("# c\n1"),
        /* Keys, colons and brackets. */
        TEXT("'a'"), TEXT("{a:1}"), TEXT("{\"a\" 1}"), TEXT("{\"a\":}"), TEXT("{\"a\"}"), TEXT("{1:2}"),
        TEXT("[1:2]"), TEXT("["), TEXT("]"), TEXT("{"), TEXT("}"), TEXT("[}"), TEXT("{]"), TEXT("[1}"),
        TEXT("{\"a\":1]"),
        /* Whitespace RFC 8259 does not define, and a byte order mark. */
        TEXT("\v1"), TEXT("\f1"), TEXT("\xc2\xa0" "1"), TEXT("\xef\xbb\xbf{}"),
        /* Strings: unclosed, control characters, escapes. */
        TEXT("\"abc"), TEXT("\"\\\""), TEXT("\"\x01\""), TEXT("\"a\tb\""), TEXT("\"\n\""), TEXT("\"\x1f\""),
        TEXT("\"\0\""), TEXT("\"\\x\""), TEXT("\"\\a\""), TEXT("\"\\'\""), TEXT("\"\\0\""), TEXT("\"\\ \""),
        TEXT("\"\\U0041\""), TEXT("\"\\u12\""), TEXT("\"\\u12g4\""), TEXT("\"\\u"), TEXT("\"\\"),
        /* UTF-8: overlong forms, surrogates, past U+10FFFF, continuation
           bytes stray or missing, bytes UTF-8 never uses. */
        TEXT("\"\xc0\xaf\""), TEXT("\"\xc1\xbf\""), TEXT("\"\xe0\x80\xaf\""), TEXT("\"\xf0\x80\x80\xaf\""),
        TEXT("\"\xed\xa0\x80\""), TEXT("\"\xed\xbf\xbf\""), TEXT("\"\xf4\x90\x80\x80\""),
        TEXT("\"\xf5\x80\x80\x80\""), TEXT("\"\x80\""), TEXT("\"\xbf\""), TEXT("\"\xe2\x82\""), TEXT("\"\xd8\""),
        TEXT("\"\xe2\x28\xa1\""), TEXT("\"\xfe\""), TEXT("\"\xff\""), TEXT("\"\xf8\x88\x80\x80\x80\""),
    };
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        check_refused(bad[i].s, bad[i].len);

    /* Accepted, at the edge of the refusals: the smallest and largest code
       point of each length, the ones around the surrogates, DEL, a U+FFFD
       written as such, escapes the grammar allows, whitespace everywhere
       it may be. */
    static const struct text good[] = {
        TEXT("\"\x7f\""), TEXT("\"\xc2\x80\""), TEXT("\"\xdf\xbf\""), TEXT("\"\xe0\xa0\x80\""),
        TEXT("\"\xed\x9f\xbf\""), TEXT("\"\xee\x80\x80\""), TEXT("\"\xef\xbf\xbd\""), TEXT("\"\xf0\x90\x80\x80\""),
        TEXT("\"\xf4\x8f\xbf\xbf\""), TEXT("\"\\ud800\""), TEXT("\"\\u0000\""),
        TEXT(" { \"a\" : [ 1 , 2 ] , \"b\" : { } } "),
    };
    for(size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++)
        CHECK_EQ_INT(parse_n(good[i].s, good[i].len, MAX_TOKENS), 0);
}

/* Every beginning of a document, cut at each byte, is refused. */
static void test_truncated(void)
{
    const char* text = "{\"a\":[1,-2.5e3,true,false,null,\"\\u00e9\\n" BISMILLAH "\"],\"b\":{\"c\":{}}}";
    size_t len = strlen(text);
    CHECK_EQ_INT(parse(text), 0);
    for(size_t k = 0; k < len; k++)
        check_refused(text, k);
}

/* n arrays inside one another around 1, or n objects ({"a": ... }); its
   length in *len. */
static char* nested(size_t n, int objects, size_t* len)
{
    const char* open = objects ? "{\"a\":" : "[";
    size_t o = strlen(open);
    *len = n * (o + 1) + 1;
    char* s = malloc(*len);
    if(!s)
        abort();
    for(size_t i = 0; i < n; i++)
    {
        memcpy(s + i * o, open, o);
        s[*len - 1 - i] = objects ? '}' : ']';
    }
    s[n * o] = '1';
    return s;
}

static void test_depth(void)
{
    size_t len;
    char* s = nested(JSON_MAX_DEPTH, 0, &len);
    CHECK_EQ_INT(parse_n(s, len, MAX_TOKENS), 0);
    CHECK_EQ_INT(g_j.n, JSON_MAX_DEPTH + 1);
    CHECK(container_is(JSON_MAX_DEPTH - 1, JSON_ARRAY, 1));
    CHECK(int_is(JSON_MAX_DEPTH, 1));
    free(s);
    s = nested(JSON_MAX_DEPTH + 1, 0, &len);
    check_refused(s, len);
    free(s);

    s = nested(JSON_MAX_DEPTH, 1, &len);
    CHECK_EQ_INT(parse_n(s, len, MAX_TOKENS), 0);
    CHECK_EQ_INT(g_j.n, 2 * JSON_MAX_DEPTH + 1);
    CHECK(int_is(2 * JSON_MAX_DEPTH, 1));
    free(s);
    s = nested(JSON_MAX_DEPTH + 1, 1, &len);
    check_refused(s, len);
    free(s);

    /* A megabyte of [ is refused at the depth limit, without recursion. */
    len = 1 << 20;
    s = malloc(len);
    if(!s)
        abort();
    memset(s, '[', len);
    check_refused(s, len);
    free(s);
}

static void test_limits(void)
{
    CHECK_EQ_INT(parse_n("[1,2,3]", 7, 4), 0);
    CHECK_EQ_INT(parse_n("[1,2,3]", 7, 3), -1);
    CHECK(!g_j.tok && !g_j.n);
    CHECK_EQ_INT(parse_n("{\"a\":1}", 7, 2), -1); /* the key is a token */
    CHECK_EQ_INT(parse_n("{\"a\":1}", 7, 3), 0);
    CHECK_EQ_INT(parse_n("[[]]", 4, 1), -1); /* the limit met as an array opens */
    CHECK_EQ_INT(parse_n("1", 1, 0), -1);

    /* 1000 elements: the tokens grow past their first size. */
    const uint32_t count = 1000;
    size_t len = 2 * count + 1;
    char* s = malloc(len);
    if(!s)
        abort();
    for(uint32_t i = 0; i < count; i++)
        memcpy(s + 2 * i, i ? ",0" : "[0", 2);
    s[len - 1] = ']';
    CHECK_EQ_INT(parse_n(s, len, count), -1);
    CHECK_EQ_INT(parse_n(s, len, count + 1), 0);
    CHECK(container_is(0, JSON_ARRAY, count));
    uint32_t t = 1, seen = 0;
    for(; t < g_j.n && seen < count; t = g_j.tok[t].next)
        seen += int_is(t, 0);
    CHECK_EQ_INT(seen, count);
    CHECK_EQ_INT(t, count + 1);
    CHECK_EQ_INT(parse_n(s, len, UINT32_MAX), 0);
    free(s);

    /* Refused from its length alone: reading would run past the one
       byte given. */
    s = malloc(1);
    if(!s)
        abort();
    s[0] = '[';
    CHECK_EQ_INT(parse_n(s, (size_t)UINT32_MAX, MAX_TOKENS), -1);
    free(s);

    /* json_free on a zeroed struct, twice. */
    struct json z;
    memset(&z, 0, sizeof(z));
    json_free(&z);
    json_free(&z);
    CHECK(!z.tok && !z.n);
}

static void test_ints(void)
{
    CHECK_EQ_INT(parse("[0,-0,42,-42,9223372036854775807,-9223372036854775808,"
                       "9223372036854775808,-9223372036854775809,18446744073709551616,1.0,1e3,1E3,-1.5,0e0,\"1\"]"),
                 0);
    CHECK(int_is(1, 0));
    CHECK(int_is(2, 0));
    CHECK(int_is(3, 42));
    CHECK(int_is(4, -42));
    CHECK(int_is(5, INT64_MAX));
    CHECK(int_is(6, INT64_MIN));
    int64_t v;
    for(uint32_t t = 7; t <= 15; t++)
        CHECK_EQ_INT(json_int(&g_j, t, &v), -1);
    CHECK_EQ_INT(json_int(&g_j, 0, &v), -1); /* an array */
    CHECK_EQ_INT(json_int(&g_j, g_j.n, &v), -1);
}

/* Reciters 184 and 190, and reciter 39 with two of its ten recitations,
   the first named in Arabic, as https://www.mp3quran.net/api/v3/reciters
   (language=eng) gave them on 2026-12-21. */
static const char g_reciters[] =
    "{\"reciters\":[{\"id\":184,\"name\":\"Rogayah Sulong\",\"letter\":\"R\","
    "\"date\":\"2025-08-30T21:47:54.000000Z\",\"moshaf\":[{\"id\":184,"
    "\"name\":\"Rewayat Hafs A'n Assem - Murattal\",\"rewaya_id\":1,"
    "\"server\":\"https://cdn.mp3quran.net/audio/rogayah-sulong/r1/\",\"surah_total\":1,"
    "\"moshaf_type\":11,\"surah_list\":\"36\"}]},"
    "{\"id\":190,\"name\":\"Muhammad Al-Hafiz\",\"letter\":\"M\","
    "\"date\":\"2025-08-30T21:47:54.000000Z\",\"moshaf\":[{\"id\":190,"
    "\"name\":\"Rewayat Hafs A'n Assem - Murattal\",\"rewaya_id\":1,"
    "\"server\":\"https://cdn.mp3quran.net/audio/muhammad-hafiz/r1/\",\"surah_total\":3,"
    "\"moshaf_type\":11,\"surah_list\":\"1,19,31\"}]},"
    "{\"id\":39,\"name\":\"Saber Abdulhakm\",\"letter\":\"S\","
    "\"date\":\"2026-12-11T17:07:42.000000Z\",\"moshaf\":[{\"id\":322,"
    "\"name\":\"\xd8\xad\xd9\x81\xd8\xb5 \xd8\xb9\xd9\x86 \xd8\xb9\xd8\xa7\xd8\xb5\xd9\x85 - Murattal\","
    "\"rewaya_id\":1,\"server\":\"https://cdn.mp3quran.net/audio/saber-abdulhakam/r2/\","
    "\"surah_total\":114,\"moshaf_type\":11,\"surah_list\":\"1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,"
    "16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,"
    "46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,"
    "76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,"
    "105,106,107,108,109,110,111,112,113,114\"},"
    "{\"id\":39,\"name\":\"Rewayat Hafs A'n Assem - Murattal\",\"rewaya_id\":1,"
    "\"server\":\"https://cdn.mp3quran.net/audio/saber-abdulhakam/r1/\",\"surah_total\":114,"
    "\"moshaf_type\":11,\"surah_list\":\"1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,"
    "22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,"
    "52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,"
    "82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,"
    "109,110,111,112,113,114\"}]}]}";

static void test_sample(void)
{
    static const int64_t ids[] = {184, 190, 39};
    static const char* const names[] = {"Rogayah Sulong", "Muhammad Al-Hafiz", "Saber Abdulhakm"};
    static const uint32_t recitations[] = {1, 1, 2};
    CHECK_EQ_INT(parse_n(g_reciters, sizeof(g_reciters) - 1, MAX_TOKENS), 0);
    uint32_t list = json_get(&g_j, 0, "reciters");
    CHECK(container_is(list, JSON_ARRAY, 3));
    if(!container_is(list, JSON_ARRAY, 3))
        return;
    uint32_t r = list + 1, last = 0;
    for(int i = 0; i < 3; i++, r = g_j.tok[r].next)
    {
        CHECK(container_is(r, JSON_OBJECT, 5));
        CHECK(int_is(json_get(&g_j, r, "id"), ids[i]));
        CHECK(string_is(json_get(&g_j, r, "name"), names[i]));
        CHECK(container_is(json_get(&g_j, r, "moshaf"), JSON_ARRAY, recitations[i]));
        last = r;
    }
    CHECK_EQ_INT(r, g_j.n);
    CHECK(string_is(json_get(&g_j, list + 1, "date"), "2025-08-30T21:47:54.000000Z"));

    /* The last reciter's two recitations. */
    uint32_t first = json_get(&g_j, last, "moshaf") + 1;
    CHECK(container_is(first, JSON_OBJECT, 7));
    CHECK(string_is(json_get(&g_j, first, "name"),
                    "\xd8\xad\xd9\x81\xd8\xb5 \xd8\xb9\xd9\x86 \xd8\xb9\xd8\xa7\xd8\xb5\xd9\x85 - Murattal"));
    CHECK(string_is(json_get(&g_j, first, "server"), "https://cdn.mp3quran.net/audio/saber-abdulhakam/r2/"));
    CHECK(int_is(json_get(&g_j, first, "surah_total"), 114));
    char surahs[512];
    long n = json_string(&g_j, json_get(&g_j, first, "surah_list"), surahs, sizeof(surahs));
    CHECK_EQ_INT(n, 347);
    CHECK(n == 347 && !strncmp(surahs, "1,2,3,", 6) && !strcmp(surahs + n - 8, ",113,114"));
    uint32_t second = g_j.tok[first].next;
    CHECK(int_is(json_get(&g_j, second, "id"), 39));
    CHECK(string_is(json_get(&g_j, second, "name"), "Rewayat Hafs A'n Assem - Murattal"));
    CHECK_EQ_INT(g_j.tok[second].next, g_j.n);
    CHECK_EQ_INT(json_get(&g_j, last, "Moshaf"), JSON_NONE);
}

int main(void)
{
    test_values();
    test_nested();
    test_get();
    test_strings();
    test_refusals();
    test_truncated();
    test_depth();
    test_limits();
    test_ints();
    test_sample();
    json_free(&g_j);
    return check_report("test_json");
}
