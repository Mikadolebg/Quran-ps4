#ifndef QURAN_PAD_H
#define QURAN_PAD_H

#include "ui.h"

/* The controller of the user who launched the app. 0, or a negative error
   code. */
int pad_init(void);

/* Reads the controller once and stores the key presses since the last
   call into keys (at most max); returns their count. The directional
   buttons repeat while held. The left stick doubles ↑/↓, and gives
   KEY_LSTICK_LEFT or KEY_LSTICK_RIGHT sideways; the right stick gives
   KEY_RSTICK_LEFT or KEY_RSTICK_RIGHT sideways and KEY_RSTICK_UP or
   KEY_RSTICK_DOWN up or down: all of them repeated while held (the pages
   more slowly), each stick going the way it leans most. */
int pad_poll(enum ui_key* keys, int max);

/* After pad_poll: how long the key it repeated had been held, in ms; 0
   when it repeated none (a press). */
long long pad_held_ms(void);

#endif
