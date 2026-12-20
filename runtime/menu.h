// The host's F1 panel (runtime/menu.c) over the game picture: the quit panel, with Resume, PC Settings and Quit game,
// and the host's PC Settings page it opens; and the window thread's side of the PC Settings page the game's Options
// open (settings_page.c). The window thread hands menu.c SDL events first; the present paints the open panel into each
// swapchain image.
#pragma once
#include <stdint.h>

union SDL_Event;

// gfx_window_sdl.c, window thread: 1 when the F1 panel is open, and from menu_sdl_event 1 when the host took the
// event (F1, a Map controls capture, the host page's display prompt, and while the panel is open the keys, gamepad
// buttons and axes and the mouse), which then does not reach input.c.
int menu_is_open(void);
int menu_sdl_event(const union SDL_Event *e);
// 1 while a window mode or size Apply waits for the display prompt's answer (settings_model.c settings_preview_until).
int menu_previewing(void);
// The PC Settings page's Map controls (settings_page.c, game thread) asks for a capture: the next key, or gamepad button
// or trigger, becomes action a's input on dev (input.h BIND_KEY / BIND_PAD); a < 0 ends a capture with no input.
// menu_page_capturing: 1 + a * 2 + dev while it waits, else 0.
void menu_page_capture(int a, int dev);
int menu_page_capturing(void);
// Window thread, between events: ends a display preview that timed out, and runs what the PC Settings page asked for
// (Apply, an action row, the display prompt's answer).
void menu_check_display(void);

// gfx_present.c: the panel's size in pixels for an sw x sh swapchain image; 0 when it is closed or does not fit.
int menu_layout(int sw, int sh, int *w, int *h);
// Paints the w x h panel menu_layout gave into dst (w * h pixels of 4 bytes, BGRA when bgra, else RGBA); dst is NULL
// while ui_record records it.
void menu_paint(uint8_t *dst, int w, int h, int bgra);
// boot.c rt_frame_presented: the PLUCKOMP_MENU_TEST hook (opens the quit panel and the host page's pages and saves
// each as a PNG).
void menu_test_frame(uint64_t n);
