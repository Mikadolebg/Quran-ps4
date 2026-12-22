#include "keyboard.h"

#include <stdbool.h> /* orbis/CommonDialog.h uses bool without it */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <orbis/CommonDialog.h>
#include <orbis/ImeDialog.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>

#include "trace.h"

#define SYSMODULE_IME_DIALOG 0x0096
/* Characters typed at most: 30 Arabic letters fill SEARCH_MAX's 64 bytes
   of UTF-8. */
#define TEXT_MAX  30
#define TITLE_MAX 128

/* The dialog reads and writes UTF-16, as the console's wchar_t is 16 bits
   wide where this compiler's is 32: the buffers are of 16-bit units, cast. */
static uint16_t g_text[TEXT_MAX + 1];
static uint16_t g_title[TITLE_MAX];
static int g_open, g_ready;

/* s (UTF-8) as UTF-16 into out, cap units with its NUL. */
static void to_utf16(const char* s, uint16_t* out, size_t cap)
{
    const unsigned char* p = (const unsigned char*)s;
    size_t n = 0;
    while(*p && n + 1 < cap)
    {
        uint32_t c = *p++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if(more)
            c &= 0x3f >> more;
        for(; more && (*p & 0xc0) == 0x80; more--)
            c = c << 6 | (*p++ & 0x3f);
        if(c >= 0x10000)
        {
            if(n + 2 >= cap)
                break;
            c -= 0x10000;
            out[n++] = (uint16_t)(0xd800 | c >> 10);
            out[n++] = (uint16_t)(0xdc00 | (c & 0x3ff));
        }
        else
            out[n++] = (uint16_t)c;
    }
    out[n] = 0;
}

/* s (UTF-16) as UTF-8 into out, cut at a character to fit cap. */
static void to_utf8(const uint16_t* s, char* out, size_t cap)
{
    size_t n = 0;
    for(; *s; s++)
    {
        uint32_t c = *s;
        if(c >= 0xd800 && c < 0xdc00 && s[1] >= 0xdc00 && s[1] < 0xe000)
        {
            c = 0x10000 + ((c - 0xd800) << 10) + (s[1] - 0xdc00);
            s++;
        }
        unsigned char b[4];
        size_t k = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if(n + k >= cap)
            break;
        if(k == 1)
            b[0] = (unsigned char)c;
        else
        {
            for(size_t i = k - 1; i > 0; i--, c >>= 6)
                b[i] = (unsigned char)(0x80 | (c & 0x3f));
            b[0] = (unsigned char)((k == 2 ? 0xc0 : k == 3 ? 0xe0 : 0xf0) | c);
        }
        memcpy(out + n, b, k);
        n += k;
    }
    if(cap)
        out[n] = 0;
}

int keyboard_open(const char* title, const char* text)
{
    if(g_open)
        return -1;
    if(!g_ready)
    {
        int module = sceSysmoduleLoadModule(SYSMODULE_IME_DIALOG);
        int common = sceCommonDialogInitialize();
        trace("keyboard: module 0x%x, common dialogs 0x%x", (unsigned)module, (unsigned)common);
        g_ready = 1;
    }
    to_utf16(text, g_text, TEXT_MAX + 1);
    to_utf16(title, g_title, TITLE_MAX);
    int32_t user = 0;
    sceUserServiceGetInitialUser(&user);
    OrbisImeDialogSetting p;
    memset(&p, 0, sizeof(p));
    p.userId = (uint32_t)user;
    p.type = ORBIS_TYPE_DEFAULT;
    p.enterLabel = ORBIS_BUTTON_LABEL_SEARCH;
    p.maxTextLength = TEXT_MAX;
    p.inputTextBuffer = (wchar_t*)g_text;
    p.title = (const wchar_t*)g_title;
    p.posx = 1920 / 2.0f;
    p.posy = 1080 / 2.0f;
    p.horizontalAlignment = ORBIS_H_CENTER;
    p.verticalAlignment = ORBIS_V_CENTER;
    int rc = sceImeDialogInit(&p, NULL);
    trace("keyboard: open 0x%x", (unsigned)rc);
    if(rc < 0)
        return rc;
    g_open = 1;
    return 0;
}

int keyboard_poll(char* out, size_t cap)
{
    if(!g_open)
        return -1;
    if(sceImeDialogGetStatus() == ORBIS_DIALOG_STATUS_RUNNING)
        return 0;
    OrbisDialogResult result;
    memset(&result, 0, sizeof(result));
    int rc = sceImeDialogGetResult(&result);
    sceImeDialogTerm();
    g_open = 0;
    trace("keyboard: closed 0x%x, end %d", (unsigned)rc, (int)result.endstatus);
    if(rc < 0 || result.endstatus != ORBIS_DIALOG_OK)
        return -1;
    to_utf8(g_text, out, cap);
    return 1;
}
