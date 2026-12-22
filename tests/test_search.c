/* Finding a surah or a reciter (common/search.c): by number, by its name
   in Latin letters however it is spelt, by its Arabic name with or
   without vowel marks; every surah found by each of its names.

   usage: test_search */
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "search.h"
#include "surah.h"

static int found(const char* text, const char* query)
{
    return search_in(text, query);
}

static void numbers(void)
{
    CHECK_EQ_INT(search_number("18"), 18);
    CHECK_EQ_INT(search_number(" 2 "), 2);
    CHECK_EQ_INT(search_number("114"), 114);
    CHECK_EQ_INT(search_number("0"), 0);
    CHECK_EQ_INT(search_number("115"), 0);
    CHECK_EQ_INT(search_number("2a"), 0);
    CHECK_EQ_INT(search_number("0018"), 0);
    CHECK_EQ_INT(search_number(""), 0);
    CHECK_EQ_INT(search_number("kahf"), 0);
}

static void spellings(void)
{
    CHECK(found("Al-Baqarah", "baqara"));
    CHECK(found("Al-Baqarah", "BAQARAH"));
    CHECK(found("Al-Baqarah", "al baqara"));
    CHECK(found("Al-Baqarah", "bakara"));
    CHECK(found("Al-Fatihah", "fatiha"));
    CHECK(found("Ya-Sin", "Yassine"));
    CHECK(found("Ya-Sin", "yasin"));
    CHECK(found("Yusuf", "Youssouf"));
    CHECK(found("Ali 'Imran", "imran"));
    CHECK(found("Ali 'Imran", "al imran"));
    CHECK(found("Al-Kahf", "kahf"));
    CHECK(found("Mishary Rashid Alafasy", "alafasi"));
    CHECK(found("Mishary Rashid Alafasy", "Mishari"));
    CHECK(found("Abdul Rahman Al-Sudais", "soudais"));
    CHECK(found("Saud Al-Shuraim", "chouraim"));
    CHECK(found("Abdul Basit Abdul Samad", "abdelbasit") == 0);
    CHECK(found("Abdul Basit Abdul Samad", "basit"));
    CHECK(found("Muhammad Ayyub", "ayoub"));
    CHECK(found("Al-Baqarah", "kahf") == 0);
    CHECK(found("Al-Baqarah", ""));
    CHECK(found("The Cow", "cow"));
    CHECK(found("Éclat", "eclat"));
}

static void arabic(void)
{
    CHECK(found("\xd8\xa7\xd9\x84\xd8\xa8\xd9\x82\xd8\xb1\xd8\xa9", /* البقرة */
                "\xd8\xa8\xd9\x82\xd8\xb1\xd9\x87"));                  /* بقره */
    CHECK(found("\xd8\xa7\xd9\x84\xd9\x92\xd8\xa8\xd9\x8e\xd9\x82\xd9\x8e\xd8\xb1\xd9\x8e\xd8\xa9", /* الْبَقَرَة */
                "\xd8\xa7\xd9\x84\xd8\xa8\xd9\x82\xd8\xb1\xd8\xa9"));                            /* البقرة */
    CHECK(found("\xd8\xa2\xd9\x84 \xd8\xb9\xd9\x85\xd8\xb1\xd8\xa7\xd9\x86", /* آل عمران */
                "\xd8\xa7\xd9\x84 \xd8\xb9\xd9\x85\xd8\xb1\xd8\xa7\xd9\x86"));  /* ال عمران */
    CHECK(found("\xd8\xa7\xd9\x84\xd8\xa5\xd8\xae\xd9\x84\xd8\xa7\xd8\xb5", /* الإخلاص */
                "\xd8\xa7\xd9\x84\xd8\xa7\xd8\xae\xd9\x84\xd8\xa7\xd8\xb5")); /* الاخلاص */
    CHECK(found("\xd8\xa7\xd9\x84\xd8\xa8\xd9\x82\xd8\xb1\xd8\xa9", /* البقرة */
                "\xd8\xa7\xd9\x84\xd9\x83\xd9\x87\xd9\x81") == 0);    /* الكهف */
}

/* Each surah by its number, its name and its Arabic name, folded as a
   page sends them; and the fold stays within its buffer. */
static void every_surah(void)
{
    int all = 1;
    for(int n = 1; n <= SURAH_COUNT; n++)
    {
        char number[16];
        snprintf(number, sizeof(number), "%d", n);
        all &= search_number(number) == n;
        all &= found(surahs[n].name, surahs[n].name);
        all &= found(surahs[n].name_ar, surahs[n].name_ar);
        all &= found(surahs[n].meaning, surahs[n].meaning);
    }
    CHECK(all);
    char small[4];
    search_fold("Al-Baqarah", small, sizeof(small));
    CHECK_EQ_INT((int)strlen(small), 3);
    search_fold("\xd8\xa7\xd9\x84\xd8\xa8", small, sizeof(small));
    CHECK(strlen(small) <= 3);
}

int main(void)
{
    numbers();
    spellings();
    arabic();
    every_surah();
    return check_report("test_search");
}
