#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "font.h"
#include "i18n.h"
#include "text.h"
#include "ui_parts.h"

/* The notice shown after each install of the app (app/main.c decides
   when): how to listen to the Quran with this app, in the language shown
   and in Arabic, until it is acknowledged for good with □. */

#define LINES_MAX  48
#define LINE_BYTES UI_LINE_BYTES
#define PX_SMALLEST 18

static char g_lines[LINES_MAX][LINE_BYTES];
static int g_para_end[LINES_MAX]; /* 1 on the last line of a paragraph */

static int is_cjk(uint32_t c)
{
    return (c >= 0x3000 && c <= 0x9fff) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff00 && c <= 0xffef);
}

/* The code point at s and its length in bytes. */
static uint32_t next_cp(const char* s, int* len)
{
    const unsigned char* u = (const unsigned char*)s;
    if(u[0] < 0x80 || !u[1])
        return *len = 1, u[0];
    if((u[0] & 0xe0) == 0xc0)
        return *len = 2, (uint32_t)(u[0] & 0x1f) << 6 | (u[1] & 0x3f);
    if((u[0] & 0xf0) == 0xe0 && u[2])
        return *len = 3, (uint32_t)(u[0] & 0x0f) << 12 | (uint32_t)(u[1] & 0x3f) << 6 | (u[2] & 0x3f);
    if(u[2] && u[3])
        return *len = 4,
               (uint32_t)(u[0] & 0x07) << 18 | (uint32_t)(u[1] & 0x3f) << 12 | (uint32_t)(u[2] & 0x3f) << 6 |
                   (u[3] & 0x3f);
    return *len = 1, u[0];
}

int ui_wrap(const char* text, int style, int px, int max_w, char (*lines)[UI_LINE_BYTES], int* para_end, int max)
{
    int n = 0;
    char cur[LINE_BYTES] = "", cand[LINE_BYTES];
    int space = 0;
    for(const char* p = text; *p && n < max;)
    {
        if(*p == '\n' || *p == ' ')
        {
            if(*p == '\n')
            {
                snprintf(lines[n], LINE_BYTES, "%s", cur);
                para_end[n++] = 1;
                cur[0] = 0;
                space = 0;
            }
            else
                space = cur[0] != 0;
            p++;
            continue;
        }
        /* A word, or one Chinese or Japanese character. */
        int len;
        uint32_t c = next_cp(p, &len);
        const char* end = p + len;
        if(!is_cjk(c))
            while(*end && *end != ' ' && *end != '\n' && !is_cjk(next_cp(end, &len)))
                end += len;
        size_t token = (size_t)(end - p), have = strlen(cur), gap = space ? 1 : 0;
        if(token >= LINE_BYTES)
            token = LINE_BYTES - 1;
        int fits = have + gap + token < LINE_BYTES;
        if(fits)
        {
            memcpy(cand, cur, have);
            memcpy(cand + have, " ", gap);
            memcpy(cand + have + gap, p, token);
            cand[have + gap + token] = 0;
        }
        if(cur[0] && (!fits || font_width(style, px, cand) > max_w))
        {
            snprintf(lines[n], LINE_BYTES, "%s", cur);
            para_end[n++] = 0;
            memcpy(cur, p, token);
            cur[token] = 0;
        }
        else if(fits)
            memcpy(cur, cand, sizeof(cur));
        space = 0;
        p = end;
    }
    if(cur[0] && n < max)
    {
        snprintf(lines[n], LINE_BYTES, "%s", cur);
        para_end[n++] = 1;
    }
    return n;
}

static int wrap(const char* text, int style, int px, int max_w)
{
    return ui_wrap(text, style, px, max_w, g_lines, g_para_end, LINES_MAX);
}

static int rtl(const char* utf8)
{
    uint32_t cps[TEXT_MAX];
    size_t n = text_decode(utf8, cps, TEXT_MAX);
    return text_rtl(cps, n);
}

/* The height a block takes: its title, then its paragraphs. */
static int block_height(const char* text, int px, int max_w)
{
    int n = wrap(text, FONT_REGULAR, px, max_w), paras = 0;
    for(int i = 0; i < n; i++)
        paras += g_para_end[i];
    return px * 2 + n * (px * 3 / 2) + paras * (px / 2);
}

/* A title and its paragraphs from y down, aligned on the side the text
   reads from. The y under it. */
static int draw_block(struct canvas* c, const char* title, const char* text, int px, int x, int w, int y)
{
    int right_side = rtl(text);
    int tw = font_width(FONT_MEDIUM, px * 5 / 4, title);
    y += px * 3 / 2;
    font_draw(c, FONT_MEDIUM, px * 5 / 4, right_side ? x + w - tw : x, y, title, C_TEXT);
    y += px / 2;
    int n = wrap(text, FONT_REGULAR, px, w);
    for(int i = 0; i < n; i++)
    {
        y += px * 3 / 2;
        int lw = font_width(FONT_REGULAR, px, g_lines[i]);
        font_draw(c, FONT_REGULAR, px, rtl(g_lines[i]) ? x + w - lw : x, y, g_lines[i], C_TEXT);
        if(g_para_end[i])
            y += px / 2;
    }
    return y;
}

static int arabic(void)
{
    for(size_t l = 0; l < i18n_lang_count; l++)
        if(!strcmp(i18n_langs[l].code, "ar"))
            return (int)l;
    return -1;
}

void notice_draw(const struct ui* u, struct canvas* c, int footer_top)
{
    int lang = ui_language(u), ar = arabic();
    int both = ar >= 0 && lang != ar;
    int x = SAFE_X + Z(u, 40), w = SAFE_W - Z(u, 80);
    int room = footer_top - SAFE_Y - Z(u, 30);
    const char* text = i18n_text(lang, "notice.text");
    const char* ar_text = both ? i18n_text(ar, "notice.text") : NULL;
    /* The largest text that holds both blocks above the hints. */
    int px = u->text_px, h = 0;
    for(;; px -= 2)
    {
        h = block_height(text, px, w) + (both ? px * 2 + block_height(ar_text, px, w) : 0);
        if(h <= room || px <= PX_SMALLEST)
            break;
    }
    canvas_round_rect(c, SAFE_X, SAFE_Y, SAFE_W, footer_top - SAFE_Y - Z(u, 16), Z(u, 22), C_CARD);
    /* In the middle of the panel when it has room to spare. */
    int y = SAFE_Y + (h < room ? (room - h) / 2 : 0);
    y = draw_block(c, i18n_text(lang, "notice.title"), text, px, x, w, y);
    if(both)
    {
        y += px / 2;
        canvas_rect(c, x, y, w, Z(u, 2) > 1 ? Z(u, 2) : 1, C_TRACK);
        draw_block(c, i18n_text(ar, "notice.title"), ar_text, px, x, w, y);
    }
}

struct ui_action notice_key(struct ui* u, enum ui_key key, int confirm)
{
    if(confirm)
    {
        u->notice_open = 0;
        return ui_act(UA_NOTICE_LATER, 0);
    }
    if(key == KEY_SQUARE)
    {
        u->notice_open = 0;
        return ui_act(UA_NOTICE_NEVER, 0);
    }
    return ui_act(UA_NONE, 0);
}
