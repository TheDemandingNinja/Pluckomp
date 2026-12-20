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

static float fps_scale;   // the present thread: the scale fps_overlay_layout chose
static int fps_w;         // and the pill's width in units, room for the widest numbers
#define FPS_PAD 4
#define FPS_GAP 3
#define FPS_H (FPS_PAD * 2 + 7)

static void fps_text(char *fps, char *ms, size_t cap) {
    int f = ld(&g_fps_x10), m = ld(&g_ms_x100);
    if (f < 0) snprintf(fps, cap, "-- FPS"), ms[0] = 0;
    else snprintf(fps, cap, "%d.%d FPS", f / 10, f % 10), snprintf(ms, cap, "%d.%d ms", m / 100, m % 100 / 10);
}

int fps_overlay_layout(int sw, int sh, int *x, int *y, int *w, int *h) {
    if (!cfg_bool("PLUCKOMP_FPS_OVERLAY")) return 0;
    float s = (float)sh / UI_SCALE_H;
    if (s < 1) s = 1;
    // wide enough for three digits before the point of both numbers, so it does not jitter as they change
    fps_w = (int)(2 * FPS_PAD + 2 + ui_text_wf("000.0 FPS", UI_FONT_SMALL_BOLD) + FPS_GAP +
                  ui_text_wf("000.0 ms", UI_FONT_SMALL)) + 1;
    if ((fps_w + 8) * s > sw || (FPS_H + 8) * s > sh) return 0;
    *x = *y = (int)(4 * s);
    *w = (int)(fps_w * s);
    *h = (int)(FPS_H * s);
    fps_scale = (float)*w / fps_w;
    return 1;
}

// A dark translucent pill: the presents per second in bold, the frame time beside it
void fps_overlay_paint(uint8_t *dst, int w, int h, int bgra) {
    Canvas cv = {dst, w, h, fps_scale, bgra, fps_w};
    char fps[16], ms[16];
    fps_text(fps, ms, sizeof fps);
    ui_clear(&cv);
    ui_round(&cv, 0, 0, fps_w, FPS_H, FPS_H / 2.0f, UI_BLACK, 0.62f);
    ui_text_ex(&cv, FPS_PAD + 1, FPS_PAD, fps, ms[0] ? UI_ACCENT : UI_TEXT2, UI_FONT_SMALL_BOLD);
    ui_text_ex(&cv, FPS_PAD + 1 + ui_text_wf(fps, UI_FONT_SMALL_BOLD) + FPS_GAP, FPS_PAD, ms, UI_TEXT2, UI_FONT_SMALL);
}
