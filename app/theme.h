#ifndef QURAN_THEME_H
#define QURAN_THEME_H

#include "canvas.h"

/* The colours of the app's screens, by theme (Settings, Theme). */
struct theme
{
    const char* name; /* the key of its name in i18n/ */
    color_t bg_top, bg_bottom;
    /* The title and the tabs on a band of their own colour. */
    int band;
    color_t band_bg, band_text, band_text2, band_tint;
    color_t card, panel;
    color_t text, text2;
    color_t accent, on_accent; /* on_accent: icons drawn over accent and neutral */
    color_t focus, focus_tint;
    color_t track, buffer, neutral;
    color_t good, error, star;
    color_t key, key_text; /* the footer's button shapes and their letters */
    color_t dim;           /* over the screen, under a menu or the settings */
};

enum
{
    THEME_NIGHT,
    THEME_DAYLIGHT, /* the light blue and white of mp3quran.net's app */
    THEME_EMERALD,
    THEME_SAND,
    THEME_COUNT
};

extern const struct theme themes[THEME_COUNT];

/* The theme the screens are drawn with. */
extern const struct theme* current_theme;

/* Draws with theme index from now on (THEME_NIGHT when out of range). */
void theme_use(int index);
int theme_in_use(void);

#endif
