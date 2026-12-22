#include "update.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "catalog.h"
#include "clock.h"
#include "conn.h"
#include "file.h"
#include "http.h"
#include "paths.h"
#include "repos.h"
#include "trace.h"

#define CHECK_EVERY_MS (3600 * 1000L)
#define TIMEOUT_MS     20000

static struct
{
    pthread_mutex_t lock;
    pthread_cond_t cond;
    pthread_t thread;
    int started;
    int quit;
    int asked;  /* update_now() since the last pass */
    int force;
    struct conn_slot slot;
    void (*changed)(void);
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .cond = PTHREAD_COND_INITIALIZER};

struct body
{
    char* text;
    size_t len;
};

static int collect(void* ctx, const void* data, size_t len)
{
    struct body* b = ctx;
    if(b->len + len > CATALOG_REPO_BYTES)
        return 1;
    memcpy(b->text + b->len, data, len);
    b->len += len;
    return 0;
}

static int stale(const char* path, int force)
{
    struct stat st;
    return force || stat(path, &st) != 0 || time(NULL) - st.st_mtime >= UPDATE_EVERY_S;
}

/* Fetches url's repository into its copy when stale: 1 when the copy
   changed, 0 otherwise. */
static int fetch_one(const char* url, int force)
{
    char json[300], etag_path[300];
    repos_copy_path(url, ".json", json, sizeof(json));
    repos_copy_path(url, ".etag", etag_path, sizeof(etag_path));
    if(!stale(json, force))
        return 0;
    size_t el = 0;
    char* etag = repos_read_file(etag_path, &el);
    struct body b = {malloc(CATALOG_REPO_BYTES), 0};
    if(!b.text)
    {
        free(etag);
        return 0;
    }
    /* An ETag only when the copy is there to fall back on. */
    struct stat st;
    const char* match = etag && stat(json, &st) == 0 ? etag : NULL;
    struct http_request rq = {url, -1, -1, match, NULL, collect, &b, &g.slot, TIMEOUT_MS};
    struct http_response rs;
    int rc = http_get(&rq, &rs);
    int changed = 0;
    if(rc == HTTP_OK && rs.status == 304)
        utimes(json, NULL); /* still fresh */
    else if(rc == HTTP_OK)
    {
        struct catalog c = {0};
        int n = catalog_add(&c, b.text, b.len, 1);
        catalog_free(&c);
        if(n < 0)
            trace("update: %s is not a repository", url);
        else if(file_replace(json, b.text, b.len, 0644) == 0)
        {
            file_replace(etag_path, rs.etag, strlen(rs.etag), 0644);
            trace("update: %s: %d recitations", url, n);
            changed = 1;
        }
    }
    free(b.text);
    free(etag);
    return changed;
}

static void* update_main(void* arg)
{
    (void)arg;
    pthread_mutex_lock(&g.lock);
    int force = 0;
    while(!g.quit)
    {
        pthread_mutex_unlock(&g.lock);
        char urls[REPOS_MAX][CATALOG_URL_MAX];
        int n = repos_list(urls), changed = 0;
        for(int i = 0; i < n && !conn_slot_aborted(&g.slot); i++)
            changed |= fetch_one(urls[i], force);
        if(changed && g.changed)
            g.changed();
        pthread_mutex_lock(&g.lock);
        if(!g.asked && !g.quit)
        {
            struct timespec until;
            clock_deadline_in(&until, CHECK_EVERY_MS);
            pthread_cond_timedwait(&g.cond, &g.lock, &until);
        }
        force = g.force;
        g.asked = g.force = 0;
    }
    pthread_mutex_unlock(&g.lock);
    return NULL;
}

int update_start(void (*changed)(void))
{
    g.changed = changed;
    conn_slot_init(&g.slot);
    mkdir(QR_REPOS_DIR, 0755);
    if(pthread_create(&g.thread, NULL, update_main, NULL) != 0)
        return -1;
    g.started = 1;
    return 0;
}

void update_now(int force)
{
    pthread_mutex_lock(&g.lock);
    g.asked = 1;
    g.force |= force;
    pthread_cond_signal(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

void update_stop(void)
{
    if(!g.started)
        return;
    pthread_mutex_lock(&g.lock);
    g.quit = 1;
    pthread_cond_signal(&g.cond);
    pthread_mutex_unlock(&g.lock);
    conn_abort(&g.slot);
    pthread_join(g.thread, NULL);
    g.started = 0;
}
