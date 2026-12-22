#include <string.h>

#include "fake.h"
#include "font.h"

/* Text that measures and draws as nothing: the UI's logic without
   FreeType. What would be drawn is noted, for the tests to read. */

static char g_drawn[16384];
static size_t g_drawn_len;

static void note(const char* utf8)
{
    size_t n = strlen(utf8);
    if(g_drawn_len + n + 2 > sizeof(g_drawn))
        return;
    memcpy(g_drawn + g_drawn_len, utf8, n);
    g_drawn_len += n;
    g_drawn[g_drawn_len++] = '|';
    g_drawn[g_drawn_len] = 0;
}

void fake_font_clear(void)
{
    g_drawn_len = 0;
    g_drawn[0] = 0;
}

const char* fake_font_drawn(void)
{
    return g_drawn;
}

void font_prefer(const char* lang)
{
    (void)lang;
}

int font_width(int style, int px, const char* utf8)
{
    (void)style, (void)px, (void)utf8;
    return 0;
}

int font_draw(struct canvas* c, int style, int px, int x, int y, const char* utf8, color_t col)
{
    (void)c, (void)style, (void)px, (void)x, (void)y, (void)col;
    note(utf8);
    return 0;
}

int font_draw_fit(struct canvas* c, int style, int px, int x, int y, int max_w, const char* utf8, color_t col)
{
    (void)c, (void)style, (void)px, (void)x, (void)y, (void)max_w, (void)col;
    note(utf8);
    return 0;
}
