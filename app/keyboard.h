#ifndef QURAN_KEYBOARD_H
#define QURAN_KEYBOARD_H

#include <stddef.h>

/* The system's keyboard over the app's screen, to type a search
   (ui_search): one at a time. It takes the controller while it is open. */

/* Opens it titled title, holding text (both UTF-8). 0, or the console's
   error (traced). */
int keyboard_open(const char* title, const char* text);

/* While it is open, once a frame: 0 while it still is; 1 once it closed
   with what was typed in out (UTF-8, cut at a character to fit cap); -1
   once it closed without (cancelled, or failed). */
int keyboard_poll(char* out, size_t cap);

#endif
