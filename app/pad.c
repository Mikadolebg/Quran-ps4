#include "pad.h"

#include <string.h>

#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include "clock.h"

/* Held directions repeat after REPEAT_DELAY_MS, then every REPEAT_RATE_MS:
   the usual pace for scrolling a list. A page of the right stick repeats
   every PAGE_RATE_MS, slower, for the eye to follow the pages. */
#define REPEAT_DELAY_MS 400
#define REPEAT_RATE_MS  90
#define PAGE_RATE_MS    150
/* Stick positions run from 0 to 255; past these bounds a stick counts as
   pushed. */
#define STICK_LOW  48
#define STICK_HIGH 208
#define STICK_REST 128
/* The sticks pushed, as buttons beyond the pad's own: they repeat like
   the directions. */
#define RSTICK_LEFT  0x01000000u
#define RSTICK_RIGHT 0x02000000u
#define RSTICK_UP    0x04000000u
#define RSTICK_DOWN  0x08000000u
#define LSTICK_LEFT  0x10000000u
#define LSTICK_RIGHT 0x20000000u

static int g_pad = -1;
static unsigned g_prev;
static enum ui_key g_repeat_key;
static long long g_repeat_at;
static long long g_repeat_since; /* when that key went down */
static long long g_held_ms;

int pad_init(void)
{
    OrbisUserServiceInitializeParams param;
    memset(&param, 0, sizeof(param));
    param.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&param);
    int user = 0;
    sceUserServiceGetInitialUser(&user);
    int rc = scePadInit();
    if(rc < 0)
        return rc;
    g_pad = scePadOpen(user, 0, 0, NULL);
    return g_pad < 0 ? g_pad : 0;
}

static const struct
{
    unsigned bit;
    enum ui_key key;
} kButtons[] = {
    {ORBIS_PAD_BUTTON_UP, KEY_UP},           {ORBIS_PAD_BUTTON_DOWN, KEY_DOWN},
    {ORBIS_PAD_BUTTON_LEFT, KEY_LEFT},       {ORBIS_PAD_BUTTON_RIGHT, KEY_RIGHT},
    {ORBIS_PAD_BUTTON_CROSS, KEY_CROSS},     {ORBIS_PAD_BUTTON_CIRCLE, KEY_CIRCLE},
    {ORBIS_PAD_BUTTON_TRIANGLE, KEY_TRIANGLE}, {ORBIS_PAD_BUTTON_SQUARE, KEY_SQUARE},
    {ORBIS_PAD_BUTTON_L1, KEY_L1},           {ORBIS_PAD_BUTTON_R1, KEY_R1},
    {ORBIS_PAD_BUTTON_L2, KEY_L2},           {ORBIS_PAD_BUTTON_R2, KEY_R2},
    {ORBIS_PAD_BUTTON_OPTIONS, KEY_OPTIONS},
    {ORBIS_PAD_BUTTON_R3, KEY_R3},
    {LSTICK_LEFT, KEY_LSTICK_LEFT},          {LSTICK_RIGHT, KEY_LSTICK_RIGHT},
    {RSTICK_LEFT, KEY_RSTICK_LEFT},          {RSTICK_RIGHT, KEY_RSTICK_RIGHT},
    {RSTICK_UP, KEY_RSTICK_UP},              {RSTICK_DOWN, KEY_RSTICK_DOWN},
};

/* The keys that repeat while held. */
static int repeats(enum ui_key k)
{
    return k == KEY_UP || k == KEY_DOWN || k == KEY_LEFT || k == KEY_RIGHT || k == KEY_LSTICK_LEFT ||
           k == KEY_LSTICK_RIGHT || k == KEY_RSTICK_LEFT || k == KEY_RSTICK_RIGHT || k == KEY_RSTICK_UP ||
           k == KEY_RSTICK_DOWN;
}

static long long repeat_rate_ms(enum ui_key k)
{
    return k == KEY_RSTICK_UP || k == KEY_RSTICK_DOWN ? PAGE_RATE_MS : REPEAT_RATE_MS;
}

static int distance(int v)
{
    return v < STICK_REST ? STICK_REST - v : v - STICK_REST;
}

long long pad_held_ms(void)
{
    return g_held_ms;
}

int pad_poll(enum ui_key* keys, int max)
{
    OrbisPadData d;
    if(g_pad < 0 || scePadReadState(g_pad, &d) != 0 || !d.connected)
    {
        g_prev = 0;
        g_repeat_key = 0;
        return 0;
    }
    unsigned b = d.buttons;
    /* Each stick goes the way it leans most. The left one: up or down as
       ↑/↓, sideways to jump back or forward (as ←/→ in a menu). */
    int left_sideways = distance(d.leftStick.x) > distance(d.leftStick.y);
    if(!left_sideways && d.leftStick.y < STICK_LOW)
        b |= ORBIS_PAD_BUTTON_UP;
    else if(!left_sideways && d.leftStick.y > STICK_HIGH)
        b |= ORBIS_PAD_BUTTON_DOWN;
    else if(left_sideways && d.leftStick.x < STICK_LOW)
        b |= LSTICK_LEFT;
    else if(left_sideways && d.leftStick.x > STICK_HIGH)
        b |= LSTICK_RIGHT;
    /* The right one: sideways for the volume, up or down for a page (the
       text size in the menu). */
    int sideways = distance(d.rightStick.x) > distance(d.rightStick.y);
    if(sideways && d.rightStick.x < STICK_LOW)
        b |= RSTICK_LEFT;
    else if(sideways && d.rightStick.x > STICK_HIGH)
        b |= RSTICK_RIGHT;
    else if(!sideways && d.rightStick.y < STICK_LOW)
        b |= RSTICK_UP;
    else if(!sideways && d.rightStick.y > STICK_HIGH)
        b |= RSTICK_DOWN;
    unsigned pressed = b & ~g_prev;
    long long now = clock_now_ms();
    int n = 0;
    g_held_ms = 0;
    for(size_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]) && n < max; i++)
    {
        if(!(pressed & kButtons[i].bit))
            continue;
        keys[n++] = kButtons[i].key;
        if(repeats(kButtons[i].key))
        {
            g_repeat_key = kButtons[i].key;
            g_repeat_at = now + REPEAT_DELAY_MS;
            g_repeat_since = now;
        }
    }
    if(g_repeat_key)
    {
        unsigned bit = 0;
        for(size_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]); i++)
            if(kButtons[i].key == g_repeat_key)
                bit = kButtons[i].bit;
        if(!(b & bit))
            g_repeat_key = 0;
        else if(now >= g_repeat_at && n < max && !(pressed & bit))
        {
            keys[n++] = g_repeat_key;
            g_repeat_at = now + repeat_rate_ms(g_repeat_key);
            g_held_ms = now - g_repeat_since;
        }
    }
    g_prev = b;
    return n;
}
