#include "repos.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "file.h"
#include "paths.h"

int repos_list(char urls[REPOS_MAX][CATALOG_URL_MAX])
{
    int n = 0;
    snprintf(urls[n++], CATALOG_URL_MAX, "%s", QR_DEFAULT_REPO);
    size_t len;
    char* text = repos_read_file(QR_REPOS, &len);
    if(!text)
        return n;
    for(char* line = text; line && *line && n < REPOS_MAX;)
    {
        char* end = strchr(line, '\n');
        if(end)
            *end = 0;
        size_t l = strlen(line);
        while(l && (line[l - 1] == '\r' || line[l - 1] == ' ' || line[l - 1] == '\t'))
            line[--l] = 0;
        int ok = l < CATALOG_URL_MAX && (!strncmp(line, "https://", 8) || !strncmp(line, "http://", 7)) &&
                 !strpbrk(line, " \t\"\\");
        for(int i = 0; ok && i < n; i++)
            ok = strcmp(urls[i], line) != 0;
        if(ok)
            snprintf(urls[n++], CATALOG_URL_MAX, "%s", line);
        line = end ? end + 1 : NULL;
    }
    free(text);
    return n;
}

void repos_copy_path(const char* url, const char* ext, char* out, size_t cap)
{
    uint64_t h = file_fnv(FNV_OFFSET, url, strlen(url));
    snprintf(out, cap, "%s/%016llx%s", QR_REPOS_DIR, (unsigned long long)h, ext);
}

char* repos_read_file(const char* path, size_t* len)
{
    int fd = open(path, O_RDONLY);
    if(fd < 0)
        return NULL;
    struct stat st;
    char* text = NULL;
    if(fstat(fd, &st) == 0 && st.st_size >= 0 && st.st_size <= CATALOG_REPO_BYTES &&
       (text = malloc((size_t)st.st_size + 1)))
    {
        size_t n = file_pread(fd, text, (size_t)st.st_size, 0);
        text[n] = 0;
        *len = n;
    }
    close(fd);
    return text;
}

int repos_load(struct catalog* c, const char* builtin, size_t len)
{
    /* The online copies first: the newest names and mirrors win, the
       package's catalog adds what they lack. */
    int read = 0;
    char urls[REPOS_MAX][CATALOG_URL_MAX];
    int n = repos_list(urls);
    for(int i = 0; i < n; i++)
    {
        char path[300];
        repos_copy_path(urls[i], ".json", path, sizeof(path));
        size_t l;
        char* text = repos_read_file(path, &l);
        if(text && catalog_add(c, text, l, i + 1) >= 0)
            read++;
        free(text);
    }
    if(builtin && catalog_add(c, builtin, len, 0) >= 0)
        read++;
    catalog_sort(c);
    return read;
}
