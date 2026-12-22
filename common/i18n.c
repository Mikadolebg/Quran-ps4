#include "i18n.h"

#include <stdio.h>
#include <string.h>

/* Read by the service's request threads while a command changes it. */
static int g_lang;

static int key_index(const char* key)
{
    size_t lo = 0, hi = i18n_key_count;
    while(lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        int c = strcmp(key, i18n_keys[mid]);
        if(c == 0)
            return (int)mid;
        if(c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return -1;
}

static int valid(int lang)
{
    return lang >= 0 && (size_t)lang < i18n_lang_count;
}

const char* i18n_text(int lang, const char* key)
{
    int i = key_index(key);
    if(i < 0)
        return key;
    if(valid(lang) && i18n_langs[lang].texts[i])
        return i18n_langs[lang].texts[i];
    return i18n_langs[0].texts[i];
}

/* 1 when language lang has a text of its own for key. */
static int own(int lang, const char* key)
{
    int i = key_index(key);
    return i >= 0 && valid(lang) && i18n_langs[lang].texts[i];
}

const char* i18n_count(int lang, const char* key, long n)
{
    char one[96];
    if(n != 1 || snprintf(one, sizeof(one), "%s_one", key) >= (int)sizeof(one))
        return i18n_text(lang, key);
    /* Both texts of one language: never a translated text for many with
       the English one for one. */
    if(own(lang, one) || !own(lang, key))
        return i18n_text(lang, one);
    return i18n_text(lang, key);
}

int i18n_from_sony(int sony)
{
    for(size_t l = 0; l < i18n_lang_count; l++)
        for(int k = 0; k < I18N_SONY_MAX && i18n_langs[l].sony[k] >= 0; k++)
            if(i18n_langs[l].sony[k] == sony)
                return (int)l;
    return 0;
}

int i18n_sony(int lang)
{
    return i18n_langs[valid(lang) ? lang : 0].sony[0];
}

void i18n_use(int lang)
{
    __atomic_store_n(&g_lang, valid(lang) ? lang : 0, __ATOMIC_RELAXED);
}

int i18n_in_use(void)
{
    return __atomic_load_n(&g_lang, __ATOMIC_RELAXED);
}
