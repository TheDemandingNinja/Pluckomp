// The F1 menu (runtime/menu.c): a panel over the game picture with Resume, Settings and Quit game. The window thread
// hands it SDL events first; the present paints it into each swapchain image while it is open.
#pragma once
#include <stdint.h>

union SDL_Event;

// gfx_window_sdl.c, window thread: 1 when the menu took the event (F1, and while open the keys and gamepad buttons
// and axes), which then does not reach input.c.
int menu_is_open(void);
int menu_previewing(void);
void menu_check_display(void);
int menu_sdl_event(const union SDL_Event *e);

// gfx_present.c: the panel's size in pixels for an sw x sh swapchain image; 0 when the menu is closed or does not fit.
int menu_layout(int sw, int sh, int *w, int *h);
// Paints the w x h panel menu_layout gave into dst (w * h pixels of 4 bytes, BGRA when bgra, else RGBA).
void menu_paint(uint8_t *dst, int w, int h, int bgra);
// boot.c rt_frame_presented: the PLUCKOMP_MENU_TEST hook (opens the menu's pages and saves each as a PNG).
void menu_test_frame(uint64_t n);

// boot.c rt_frame_presented: counts the game's presents for the FPS overlay.
void menu_fps_frame(void);
// gfx_present.c: where the FPS overlay goes in an sw x sh swapchain image (x, y, w, h in pixels); 0 when it is off or
// does not fit.
int menu_fps_layout(int sw, int sh, int *x, int *y, int *w, int *h);
// Paints the w x h overlay menu_fps_layout gave into dst, as menu_paint does.
void menu_fps_paint(uint8_t *dst, int w, int h, int bgra);
