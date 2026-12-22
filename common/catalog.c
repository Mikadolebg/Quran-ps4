#include "catalog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "json.h"

/* A recitation is at most this many tokens in the parse; the cap on the
   whole text keeps the token array bounded. */
#define TOKENS_PER_BYTE_MAX 1

int catalog_valid_id(const char* id)
{
    if(!id[0] || strlen(id) >= CATALOG_ID_MAX)
        return 0;
    for(const char* c = id; *c; c++)
        if(!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
            return 0;
    return 1;
}

/* An http(s) template naming the surah once, with no space nor quote. */
static int valid_template(const char* url)
{
    if(strncmp(url, "https://", 8) != 0 && strncmp(url, "http://", 7) != 0)
        return 0;
    int marks = 0;
    for(const char* c = url; *c; c++)
    {
        if((unsigned char)*c <= ' ' || *c == '"' || *c == '\\' || *c == 0x7f)
            return 0;
        if(!strncmp(c, "{sss}", 5) || !strncmp(c, "{s}", 3))
            marks++;
    }
    return marks == 1;
}

int catalog_parse_surahs(const char* spec, uint8_t bits[(SURAH_COUNT + 7) / 8])
{
    memset(bits, 0, (SURAH_COUNT + 7) / 8);
    const char* p = spec;
    if(!*p)
        return -1;
    for(;;)
    {
        char* end;
        long a = strtol(p, &end, 10), b = a;
        if(end == p || *p < '0' || *p > '9')
            return -1;
        p = end;
        if(*p == '-')
        {
            if(p[1] < '0' || p[1] > '9')
                return -1;
            b = strtol(p + 1, &end, 10);
            p = end;
        }
        if(a < 1 || b > SURAH_COUNT || a > b)
            return -1;
        for(long n = a; n <= b; n++)
            bits[(n - 1) / 8] |= (uint8_t)(1u << ((n - 1) % 8));
        if(!*p)
            return 0;
        if(*p != ',')
            return -1;
        p++;
    }
}

int recitation_has(const struct recitation* r, int surah)
{
    return surah >= 1 && surah <= SURAH_COUNT && (r->surahs[(surah - 1) / 8] >> ((surah - 1) % 8) & 1);
}

int recitation_count(const struct recitation* r)
{
    int n = 0;
    for(int s = 1; s <= SURAH_COUNT; s++)
        n += recitation_has(r, s);
    return n;
}

int recitation_url(const struct recitation* r, int mirror, int surah, char* out, size_t cap)
{
    if(mirror < 0 || mirror >= r->mirrors || surah < 1 || surah > SURAH_COUNT)
        return -1;
    const char* t = r->urls[mirror];
    const char* mark = strstr(t, "{sss}");
    int padded = mark != NULL;
    if(!mark)
        mark = strstr(t, "{s}");
    if(!mark)
        return -1;
    int n = snprintf(out, cap, padded ? "%.*s%03d%s" : "%.*s%d%s", (int)(mark - t), t, surah,
                     mark + (padded ? 5 : 3));
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

/* The string at token t into out: 1 when it is one and fits. */
static int text_of(const struct json* j, uint32_t t, char* out, size_t cap)
{
    return t != JSON_NONE && json_string(j, t, out, cap) >= 0;
}

/* Reads the recitation at token obj into r: 0, or -1 when a field is
   missing or out of bounds. */
static int read_recitation(const struct json* j, uint32_t obj, struct recitation* r)
{
    memset(r, 0, sizeof(*r));
    char surahs[512];
    if(j->tok[obj].type != JSON_OBJECT || !text_of(j, json_get(j, obj, "id"), r->id, sizeof(r->id)) ||
       !catalog_valid_id(r->id) || !text_of(j, json_get(j, obj, "reciter"), r->reciter, sizeof(r->reciter)) ||
       !r->reciter[0] || !text_of(j, json_get(j, obj, "riwaya"), r->riwaya, sizeof(r->riwaya)) ||
       !catalog_valid_id(r->riwaya) || !text_of(j, json_get(j, obj, "style"), r->style, sizeof(r->style)) ||
       !catalog_valid_id(r->style) || !text_of(j, json_get(j, obj, "surahs"), surahs, sizeof(surahs)) ||
       catalog_parse_surahs(surahs, r->surahs) != 0)
        return -1;
    uint32_t ar = json_get(j, obj, "reciter_ar");
    if(ar != JSON_NONE && !text_of(j, ar, r->reciter_ar, sizeof(r->reciter_ar)))
        return -1;
    uint32_t urls = json_get(j, obj, "urls");
    if(urls == JSON_NONE || j->tok[urls].type != JSON_ARRAY)
        return -1;
    uint32_t u = urls + 1;
    for(uint32_t i = 0; i < j->tok[urls].count; i++, u = j->tok[u].next)
    {
        char url[CATALOG_URL_MAX];
        /* Mirrors past the first CATALOG_MIRRORS, or out of bounds, are
           left out. */
        if(r->mirrors < CATALOG_MIRRORS && text_of(j, u, url, sizeof(url)) && valid_template(url))
            memcpy(r->urls[r->mirrors++], url, sizeof(url));
    }
    return r->mirrors ? 0 : -1;
}

/* r's mirrors that `into` lacks are added after its own. */
static void merge(struct recitation* into, const struct recitation* r)
{
    for(int i = 0; i < r->mirrors && into->mirrors < CATALOG_MIRRORS; i++)
    {
        int known = 0;
        for(int k = 0; k < into->mirrors; k++)
            known |= !strcmp(into->urls[k], r->urls[i]);
        if(!known)
            memcpy(into->urls[into->mirrors++], r->urls[i], CATALOG_URL_MAX);
    }
    for(size_t b = 0; b < sizeof(into->surahs); b++)
        into->surahs[b] |= r->surahs[b];
}

static struct recitation* find_mut(struct catalog* c, const char* id)
{
    for(size_t i = 0; i < c->count; i++)
        if(!strcmp(c->list[i].id, id))
            return &c->list[i];
    return NULL;
}

int catalog_add(struct catalog* c, const char* text, size_t len, int repo)
{
    if(len > CATALOG_REPO_BYTES)
        return -1;
    struct json j;
    if(json_parse(&j, text, len, (uint32_t)len * TOKENS_PER_BYTE_MAX + 16) != 0)
        return -1;
    char format[32];
    uint32_t list = json_get(&j, 0, "recitations");
    if(!text_of(&j, json_get(&j, 0, "format"), format, sizeof(format)) || strcmp(format, "quran-repo/1") != 0 ||
       list == JSON_NONE || j.tok[list].type != JSON_ARRAY)
    {
        json_free(&j);
        return -1;
    }
    int read = 0;
    uint32_t t = list + 1;
    for(uint32_t i = 0; i < j.tok[list].count; i++, t = j.tok[t].next)
    {
        struct recitation r;
        if(read_recitation(&j, t, &r) != 0)
            continue;
        r.repo = (uint8_t)repo;
        struct recitation* known = find_mut(c, r.id);
        if(known)
            merge(known, &r);
        else
        {
            if(c->count == CATALOG_MAX)
                break;
            if(c->count == c->cap)
            {
                size_t cap = c->cap ? 2 * c->cap : 256;
                struct recitation* grown = realloc(c->list, cap * sizeof(*grown));
                if(!grown)
                    break;
                c->list = grown;
                c->cap = cap;
            }
            c->list[c->count++] = r;
        }
        read++;
    }
    json_free(&j);
    return read;
}

void catalog_free(struct catalog* c)
{
    free(c->list);
    memset(c, 0, sizeof(*c));
}

static int by_reciter(const void* a, const void* b)
{
    const struct recitation *x = a, *y = b;
    int d = strcasecmp(x->reciter, y->reciter);
    if(!d)
        d = strcmp(x->riwaya, y->riwaya);
    if(!d)
        d = strcmp(x->style, y->style);
    return d ? d : strcmp(x->id, y->id);
}

void catalog_sort(struct catalog* c)
{
    if(c->count > 1)
        qsort(c->list, c->count, sizeof(c->list[0]), by_reciter);
}

const struct recitation* catalog_find(const struct catalog* c, const char* id)
{
    return find_mut((struct catalog*)c, id);
}
