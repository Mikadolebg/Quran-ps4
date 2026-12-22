#include "favourites.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog.h"
#include "file.h"
#include "jbuf.h"
#include "paths.h"
#include "protocol.h"
#include "repos.h"
#include "surah.h"
#include "trace.h"

struct fav_surah
{
    char id[QR_ID_MAX];
    int surah;
    int64_t added;
};

static struct
{
    pthread_mutex_t lock; /* every field below */
    struct fav_surah* surahs;
    size_t nsurahs;
    char (*reciters)[QR_ID_MAX];
    size_t nreciters;
    uint32_t seq;
} g = {.lock = PTHREAD_MUTEX_INITIALIZER};

/* Under g.lock: the index of the favourite, or -1. */
static long find_surah(const char* id, int surah)
{
    for(size_t i = 0; i < g.nsurahs; i++)
        if(g.surahs[i].surah == surah && !strcmp(g.surahs[i].id, id))
            return (long)i;
    return -1;
}

static long find_reciter(const char* id)
{
    for(size_t i = 0; i < g.nreciters; i++)
        if(!strcmp(g.reciters[i], id))
            return (long)i;
    return -1;
}

/* Under g.lock: appends a favourite; 0, or -1 without memory. */
static int push_surah(const char* id, int surah, int64_t added)
{
    struct fav_surah* grown = realloc(g.surahs, (g.nsurahs + 1) * sizeof(*grown));
    if(!grown)
        return -1;
    g.surahs = grown;
    struct fav_surah* f = &g.surahs[g.nsurahs++];
    snprintf(f->id, sizeof(f->id), "%s", id);
    f->surah = surah;
    f->added = added;
    return 0;
}

static int push_reciter(const char* id)
{
    char (*grown)[QR_ID_MAX] = realloc(g.reciters, (g.nreciters + 1) * sizeof(*grown));
    if(!grown)
        return -1;
    g.reciters = grown;
    snprintf(g.reciters[g.nreciters++], QR_ID_MAX, "%s", id);
    return 0;
}

/* "id:surah added": 0 with its parts, or -1. */
static int parse_line(char* line, char id[QR_ID_MAX], int* surah, int64_t* added)
{
    char* colon = strchr(line, ':');
    if(!colon)
        return -1;
    *colon = 0;
    char* end;
    long n = strtol(colon + 1, &end, 10);
    if(!catalog_valid_id(line) || end == colon + 1 || n < 1 || n > SURAH_COUNT)
        return -1;
    snprintf(id, QR_ID_MAX, "%s", line);
    *surah = (int)n;
    *added = strtoll(end, NULL, 10);
    return 0;
}

/* The lines of path, each NUL ended in place, to fn. */
static void each_line(const char* path, void (*fn)(char* line))
{
    size_t len;
    char* text = repos_read_file(path, &len);
    for(char* line = text; line && *line;)
    {
        char* end = strchr(line, '\n');
        if(end)
            *end = 0;
        char* cr = strchr(line, '\r');
        if(cr)
            *cr = 0;
        fn(line);
        line = end ? end + 1 : NULL;
    }
    free(text);
}

static void read_surah(char* line)
{
    char id[QR_ID_MAX];
    int surah;
    int64_t added;
    if(parse_line(line, id, &surah, &added) == 0 && find_surah(id, surah) < 0)
        push_surah(id, surah, added);
}

static void read_reciter(char* line)
{
    if(catalog_valid_id(line) && find_reciter(line) < 0)
        push_reciter(line);
}

void favourites_load(void)
{
    pthread_mutex_lock(&g.lock);
    g.nsurahs = g.nreciters = 0;
    each_line(QR_FAVOURITES, read_surah);
    each_line(QR_FAV_RECITERS, read_reciter);
    g.seq++;
    trace("favourites: %zu surahs, %zu reciters", g.nsurahs, g.nreciters);
    pthread_mutex_unlock(&g.lock);
}

void favourites_free(void)
{
    pthread_mutex_lock(&g.lock);
    free(g.surahs);
    free(g.reciters);
    g.surahs = NULL;
    g.reciters = NULL;
    g.nsurahs = g.nreciters = 0;
    pthread_mutex_unlock(&g.lock);
}

