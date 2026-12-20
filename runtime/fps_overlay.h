// The FPS overlay (runtime/fps_overlay.c), drawn on the CPU like the host's panels and copied by gfx_present.c.
#pragma once
#include <stdint.h>

// boot.c rt_frame_presented: counts the game's presents.
void fps_overlay_frame(void);
// gfx_present.c: where the overlay goes in an sw x sh swapchain image (x, y, w, h in pixels); 0 when it is off or does
// not fit.
int fps_overlay_layout(int sw, int sh, int *x, int *y, int *w, int *h);
// Paints the w x h overlay fps_overlay_layout gave into dst (w * h pixels of 4 bytes, BGRA when bgra, else RGBA);
// dst is NULL while ui_record records it.
void fps_overlay_paint(uint8_t *dst, int w, int h, int bgra);
