// The game's rendering resolution (the F1 menu's Display tab): the scales vk_texture.c makes the game's render targets
// at (vk_texture_set_render_scale).
//
// The window's size does not scale the game's rendering: the game resolution scale (vk_texture_set_render_scale's
// out) stays 1. Pikmin 4 writes its finished frame into the window image with a compute pass, so that image and the
// menus and HUD drawn over it stay at the console's size (1920x1080 docked, 1280x720 handheld) whatever the scale
// (vk_texture.c, "stay at the game's size"), and the present fits them into the window. Scaling the other screen-sized
// targets with the window then only multiplied the 3D render scale below: two settings for one thing. The out scale
// stays in vk_texture.c for the day the final frame can follow the window.
//
// PLUCKOMP_RENDER_SCALE: the 3D render scale, a percentage of the game's own 3D resolution. Pikmin 4 renders the field
// at 1600x900 docked and upscales it to the 1920x1080 window image itself, so at 240 % the field is 3840x2160 and
// filtered down into that image.
//
// PLUCKOMP_DYNAMIC_RES: 1 lowers the 3D render scale when the GPU cannot keep the frame limit, down to half of
// PLUCKOMP_RENDER_SCALE, and raises it back when it has room, never above PLUCKOMP_RENDER_SCALE. The GPU's busy time
// per frame comes from the submission timestamps (vk_sync.c, perf_gpu_busy), turned on while it is set. Each change
// re-creates the scaled targets (vk_texture.c rescale), so the scale moves in 5 % steps, at most once a second, and
// only past a margin either way.
//
// Threads: gfx_res_apply runs on the window thread (menu Apply), the present thread (a new swapchain) and at device
// start; gfx_res_frame on the presenting thread. The state is behind res_lock.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

#define DYN_STEP 0.05f          // scale steps of dynamic resolution
#define DYN_WINDOW_NS 500000000ull   // GPU time is averaged over half a second
#define DYN_HOLD_NS 1000000000ull    // and the scale held at least a second after a change
#define DYN_HIGH 0.92           // busy share of the frame budget above which the scale goes down
#define DYN_LOW 0.70            // and below which it goes up
#define DYN_AIM 0.82            // the share a change aims for

static PlatMutex res_lock = PLAT_MUTEX_INIT;
#define OUT_SCALE 1.0f          // the game resolution scale: the window's size does not change it (see above)

static float cur_max = 1, cur_scene = 1;   // the 3D scale set and in use
static int dyn_on;
static uint64_t win_start, win_frames, hold_until;
static double win_busy_ns;

static int console_height(void) { return strcmp(cfg_value("PLUCKOMP_OPERATION_MODE"), "handheld") ? 1080 : 720; }

// The 3D render scale of a PLUCKOMP_RENDER_SCALE value (a percentage).
float gfx_res_scene_scale_of(const char *v) {
    int p = atoi(v);
    if (p <= 0) p = 100;
    return (p < 25 ? 25 : p > 400 ? 400 : p) / 100.0f;
}

static float scene_scale(void) { return gfx_res_scene_scale_of(cfg_value("PLUCKOMP_RENDER_SCALE")); }

// The F1 menu's label: the field's 3D size at a 3D render scale. The game renders the field at 1600x900 docked, a
// 1920x1080 frame; handheld at the same share of 1280x720.
void gfx_res_size_3d(float scene, int *w3d, int *h3d) {
    float k = console_height() / 1080.0f;
    *w3d = (int)lroundf(1600 * k * scene), *h3d = (int)lroundf(900 * k * scene);
}

void gfx_res_apply(void) {
    plat_mutex_lock(&res_lock);
    float max = scene_scale();
    int dyn = cfg_bool("PLUCKOMP_DYNAMIC_RES");
    if (dyn != dyn_on) {
        rt_log("gfx: dynamic resolution %s", dyn ? "on: the 3D render scale follows the GPU's load" : "off");
        perf_gpu_timing_force(dyn);
        win_start = win_frames = 0, win_busy_ns = 0;
        perf_gpu_busy_take();
    }
    // A new maximum starts dynamic resolution from it; else the scale in use stays inside the new range
    if (!dyn || max != cur_max || !dyn_on) cur_scene = max;
    dyn_on = dyn, cur_max = max;
    vk_texture_set_render_scale(OUT_SCALE, cur_scene);
    plat_mutex_unlock(&res_lock);
}

// The frame budget: the frame limit, the game's 30 fps, or for "unlimited" the monitor's rate (60 unknown).
static double budget_ns(void) {
    double hz = frame_limit_hz();
    if (isinf(hz)) hz = gfx_window_refresh_hz() >= 20 ? gfx_window_refresh_hz() : 60;
    if (hz <= 0) hz = 30;
    return 1e9 / hz;
}

void gfx_res_frame(void) {
    if (!__atomic_load_n(&dyn_on, __ATOMIC_RELAXED)) return;
    plat_mutex_lock(&res_lock);
    uint64_t now = plat_now_ns();
    if (!dyn_on) goto out;
    win_busy_ns += (double)perf_gpu_busy_take();
    if (!win_start) win_start = now, win_frames = 0, win_busy_ns = 0;
    win_frames++;
    if (now - win_start < DYN_WINDOW_NS || !win_frames) goto out;
    double share = win_busy_ns / (double)win_frames / budget_ns();
    win_start = now, win_frames = 0, win_busy_ns = 0;
    if (now < hold_until || !(share > 0)) goto out;
    float lo = cur_max * 0.5f, s = cur_scene;
    if (lo < 0.25f) lo = 0.25f;
    // The GPU's time goes with the pixels, the square of the scale
    if (share > DYN_HIGH && s > lo) s = (float)(s * sqrt(DYN_AIM / share));
    else if (share < DYN_LOW && s < cur_max) s = (float)fmin(s * sqrt(DYN_AIM / share), s + 2 * DYN_STEP);
    else goto out;
    s = roundf(s / DYN_STEP) * DYN_STEP;
    s = s < lo ? lo : s > cur_max ? cur_max : s;
    if (fabsf(s - cur_scene) < DYN_STEP / 2) goto out;
    rt_log("gfx: dynamic resolution: GPU busy %.0f%% of the frame, 3D render scale %.0f%% -> %.0f%%", share * 100,
           cur_scene * 100, s * 100);
    cur_scene = s;
    hold_until = now + DYN_HOLD_NS;
    vk_texture_set_render_scale(OUT_SCALE, cur_scene);
out:
    plat_mutex_unlock(&res_lock);
}

float gfx_res_scene_scale(void) {
    plat_mutex_lock(&res_lock);
    float s = cur_scene;
    plat_mutex_unlock(&res_lock);
    return s;
}
