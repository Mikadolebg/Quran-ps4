#include "search.h"

#include <stdint.h>
#include <string.h>

/* A word cut before its fold: at most this many code points. */
#define WORD_MAX 128

/* The next code point of s (UTF-8), *s moved past it; a malformed byte
   comes as itself. 0 at the end. */
static uint32_t next_code(const char** s)
{
    const unsigned char* p = (const unsigned char*)*s;
    uint32_t c = p[0];
    int n = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 0;
    if(!c)
        return 0;
    if(n)
        c &= 0x3f >> n;
    for(int i = 1; i <= n; i++)
    {
        if((p[i] & 0xc0) != 0x80)
        {
            *s += 1;
            return p[0];
        }
        c = c << 6 | (p[i] & 0x3f);
    }
    *s += n + 1;
    return c;
}

static size_t put_code(uint32_t c, char* out, size_t at, size_t cap)
{
    char b[4];
    size_t n;
    if(c < 0x80)
        b[0] = (char)c, n = 1;
    else if(c < 0x800)
        b[0] = (char)(0xc0 | c >> 6), b[1] = (char)(0x80 | (c & 0x3f)), n = 2;
    else if(c < 0x10000)
        b[0] = (char)(0xe0 | c >> 12), b[1] = (char)(0x80 | (c >> 6 & 0x3f)), b[2] = (char)(0x80 | (c & 0x3f)), n = 3;
    else
        b[0] = (char)(0xf0 | c >> 18), b[1] = (char)(0x80 | (c >> 12 & 0x3f)), b[2] = (char)(0x80 | (c >> 6 & 0x3f)),
        b[3] = (char)(0x80 | (c & 0x3f)), n = 4;
    if(at + n >= cap)
        return at;
    memcpy(out + at, b, n);
    return at + n;
}

/* Latin-1's letters U+00C0 to U+00FF, and Latin Extended-A's U+0100 to
   U+017F, as the ASCII letter under their accent ('.' for none). */
static const char kLatin1[] = "aaaaaaaceeeeiiii" "dnooooo.ouuuuyts" "aaaaaaaceeeeiiii" "dnooooo.ouuuuyty";
static const char kLatinA[] = "aaaaaaccccccccdd" "ddeeeeeeeeeegggg" "gggghhhhiiiiiiii" "iiiijjkkklllllll"
                              "lllnnnnnnnnnoooo" "oooorrrrrrssssss" "ssttttttuuuuuuuu" "uuuuwwyyyzzzzzzs";

/* A code point as it is compared: a letter in lower case and without its
   accent, Arabic without vowel marks and with one alif; 0 for what is left
   out (vowel marks, tatweel), ' ' for what parts words. */
static uint32_t fold_code(uint32_t c)
{
    if(c >= 'A' && c <= 'Z')
        return c - 'A' + 'a';
    if((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
        return c;
    if(c < 0x80)
        return ' ';
    if(c >= 0xc0 && c <= 0xff)
        return kLatin1[c - 0xc0] == '.' ? ' ' : (uint32_t)kLatin1[c - 0xc0];
    if(c >= 0x100 && c <= 0x17f)
        return (uint32_t)kLatinA[c - 0x100];
    switch(c)
    {
    case 0x1e0d: case 0x1e0c: return 'd'; /* the dotted letters of transliterations */
    case 0x1e25: case 0x1e24: return 'h';
    case 0x1e63: case 0x1e62: return 's';
    case 0x1e6d: case 0x1e6c: return 't';
    case 0x1e93: case 0x1e92: return 'z';
    case 0x2bc: case 0x2be: case 0x2bf: case 0x2018: case 0x2019: case 0x60c: return ' '; /* ayn, hamza, quotes */
    case 0x622: case 0x623: case 0x625: case 0x671: return 0x627; /* alif */
    case 0x629: return 0x647; /* ta marbuta as ha */
    case 0x649: return 0x64a; /* alif maqsura as ya */
    case 0x624: return 0x648; /* hamza on waw */
    case 0x626: return 0x64a; /* hamza on ya */
    default: break;
    }
    if((c >= 0x64b && c <= 0x65f) || c == 0x670 || c == 0x640)
        return 0; /* vowel marks and tatweel */
    if(c >= 0x2000 && c <= 0x206f)
        return ' ';
    return c;
}

/* The spellings of one Latin word brought together, in place: its last
   mute "e" left out, a last "y" as "i", "ch" as "sh", "dj" as "j", "q" as
   "k", "ou" and "oo" as "u", "ee" as "i". */
static size_t fold_word(uint32_t* w, size_t n)
{
    if(n > 3 && w[n - 1] == 'e')
        n--;
    if(n > 1 && w[n - 1] == 'y')
        w[n - 1] = 'i';
    size_t m = 0;
    for(size_t i = 0; i < n; i++)
    {
        uint32_t c = w[i], d = i + 1 < n ? w[i + 1] : 0;
        if(c == 'c' && d == 'h')
            w[m++] = 's', w[m++] = 'h', i++;
        else if(c == 'd' && d == 'j')
            w[m++] = 'j', i++;
        else if((c == 'o' && (d == 'u' || d == 'o')))
            w[m++] = 'u', i++;
        else if(c == 'e' && d == 'e')
            w[m++] = 'i', i++;
        else
            w[m++] = c == 'q' ? 'k' : c;
    }
    return m;
}

static int is_ascii_word(const uint32_t* w, size_t n)
{
    for(size_t i = 0; i < n; i++)
        if(w[i] > 0x7f)
            return 0;
    return 1;
}

void search_fold(const char* text, char* out, size_t cap)
{
    size_t at = 0;
    uint32_t word[WORD_MAX];
    size_t n = 0;
    for(const char* s = text;;)
    {
        uint32_t c = next_code(&s);
        uint32_t f = c ? fold_code(c) : ' ';
        if(f && f != ' ' && n < WORD_MAX)
            word[n++] = f;
        if(f == ' ')
        {
            if(n && is_ascii_word(word, n))
                n = fold_word(word, n);
            for(size_t i = 0; i < n; i++)
                at = put_code(word[i], out, at, cap);
            n = 0;
        }
        if(!c)
            break;
    }
    /* A Latin letter doubled as one, across the words too ("Ali 'Imran"
       as "alimran"). */
    size_t kept = 0;
    for(size_t i = 0; i < at; i++)
        if(!kept || out[i] != out[kept - 1] || out[i] < 'a' || out[i] > 'z')
            out[kept++] = out[i];
    if(cap)
        out[kept < cap ? kept : cap - 1] = 0;
}

int search_in(const char* text, const char* query)
{
    char t[512], q[SEARCH_MAX * 2];
    search_fold(query, q, sizeof(q));
    if(!q[0])
        return 1;
    search_fold(text, t, sizeof(t));
    return strstr(t, q) != NULL;
}

int search_number(const char* query)
{
    while(*query == ' ')
        query++;
    int n = 0, digits = 0;
    for(; *query >= '0' && *query <= '9'; query++, digits++)
        n = n * 10 + (*query - '0');
    while(*query == ' ')
        query++;
    return digits && digits <= 3 && !*query && n >= 1 && n <= 114 ? n : 0;
}
