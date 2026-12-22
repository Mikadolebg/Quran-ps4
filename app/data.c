#include "data.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "file.h"
#include "library.h"
#include "paths.h"
#include "repos.h"
#include "surah.h"

void data_free(struct data* d)
{
    catalog_free(&d->catalog);
    free(d->fav);
    free(d->fav_reciters);
    free(d->files);
    memset(d, 0, sizeof(*d));
}

size_t data_load_catalog(struct data* d, const char* builtin, size_t len)
{
    catalog_free(&d->catalog);
    repos_load(&d->catalog, builtin, len);
    return d->catalog.count;
}

long data_recitation(const struct data* d, const char* id)
{
    for(size_t i = 0; i < d->catalog.count; i++)
        if(!strcmp(d->catalog.list[i].id, id))
            return (long)i;
    return -1;
}

/* Parses "id:surah" and what follows it: 0 with *rest past the surah, or
   -1. */
static int parse_track(const char* line, char id[QR_ID_MAX], int* surah, const char** rest)
{
    const char* colon = strchr(line, ':');
    if(!colon || colon == line || (size_t)(colon - line) >= QR_ID_MAX)
        return -1;
    for(const char* c = line; c < colon; c++)
        if(!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
            return -1;
    char* end;
    long n = strtol(colon + 1, &end, 10);
    if(end == colon + 1 || n < 1 || n > SURAH_COUNT)
        return -1;
    memcpy(id, line, (size_t)(colon - line));
    id[colon - line] = 0;
    *surah = (int)n;
    *rest = end;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Favourite reciters                                                  */

static int add_fav_reciter(struct data* d, const char* id)
{
    char (*grown)[QR_ID_MAX] = realloc(d->fav_reciters, (d->nfav_reciters + 1) * sizeof(*grown));
    if(!grown)
        return -1;
    d->fav_reciters = grown;
    snprintf(d->fav_reciters[d->nfav_reciters++], QR_ID_MAX, "%s", id);
    return 0;
}

void data_load_fav_reciters(struct data* d)
{
    free(d->fav_reciters);
    d->fav_reciters = NULL;
    d->nfav_reciters = 0;
    size_t len;
    char* text = repos_read_file(QR_FAV_RECITERS, &len);
    for(char* line = text; line && *line;)
    {
        char* end = strchr(line, '\n');
        if(end)
            *end = 0;
        char* cr = strchr(line, '\r');
        if(cr)
            *cr = 0;
        if(catalog_valid_id(line) && !data_is_fav_reciter(d, line) && add_fav_reciter(d, line) != 0)
            break;
        line = end ? end + 1 : NULL;
    }
    free(text);
}

int data_save_fav_reciters(const struct data* d)
{
    size_t cap = d->nfav_reciters * (QR_ID_MAX + 1) + 1, len = 0;
    char* text = malloc(cap);
    if(!text)
        return -1;
    text[0] = 0;
    for(size_t i = 0; i < d->nfav_reciters; i++)
        len += (size_t)snprintf(text + len, cap - len, "%s\n", d->fav_reciters[i]);
    int rc = file_replace(QR_FAV_RECITERS, text, len, 0644);
    free(text);
    return rc;
}

int data_is_fav_reciter(const struct data* d, const char* id)
{
    for(size_t i = 0; i < d->nfav_reciters; i++)
        if(!strcmp(d->fav_reciters[i], id))
            return 1;
    return 0;
}

int data_toggle_fav_reciter(struct data* d, const char* id)
{
    for(size_t i = 0; i < d->nfav_reciters; i++)
        if(!strcmp(d->fav_reciters[i], id))
        {
            memmove(&d->fav_reciters[i], &d->fav_reciters[i + 1],
                    (d->nfav_reciters - i - 1) * sizeof(d->fav_reciters[0]));
            d->nfav_reciters--;
            return 0;
        }
    if(!catalog_valid_id(id))
        return 0;
    return add_fav_reciter(d, id) == 0 ? 1 : -1;
}

int data_set_fav_reciter(struct data* d, const char* id, int on)
{
    if(data_is_fav_reciter(d, id) == !!on)
        return 0;
    return data_toggle_fav_reciter(d, id) < 0 ? -1 : 1;
}

/* ------------------------------------------------------------------ */
/* Favourites                                                          */

void data_load_favourites(struct data* d)
{
    free(d->fav);
    d->fav = NULL;
    d->nfav = 0;
    size_t len;
    char* text = repos_read_file(QR_FAVOURITES, &len);
    size_t cap = 0;
    for(char* line = text; line && *line;)
    {
        char* end = strchr(line, '\n');
        if(end)
            *end = 0;
        struct favourite f;
        const char* rest;
        if(parse_track(line, f.id, &f.surah, &rest) == 0 && !data_is_favourite(d, f.id, f.surah))
        {
            f.added = strtoll(rest, NULL, 10);
            if(d->nfav == cap)
            {
                cap = cap ? 2 * cap : 64;
                struct favourite* grown = realloc(d->fav, cap * sizeof(*grown));
                if(!grown)
                    break;
                d->fav = grown;
            }
            d->fav[d->nfav++] = f;
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    data_sort_favourites(d, d->fav_order);
}

int data_save_favourites(const struct data* d)
{
    size_t cap = d->nfav * (QR_ID_MAX + 32) + 1, len = 0;
    char* text = malloc(cap);
    if(!text)
        return -1;
    text[0] = 0;
    for(size_t i = 0; i < d->nfav; i++)
        len += (size_t)snprintf(text + len, cap - len, "%s:%d %lld\n", d->fav[i].id, d->fav[i].surah,
                                (long long)d->fav[i].added);
    int rc = file_replace(QR_FAVOURITES, text, len, 0644);
    free(text);
    return rc;
}

int data_is_favourite(const struct data* d, const char* id, int surah)
{
    for(size_t i = 0; i < d->nfav; i++)
        if(d->fav[i].surah == surah && !strcmp(d->fav[i].id, id))
            return 1;
    return 0;
}

int data_toggle_favourite(struct data* d, const char* id, int surah, int64_t now)
{
    for(size_t i = 0; i < d->nfav; i++)
        if(d->fav[i].surah == surah && !strcmp(d->fav[i].id, id))
        {
            memmove(&d->fav[i], &d->fav[i + 1], (d->nfav - i - 1) * sizeof(d->fav[0]));
            d->nfav--;
            return 0;
        }
    struct favourite* grown = realloc(d->fav, (d->nfav + 1) * sizeof(*grown));
    if(!grown)
        return 0;
    d->fav = grown;
    struct favourite* f = &d->fav[d->nfav++];
    snprintf(f->id, sizeof(f->id), "%s", id);
    f->surah = surah;
    f->added = now;
    data_sort_favourites(d, d->fav_order);
    return 1;
}

int data_set_favourite(struct data* d, const char* id, int surah, int on, int64_t now)
{
    if(data_is_favourite(d, id, surah) == !!on)
        return 0;
    return data_toggle_favourite(d, id, surah, now) == !!on ? 1 : -1;
}

/* The favourites' sort reads the catalog to compare reciters. */
static const struct data* g_sorting;

static int reciter_cmp(const char* a, const char* b)
{
    long ia = data_recitation(g_sorting, a), ib = data_recitation(g_sorting, b);
    /* By the catalog's order (reciters A to Z); unknown ones last, by id. */
    if(ia >= 0 && ib >= 0)
        return ia < ib ? -1 : ia > ib;
    if(ia >= 0 || ib >= 0)
        return ia >= 0 ? -1 : 1;
    return strcmp(a, b);
}

static int by_surah(const void* x, const void* y)
{
    const struct favourite *a = x, *b = y;
    return a->surah != b->surah ? a->surah - b->surah : reciter_cmp(a->id, b->id);
}

static int by_reciter(const void* x, const void* y)
{
    const struct favourite *a = x, *b = y;
    int c = reciter_cmp(a->id, b->id);
    return c ? c : a->surah - b->surah;
}

static int by_added(const void* x, const void* y)
{
    const struct favourite *a = x, *b = y;
    return a->added != b->added ? (a->added > b->added ? -1 : 1) : by_surah(x, y);
}

void data_sort_favourites(struct data* d, int order)
{
    d->fav_order = order >= 0 && order < FAV_ORDER_COUNT ? order : FAV_BY_SURAH;
    if(d->nfav < 2)
        return;
    g_sorting = d;
    qsort(d->fav, d->nfav, sizeof(d->fav[0]),
          d->fav_order == FAV_BY_RECITER ? by_reciter : d->fav_order == FAV_BY_ADDED ? by_added : by_surah);
    g_sorting = NULL;
}

/* ------------------------------------------------------------------ */
/* Files                                                               */

static struct file_item* add_file(struct data* d, size_t* cap, const char* id, int surah)
{
    for(size_t i = 0; i < d->nfiles; i++)
        if(d->files[i].surah == surah && !strcmp(d->files[i].id, id))
            return &d->files[i];
    if(d->nfiles == *cap)
    {
        size_t grown_cap = *cap ? 2 * *cap : 128;
        struct file_item* grown = realloc(d->files, grown_cap * sizeof(*grown));
        if(!grown)
            return NULL;
        d->files = grown;
        *cap = grown_cap;
    }
    struct file_item* f = &d->files[d->nfiles++];
    memset(f, 0, sizeof(*f));
    snprintf(f->id, sizeof(f->id), "%s", id);
    f->surah = surah;
    f->size = -1;
    return f;
}

struct scan
{
    struct data* d;
    size_t* cap;
};

/* library_scan()'s: a whole file. */
static void found_whole(void* ctx, const char* id, int surah, uint64_t size)
{
    struct scan* s = ctx;
    struct file_item* f = add_file(s->d, s->cap, id, surah);
    if(!f)
        return;
    f->state = FILE_WHOLE;
    f->held = size;
    f->size = (int64_t)size;
    s->d->disk_bytes += size;
}

static int by_file(const void* x, const void* y)
{
    const struct file_item *a = x, *b = y;
    int c = reciter_cmp(a->id, b->id);
    return c ? c : a->surah - b->surah;
}

/* "QR_DATA/id/NNN.mp3 state held size" (QR_DOWNLOADS): the track and its
   progress. 0, or -1. */
static int parse_download(const char* line, char id[QR_ID_MAX], int* surah, int* state, uint64_t* held,
                          int64_t* size)
{
    size_t root = strlen(QR_DATA);
    if(strncmp(line, QR_DATA "/", root + 1) != 0)
        return -1;
    const char* p = line + root + 1;
    const char* slash = strchr(p, '/');
    if(!slash || slash == p || (size_t)(slash - p) >= QR_ID_MAX)
        return -1;
    unsigned s, st;
    unsigned long long h;
    long long z;
    if(sscanf(slash + 1, "%3u.mp3 %u %llu %lld", &s, &st, &h, &z) != 4 || s < 1 || s > SURAH_COUNT || st > 3)
        return -1;
    memcpy(id, p, (size_t)(slash - p));
    id[slash - p] = 0;
    *surah = (int)s;
    /* The downloader's states: waiting, active, done, failed. */
    *state = st == 0 ? FILE_WAITING : st == 1 ? FILE_ACTIVE : st == 2 ? FILE_WHOLE : FILE_FAILED;
    *held = h;
    *size = z;
    return 0;
}

void data_load_files(struct data* d)
{
    free(d->files);
    d->files = NULL;
    d->nfiles = 0;
    d->disk_bytes = 0;
    size_t cap = 0;
    struct scan s = {d, &cap};
    library_scan(found_whole, &s);
    size_t len;
    char* text = repos_read_file(QR_DOWNLOADS, &len);
    for(char* line = text; line && *line;)
    {
        char* end = strchr(line, '\n');
        if(end)
            *end = 0;
        char id[QR_ID_MAX];
        int surah, state;
        uint64_t held;
        int64_t size;
        if(parse_download(line, id, &surah, &state, &held, &size) == 0)
        {
            /* A file found whole on disk stays so; one only listed (a new
               item starts as FILE_WHOLE, 0) takes the downloader's state. */
            size_t before = d->nfiles;
            struct file_item* f = add_file(d, &cap, id, surah);
            if(f && (d->nfiles > before || f->state != FILE_WHOLE))
            {
                f->state = state;
                f->held = held;
                f->size = size;
            }
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    g_sorting = d;
    if(d->nfiles > 1)
        qsort(d->files, d->nfiles, sizeof(d->files[0]), by_file);
    g_sorting = NULL;
}

const struct file_item* data_file(const struct data* d, const char* id, int surah)
{
    for(size_t i = 0; i < d->nfiles; i++)
        if(d->files[i].surah == surah && !strcmp(d->files[i].id, id))
            return &d->files[i];
    return NULL;
}

void data_forget_file(struct data* d, const char* id, int surah)
{
    for(size_t i = 0; i < d->nfiles; i++)
        if(d->files[i].surah == surah && !strcmp(d->files[i].id, id))
        {
            if(d->files[i].state == FILE_WHOLE)
                d->disk_bytes -= d->files[i].held;
            memmove(&d->files[i], &d->files[i + 1], (d->nfiles - i - 1) * sizeof(d->files[0]));
            d->nfiles--;
            break;
        }
}

int data_delete_file(struct data* d, const char* id, int surah)
{
    char path[300];
    snprintf(path, sizeof(path), "%s/%s/%03d.mp3", QR_DATA, id, surah);
    int rc = unlink(path);
    data_forget_file(d, id, surah);
    return rc;
}

/* ------------------------------------------------------------------ */
/* The tracks played last                                              */

/* "id:surah ms used duration" (QR_POSITIONS) into the list kept, latest
   first, when it is among the QR_RECENT_MAX latest; used[] holds the
   kept ones' used. */
static void keep_recent(struct data* d, uint32_t* used, const char* line)
{
    struct recent r;
    const char* rest;
    if(parse_track(line, r.id, &r.surah, &rest) != 0)
        return;
    char *end, *end2;
    r.ms = strtoll(rest, &end, 10);
    unsigned long u = strtoul(end, &end2, 10);
    r.duration_ms = strtoll(end2, NULL, 10);
    if(end == rest || end2 == end || r.ms < 0)
        return;
    if(r.duration_ms < 0)
        r.duration_ms = 0;
    size_t at = d->nrecent;
    while(at > 0 && used[at - 1] < (uint32_t)u)
        at--;
    if(at >= QR_RECENT_MAX)
        return;
    size_t last = d->nrecent < QR_RECENT_MAX ? d->nrecent : QR_RECENT_MAX - 1;
    memmove(&d->recent[at + 1], &d->recent[at], (last - at) * sizeof(d->recent[0]));
    memmove(&used[at + 1], &used[at], (last - at) * sizeof(used[0]));
    d->recent[at] = r;
    used[at] = (uint32_t)u;
    if(d->nrecent < QR_RECENT_MAX)
        d->nrecent++;
}

void data_load_recent(struct data* d)
{
    uint32_t used[QR_RECENT_MAX];
    d->nrecent = 0;
    size_t len;
    char* text = repos_read_file(QR_POSITIONS, &len);
    for(char* line = text; line && *line;)
    {
        char* end = strchr(line, '\n');
        if(end)
            *end = 0;
        keep_recent(d, used, line);
        line = end ? end + 1 : NULL;
    }
    free(text);
}

int data_write_selection(const struct track_ref* t, size_t n)
{
    size_t cap = n * (QR_ID_MAX + 8) + 1, len = 0;
    char* text = malloc(cap);
    if(!text)
        return -1;
    text[0] = 0;
    for(size_t i = 0; i < n; i++)
        len += (size_t)snprintf(text + len, cap - len, "%s:%d\n", t[i].id, t[i].surah);
    int rc = file_replace(QR_SELECTION, text, len, 0644);
    free(text);
    return rc;
}

int data_write_queue(const char (*ids)[QR_ID_MAX], const int* surahs, size_t n)
{
    size_t cap = n * (QR_ID_MAX + 8) + 1, len = 0;
    char* text = malloc(cap);
    if(!text)
        return -1;
    text[0] = 0;
    for(size_t i = 0; i < n; i++)
        len += (size_t)snprintf(text + len, cap - len, "%s:%d\n", ids[i], surahs[i]);
    int rc = file_replace(QR_QUEUE, text, len, 0644);
    free(text);
    return rc;
}
