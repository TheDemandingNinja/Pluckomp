// The software keyboard's panel over the game picture (osk.c), what nn::swkbd::ShowKeyboard (swkbd.c) shows through
// text_entry_run (swkbd.h).
#pragma once
#include <stdint.h>

union SDL_Event;

// gfx_window_sdl.c, window thread: 1 when the keyboard took the event (while it is open: the keys, typed text, gamepad
// and mouse; after it closes, until the key or button that closed it is let go), which then reaches neither the F1
// menu nor input.c.
int osk_is_open(void);
int osk_sdl_event(const union SDL_Event *e);

// gfx_present.c: the panel's size in pixels for an sw x sh swapchain image; 0 when the keyboard is closed or does not
// fit. osk_paint paints it into dst (w * h pixels of 4 bytes, BGRA when bgra, else RGBA), NULL while ui_record records
// it.
int osk_layout(int sw, int sh, int *w, int *h);
void osk_paint(uint8_t *dst, int w, int h, int bgra);

// boot.c rt_frame_presented: the PLUCKOMP_OSK_TEST hook (opens the keyboard with a sample request and logs the answer).
void osk_test_frame(uint64_t n);