/* Under g.lock: the file of the surahs (reciters 0) or of the reciters.
   0, or -1. */
static int save(int reciters)
{
    size_t n = reciters ? g.nreciters : g.nsurahs;
    size_t cap = n * (QR_ID_MAX + 32) + 1, len = 0;
    char* text = malloc(cap);
    if(!text)
        return -1;
    text[0] = 0;
    for(size_t i = 0; i < n; i++)
        if(reciters)
            len += (size_t)snprintf(text + len, cap - len, "%s\n", g.reciters[i]);
        else
            len += (size_t)snprintf(text + len, cap - len, "%s:%d %lld\n", g.surahs[i].id, g.surahs[i].surah,
                                    (long long)g.surahs[i].added);
    int rc = file_replace(reciters ? QR_FAV_RECITERS : QR_FAVOURITES, text, len, 0644);
    free(text);
    if(rc != 0)
        trace("favourites: %s not written (errno %d)", reciters ? QR_FAV_RECITERS : QR_FAVOURITES, errno);
    return rc;
}

/* Under g.lock: the reciter id in or out of the list. */
static int set_reciter(const char* id, int on)
{
    long at = find_reciter(id);
    if((at >= 0) == on)
        return 0;
    char kept[QR_ID_MAX] = "";
    if(on)
    {
        if(push_reciter(id) != 0)
            return -1;
    }
    else
    {
        snprintf(kept, sizeof(kept), "%s", g.reciters[at]);
        memmove(&g.reciters[at], &g.reciters[at + 1], (g.nreciters - (size_t)at - 1) * sizeof(g.reciters[0]));
        g.nreciters--;
    }
    if(save(1) == 0)
        return 1;
    /* Undone: the list stays what the file says. */
    if(on)
        g.nreciters--;
    else
    {
        memmove(&g.reciters[at + 1], &g.reciters[at], (g.nreciters - (size_t)at) * sizeof(g.reciters[0]));
        snprintf(g.reciters[at], QR_ID_MAX, "%s", kept);
        g.nreciters++;
    }
    return -1;
}

/* Under g.lock: the surah in or out of the list. */
static int set_surah(const char* id, int surah, int on, int64_t now)
{
    long at = find_surah(id, surah);
    if((at >= 0) == on)
        return 0;
    struct fav_surah kept;
    memset(&kept, 0, sizeof(kept));
    if(on)
    {
        if(push_surah(id, surah, now) != 0)
            return -1;
    }
    else
    {
        kept = g.surahs[at];
        memmove(&g.surahs[at], &g.surahs[at + 1], (g.nsurahs - (size_t)at - 1) * sizeof(g.surahs[0]));
        g.nsurahs--;
    }
    if(save(0) == 0)
        return 1;
    if(on)
        g.nsurahs--;
    else
    {
        memmove(&g.surahs[at + 1], &g.surahs[at], (g.nsurahs - (size_t)at) * sizeof(g.surahs[0]));
        g.surahs[at] = kept;
        g.nsurahs++;
    }
    return -1;
}

int favourites_set(const char* id, int surah, int on, int64_t now)
{
    if(!catalog_valid_id(id) || surah < 0 || surah > SURAH_COUNT)
        return -1;
    pthread_mutex_lock(&g.lock);
    int rc = surah ? set_surah(id, surah, on != 0, now) : set_reciter(id, on != 0);
    if(rc > 0)
        g.seq++;
    pthread_mutex_unlock(&g.lock);
    return rc;
}

/* "id:surah" at line, which '\n' or its end ends: 0 with its parts (surah
   0 for the reciter), or -1. */
static int parse_track(const char* line, char id[QR_ID_MAX], int* surah)
{
    const char* colon = strchr(line, ':');
    const char* nl = strchr(line, '\n');
    if(!colon || (nl && colon > nl) || colon == line || (size_t)(colon - line) >= QR_ID_MAX || colon[1] < '0' ||
       colon[1] > '9')
        return -1;
    memcpy(id, line, (size_t)(colon - line));
    id[colon - line] = 0;
    long n = strtol(colon + 1, NULL, 10);
    if(!catalog_valid_id(id) || n < 0 || n > SURAH_COUNT)
        return -1;
    *surah = (int)n;
    return 0;
}

