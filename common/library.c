#include "library.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "catalog.h"
#include "paths.h"
#include "surah.h"

/* "NNN.mp3" of surah 1 to SURAH_COUNT: the surah, else 0. */
static int surah_of(const char* name)
{
    if(strlen(name) != 7 || strcasecmp(name + 3, ".mp3") != 0)
        return 0;
    int n = 0;
    for(int i = 0; i < 3; i++)
    {
        if(name[i] < '0' || name[i] > '9')
            return 0;
        n = n * 10 + (name[i] - '0');
    }
    return n <= SURAH_COUNT ? n : 0;
}

static void scan_folder(const char* id, void (*fn)(void* ctx, const char* id, int surah, uint64_t size), void* ctx)
{
    char dir[300];
    snprintf(dir, sizeof(dir), "%s/%s", QR_DATA, id);
    DIR* dp = opendir(dir);
    if(!dp)
        return;
    struct dirent* e;
    while((e = readdir(dp)))
    {
        int surah = surah_of(e->d_name);
        char path[600];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if(surah && stat(path, &st) == 0 && S_ISREG(st.st_mode))
            fn(ctx, id, surah, (uint64_t)st.st_size);
    }
    closedir(dp);
}

void library_scan(void (*fn)(void* ctx, const char* id, int surah, uint64_t size), void* ctx)
{
    DIR* dp = opendir(QR_DATA);
    if(!dp)
        return;
    struct dirent* e;
    while((e = readdir(dp)))
        if(catalog_valid_id(e->d_name))
            scan_folder(e->d_name, fn, ctx);
    closedir(dp);
}
