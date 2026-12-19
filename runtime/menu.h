// The host's panels (runtime/menu.c) over the game picture: the quit panel F1 opens, with Resume and Quit game, and
// the PC Settings page the game's Options open (game_settings.c). The window thread hands them SDL events first; the
// present paints the open one into each swapchain image.
#pragma once
#include <stdint.h>

union SDL_Event;

// gfx_window_sdl.c, window thread: 1 when a panel took the event (F1, and while one is open the keys, gamepad buttons
// and axes and the mouse), which then does not reach input.c.
int menu_is_open(void);
int menu_previewing(void);
// The PC Settings page's Map controls (settings_page.c, game thread) asks for a capture: the next key, or gamepad button
// or trigger, becomes action a's input on dev (input.h BIND_KEY / BIND_PAD); a < 0 ends a capture with no input.
// menu_page_capturing: 1 + a * 2 + dev while it waits, else 0.
void menu_page_capture(int a, int dev);
int menu_page_capturing(void);
void menu_check_display(void);
int menu_sdl_event(const union SDL_Event *e);

// Window thread, between events: ends a display preview that timed out, and opens the PC Settings page when the game's
// button asked for it.
// gfx_present.c: the panel's size in pixels for an sw x sh swapchain image; 0 when no panel is open or it does not fit.
int menu_layout(int sw, int sh, int *w, int *h);
// Paints the w x h panel menu_layout gave into dst (w * h pixels of 4 bytes, BGRA when bgra, else RGBA).
void menu_paint(uint8_t *dst, int w, int h, int bgra);
// boot.c rt_frame_presented: the PLUCKOMP_MENU_TEST hook (opens the panels' pages and saves each as a PNG).
void menu_test_frame(uint64_t n);