/* Under g.lock: the favourite at of the reciters' list or of the surahs'
   taken out. */
static void remove_at(int reciters, long at)
{
    if(reciters)
    {
        memmove(&g.reciters[at], &g.reciters[at + 1], (g.nreciters - (size_t)at - 1) * sizeof(g.reciters[0]));
        g.nreciters--;
    }
    else
    {
        memmove(&g.surahs[at], &g.surahs[at + 1], (g.nsurahs - (size_t)at - 1) * sizeof(g.surahs[0]));
        g.nsurahs--;
    }
}

int favourites_set_list(const char* text, int on, int64_t now)
{
    int changed[2] = {0, 0}, failed = 0;
    pthread_mutex_lock(&g.lock);
    for(const char* line = text; line && *line;)
    {
        char id[QR_ID_MAX];
        int surah;
        if(parse_track(line, id, &surah) == 0)
        {
            int reciter = surah == 0;
            long at = reciter ? find_reciter(id) : find_surah(id, surah);
            if(on && at < 0)
                changed[reciter] += (reciter ? push_reciter(id) : push_surah(id, surah, now)) == 0;
            else if(!on && at >= 0)
            {
                remove_at(reciter, at);
                changed[reciter]++;
            }
        }
        const char* nl = strchr(line, '\n');
        line = nl ? nl + 1 : NULL;
    }
    for(int reciters = 0; reciters < 2; reciters++)
        if(changed[reciters] && save(reciters) != 0)
        {
            /* Undone: the list again as its file has it. */
            if(reciters)
            {
                g.nreciters = 0;
                each_line(QR_FAV_RECITERS, read_reciter);
            }
            else
            {
                g.nsurahs = 0;
                each_line(QR_FAVOURITES, read_surah);
            }
            failed = 1;
        }
    if(changed[0] || changed[1])
        g.seq++;
    int count = changed[0] + changed[1];
    pthread_mutex_unlock(&g.lock);
    trace("favourites: %d %s", count, on ? "added" : "removed");
    return failed ? -1 : count;
}

/* Murattal recitations, Hafs, of the whole Quran: the reciters most
   listened to for decades. */
static const char* const kClassics[] = {
    "mishary-rashid-alafasy-hafs-murattal",     "abdul-basit-abdul-samad-hafs-murattal",
    "mahmoud-khalil-al-husary-hafs-murattal",   "mohamed-siddiq-al-minshawi-hafs-murattal",
    "saad-al-ghamdi-hafs-murattal",             "abdul-rahman-al-sudais-hafs-murattal",
    "maher-al-muaiqly-hafs-murattal",           "saud-al-shuraim-hafs-murattal",
};

int favourites_add_classics(void)
{
    int added = 0;
    for(size_t i = 0; i < sizeof(kClassics) / sizeof(kClassics[0]); i++)
        added += favourites_set(kClassics[i], 0, 1, 0) > 0;
    trace("favourites: %d classic reciters added", added);
    return added;
}

uint32_t favourites_seq(void)
{
    pthread_mutex_lock(&g.lock);
    uint32_t seq = g.seq;
    pthread_mutex_unlock(&g.lock);
    return seq;
}

void favourites_json(struct jbuf* b)
{
    pthread_mutex_lock(&g.lock);
    jb_raw(b, "{\"surahs\":[");
    for(size_t i = 0; i < g.nsurahs; i++)
    {
        jb_raw(b, i ? ",[" : "[");
        jb_str(b, g.surahs[i].id);
        jb_fmt(b, ",%d,%lld]", g.surahs[i].surah, (long long)g.surahs[i].added);
    }
    jb_raw(b, "],\"reciters\":[");
    for(size_t i = 0; i < g.nreciters; i++)
    {
        if(i)
            jb_raw(b, ",");
        jb_str(b, g.reciters[i]);
    }
    jb_raw(b, "]}");
    pthread_mutex_unlock(&g.lock);
}
