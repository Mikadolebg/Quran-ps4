/* The repositories' catalogs: lists of surahs, URL templates, what a
   recitation needs to be kept, mirrors merged across repositories, the
   order of the reciters, and the default catalog shipped with the app. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog.h"
#include "check.h"

static const char kRepo[] =
    "{\"format\":\"quran-repo/1\",\"name\":\"Test\",\"future\":{\"x\":[1,2]},\"recitations\":["
    "{\"id\":\"zz-hafs\",\"reciter\":\"Zed\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"1-114\","
    "\"urls\":[\"https://a.example/z/{sss}.mp3\",\"http://b.example/z/{s}.mp3\"]},"
    "{\"id\":\"alafasy-hafs\",\"reciter\":\"Mishary Alafasy\",\"reciter_ar\":\"\\u0645\\u0634\\u0627\\u0631\\u064a\","
    "\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"1,2,5-7,114\",\"urls\":[\"https://c.example/{sss}.mp3\"],"
    "\"extra\":true},"
    "{\"id\":\"Bad-Id\",\"reciter\":\"X\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"1\",\"urls\":[\"https://x/{s}\"]},"
    "{\"id\":\"no-mark\",\"reciter\":\"X\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"1\",\"urls\":[\"https://x/1.mp3\"]},"
    "{\"id\":\"two-marks\",\"reciter\":\"X\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"1\",\"urls\":[\"https://x/{s}/{sss}\"]},"
    "{\"id\":\"ftp\",\"reciter\":\"X\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"1\",\"urls\":[\"ftp://x/{s}\"]},"
    "{\"id\":\"bad-surahs\",\"reciter\":\"X\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"0-3\",\"urls\":[\"https://x/{s}\"]},"
    "{\"id\":\"no-reciter\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"1\",\"urls\":[\"https://x/{s}\"]},"
    "\"not an object\","
    "{\"id\":\"warsh-one\",\"reciter\":\"Abdel\",\"riwaya\":\"warsh\",\"style\":\"murattal\",\"surahs\":\"112-114\","
    "\"urls\":[\"https://d.example/{s}.mp3\",\"https://bad\\u0020space/{s}\",\"https://e.example/{s}.mp3\"]}"
    "]}";

static const char kSecond[] =
    "{\"format\":\"quran-repo/1\",\"recitations\":["
    "{\"id\":\"alafasy-hafs\",\"reciter\":\"Other spelling\",\"riwaya\":\"hafs\",\"style\":\"murattal\",\"surahs\":\"3\","
    "\"urls\":[\"https://c.example/{sss}.mp3\",\"https://mirror.example/{s}.mp3\"]},"
    "{\"id\":\"new-one\",\"reciter\":\"Basfar\",\"riwaya\":\"hafs\",\"style\":\"mujawwad\",\"surahs\":\"1-114\","
    "\"urls\":[\"https://f.example/{sss}.mp3\"]}]}";

static void test_surahs(void)
{
    uint8_t b[(SURAH_COUNT + 7) / 8];
    CHECK_EQ_INT(catalog_parse_surahs("1-114", b), 0);
    struct recitation r;
    memset(&r, 0, sizeof(r));
    memcpy(r.surahs, b, sizeof(b));
    CHECK_EQ_INT(recitation_count(&r), 114);
    CHECK_EQ_INT(catalog_parse_surahs("1,3,10-12,114", b), 0);
    memcpy(r.surahs, b, sizeof(b));
    CHECK_EQ_INT(recitation_count(&r), 6);
    CHECK(recitation_has(&r, 1) && !recitation_has(&r, 2) && recitation_has(&r, 11) && recitation_has(&r, 114));
    CHECK(!recitation_has(&r, 0) && !recitation_has(&r, 115));
    const char* bad[] = {"", "0", "115", "1-115", "5-3", "1,", ",1", "1--2", "a", "1;2", "-1", "1- 2", "1,,2"};
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(catalog_parse_surahs(bad[i], b) == -1);
}

static void test_catalog(void)
{
    struct catalog c = {0};
    CHECK_EQ_INT(catalog_add(&c, kRepo, strlen(kRepo), 0), 3);
    CHECK_EQ_INT(c.count, 3);
    const struct recitation* z = catalog_find(&c, "zz-hafs");
    CHECK(z && z->mirrors == 2 && !strcmp(z->reciter, "Zed") && !z->reciter_ar[0]);
    char url[CATALOG_URL_MAX];
    CHECK_EQ_INT(recitation_url(z, 0, 7, url, sizeof(url)), 0);
    CHECK(!strcmp(url, "https://a.example/z/007.mp3"));
    CHECK_EQ_INT(recitation_url(z, 1, 114, url, sizeof(url)), 0);
    CHECK(!strcmp(url, "http://b.example/z/114.mp3"));
    CHECK_EQ_INT(recitation_url(z, 2, 1, url, sizeof(url)), -1);
    CHECK_EQ_INT(recitation_url(z, 0, 115, url, sizeof(url)), -1);
    CHECK_EQ_INT(recitation_url(z, 0, 1, url, 10), -1);

    const struct recitation* a = catalog_find(&c, "alafasy-hafs");
    CHECK(a && !strcmp(a->reciter_ar, "\xd9\x85\xd8\xb4\xd8\xa7\xd8\xb1\xd9\x8a"));
    CHECK(a && recitation_count(a) == 6);
    const struct recitation* w = catalog_find(&c, "warsh-one");
    /* The template with a space is left out, the others kept in order. */
    CHECK(w && w->mirrors == 2 && !strcmp(w->urls[1], "https://e.example/{s}.mp3"));
    CHECK(!catalog_find(&c, "Bad-Id") && !catalog_find(&c, "no-mark") && !catalog_find(&c, "two-marks") &&
          !catalog_find(&c, "ftp") && !catalog_find(&c, "bad-surahs") && !catalog_find(&c, "no-reciter"));

    /* A second repository: its mirrors after the first's, its new
       recitations added, the first's names kept. */
    CHECK_EQ_INT(catalog_add(&c, kSecond, strlen(kSecond), 1), 2);
    CHECK_EQ_INT(c.count, 4);
    a = catalog_find(&c, "alafasy-hafs");
    CHECK(a && a->mirrors == 2 && !strcmp(a->urls[1], "https://mirror.example/{s}.mp3") &&
          !strcmp(a->reciter, "Mishary Alafasy") && a->repo == 0 && recitation_has(a, 3));
    const struct recitation* n = catalog_find(&c, "new-one");
    CHECK(n && n->repo == 1);

    catalog_sort(&c);
    CHECK(!strcmp(c.list[0].reciter, "Abdel") && !strcmp(c.list[1].reciter, "Basfar") &&
          !strcmp(c.list[2].reciter, "Mishary Alafasy") && !strcmp(c.list[3].reciter, "Zed"));

    /* Not a repository. */
    const char* wrong[] = {"{}", "[]", "{\"format\":\"quran-repo/2\",\"recitations\":[]}",
                           "{\"format\":\"quran-repo/1\",\"recitations\":{}}", "{\"format\":\"quran-repo/1\"",
                           "{\"format\":\"quran-repo/1\"}"};
    for(size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
        CHECK(catalog_add(&c, wrong[i], strlen(wrong[i]), 2) == -1);
    CHECK_EQ_INT(c.count, 4);
    /* Every cut of a repository is refused whole, never half read. */
    for(size_t cut = 0; cut < strlen(kSecond); cut++)
    {
        struct catalog d = {0};
        CHECK(catalog_add(&d, kSecond, cut, 0) == -1);
        catalog_free(&d);
    }
    catalog_free(&c);
    CHECK(c.list == NULL && c.count == 0);
}

/* The catalog shipped with the app reads whole. */
static void test_default(const char* data_dir)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/../../data/catalog.json", data_dir);
    FILE* f = fopen(path, "rb");
    CHECK(f != NULL);
    if(!f)
        return;
    static char text[CATALOG_REPO_BYTES];
    size_t len = fread(text, 1, sizeof(text), f);
    fclose(f);
    struct catalog c = {0};
    int n = catalog_add(&c, text, len, 0);
    printf("  default catalog: %d recitations, %zu bytes\n", n, len);
    CHECK(n >= 200);
    CHECK_EQ_INT(c.count, (size_t)n);
    int complete = 0, mirrored = 0;
    for(size_t i = 0; i < c.count; i++)
    {
        complete += recitation_count(&c.list[i]) == SURAH_COUNT;
        mirrored += c.list[i].mirrors > 1;
    }
    printf("  %d complete, %d with mirrors\n", complete, mirrored);
    CHECK(complete >= 150 && mirrored >= 15);
    catalog_free(&c);
}

int main(int argc, char** argv)
{
    test_surahs();
    test_catalog();
    test_default(argc > 1 ? argv[1] : "tests/data");
    return check_report("test_catalog");
}
