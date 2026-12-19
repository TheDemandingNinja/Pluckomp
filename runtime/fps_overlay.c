// The FPS overlay (fps_overlay.h): the game's presents per second and the mean frame time, averaged over half a
// second, in a small panel in the window's top left corner while PLUCKOMP_FPS_OVERLAY is on.
#include "fps_overlay.h"

#include <stdio.h>

#include "cfg.h"
#include "platform/platform.h"
#include "ui_paint.h"

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }

#define FPS_WINDOW_NS 500000000ull     // the overlay's numbers: means over this long
static volatile int32_t g_fps_x10 = -1, g_ms_x100;   // -1: no full window measured yet

void fps_overlay_frame(void) {
    static uint64_t t0, frames;
    uint64_t now = plat_now_ns();
    if (!t0) { t0 = now; return; }
    frames++;
    uint64_t dt = now - t0;
    if (dt < FPS_WINDOW_NS) return;
    st(&g_ms_x100, (int)(dt / 10000ull / frames));
    st(&g_fps_x10, (int)(frames * 10000000000ull / dt));
    t0 = now;
    frames = 0;
}

static int fps_scale;   // the present thread: the scale fps_overlay_layout chose
static void fps_text(char *buf, size_t cap) {
    int f = ld(&g_fps_x10), m = ld(&g_ms_x100);
    if (f < 0) snprintf(buf, cap, "-- FPS");
    else snprintf(buf, cap, "%d.%d FPS %d.%d MS", f / 10, f % 10, m / 100, m % 100 / 10);
}
#define FPS_PAD 3
#define FPS_W (FPS_PAD * 2 + 18 * UI_ADV - 1)   // room for "999.9 FPS 999.9 MS", left aligned
#define FPS_H (FPS_PAD * 2 + 7)

int fps_overlay_layout(int sw, int sh, int *x, int *y, int *w, int *h) {
    if (!cfg_bool("PLUCKOMP_FPS_OVERLAY")) return 0;
    int s = sh / UI_REF_H;
    if (s < 1) s = 1;
    if ((FPS_W + 4) * s > sw || (FPS_H + 4) * s > sh) return 0;
    fps_scale = s;
    *x = *y = 4 * s;
    *w = FPS_W * s;
    *h = FPS_H * s;
    return 1;
}

void fps_overlay_paint(uint8_t *dst, int w, int h, int bgra) {
    Canvas cv = {dst, w, h, fps_scale, bgra, FPS_W};
    char buf[32];
    fps_text(buf, sizeof buf);
    ui_fill(&cv, 0, 0, FPS_W, FPS_H, C_BG);
    ui_text_at(&cv, FPS_PAD, FPS_PAD, buf, C_TITLE);
}
