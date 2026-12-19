// The game's rendering resolution (the PC Settings page's Display tab): the scales vk_texture.c makes the game's render targets
// at (vk_texture_set_render_scale).
//
// The game resolution is the window's: the game renders its frame, the menus and the HUD at the window's drawable area
// (PLUCKOMP_WINDOW_SIZE windowed, the display mode in fullscreen, the monitor's size borderless), against the console's
// (1920x1080 docked, 1280x720 handheld: PLUCKOMP_OPERATION_MODE). The scale is the height of the game's picture in the
// window / the console's height, held to 0.5 to 4: the window's height, or on Linux with PLUCKOMP_ASPECT=fit in a
// window narrower than the game's shape (16:10) the height the present fits the picture into (out_scale_of). The
// game's images keep their 16:9 shape, and the present fits them into the window. Each new swapchain re-reads it
// (gfx_present.c create_swapchain), so it follows the window. Pikmin 4 draws
// its menus and HUD into the window image with render passes and composes the frame with draws, which the render scale
// covers; no shader stores into the window image (checked at the title, in the field, in the tablet and the Onion's
// menu at a 2560x1440 window).
//
// The 3D render scale is the game's own: Pikmin 4 renders the field at 1600x900 docked and upscales it to the
// 1920x1080 window image itself (with FSR 1 in place of its bilinear upscale, vk_fsr.c), so at a 4K game resolution
// the field is 3200x1800. PLUCKOMP_SCENE_SCALE sets a percentage of that. Keep the legacy
// PLUCKOMP_RENDER_SCALE override environment-only so old profiles cannot silently change the scene.
//
// PLUCKOMP_DYNAMIC_RES: 1 lowers the 3D render scale when the GPU cannot keep the frame limit, down to half of the
// one above, and raises it back when it has room, never above it. The GPU's busy time per frame comes from the
// submission timestamps (vk_sync.c, perf_gpu_busy), turned on while it is set. Each change re-creates the scaled
// targets (vk_texture.c rescale), so the scale moves in 5 % steps, at most once a second, and only past a margin
// either way.
//
// The game's aspect ratio (PLUCKOMP_GAME_ASPECT, issue 12): 16:9, the console's, or wider. rt_game_width widens the
// resolution the engine sets through r.SetRes (recomp/patches.py), and the game then renders, frames its camera and
// lays out its HUD for that shape; the screen-sized targets of that shape are render-scaled like 16:9 ones
// (vk_texture.c render_scale_of) and the present fits the wider picture into the window. The cvar is set at the
// start and on a change of console mode, so a new value applies at the next start.
//
// Threads: gfx_res_apply runs on the window thread (menu Apply), the present thread (a new swapchain) and at device
// start; gfx_res_frame on the presenting thread. The state is behind res_lock.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "ov.h"
#include "platform/platform.h"
#include "vk.h"

#define DYN_STEP 0.05f          // scale steps of dynamic resolution
#define DYN_WINDOW_NS 500000000ull   // GPU time is averaged over half a second
#define DYN_HOLD_NS 1000000000ull    // and the scale held at least a second after a change
#define DYN_HIGH 0.92           // busy share of the frame budget above which the scale goes down
#define DYN_LOW 0.70            // and below which it goes up
#define DYN_AIM 0.82            // the share a change aims for

static PlatMutex res_lock = PLAT_MUTEX_INIT;
static float cur_out = 1, cur_max = 1, cur_scene = 1;   // the game resolution scale, the 3D scale set and in use
static int dyn_on;
static uint64_t win_start, win_frames, hold_until;
static double win_busy_ns;

static int console_height(void) { return ov_handheld() ? 720 : 1080; }

// PLUCKOMP_GAME_ASPECT as width / height: 16:9, 21:9 (64:27, as 2560x1080 and the like), 32:9, or "window", the
// window's drawable area held to 16:9 .. 32:9. Unknown values are 16:9.
double gfx_game_aspect(void) {
    const char *v = cfg_start_value("PLUCKOMP_GAME_ASPECT");
    if (!strcmp(v, "21:9")) return 64.0 / 27;
    if (!strcmp(v, "32:9")) return 32.0 / 9;
    if (!strcmp(v, "window")) {
        int w = 0, h = 0;
        wsys_client_size(&w, &h);
        if (w <= 0 || h <= 0) gfx_cfg_window_size(&w, &h);
        double r = h > 0 ? (double)w / h : 16.0 / 9;
        return r < 16.0 / 9 ? 16.0 / 9 : r > 32.0 / 9 ? 32.0 / 9 : r;
    }
    return 16.0 / 9;
}

// The width the game gets from r.SetRes for the parsed w x h (recomp/patches.py, the cvar's sink at main+0x5b5d098;
// the game's thread). A 16:9 resolution is widened to PLUCKOMP_GAME_ASPECT at the same height, to a multiple of 8
// (2560x1080 and 1704x720 at 21:9); others pass unchanged.
static volatile float game_shape = 16.0f / 9;   // width / height of the resolution rt_game_width last gave

uint32_t rt_game_width(uint32_t w, uint32_t h) {
    if (!h || (uint64_t)w * 9 != (uint64_t)h * 16) return w;
    double a = gfx_game_aspect();
    uint32_t nw = a <= 16.0 / 9 + 1e-6 ? w : (uint32_t)(h * a / 8 + 0.5) * 8;
    if (nw < w) nw = w;
    game_shape = (float)nw / (float)h;
    if (nw == w) return w;
    static uint32_t logged;
    if (__atomic_exchange_n(&logged, nw * 4096 + h, __ATOMIC_RELAXED) != nw * 4096 + h)
        rt_log("gfx: game resolution %ux%u widened to %ux%u (PLUCKOMP_GAME_ASPECT=%s)", w, h, nw, h,
               cfg_start_value("PLUCKOMP_GAME_ASPECT"));
    return nw;
}

// The game resolution scale of a resolution "<w>x<h>", or of the window's drawable area for NULL. Before the window
// has a size (the device starts first, or it is minimized) PLUCKOMP_WINDOW_SIZE stands in for it. On Linux, with
// PLUCKOMP_ASPECT=fit, the height is that of the picture fitted into the window (gfx_present.c gfx_fit_rect), so a
// window narrower than the game's shape renders the picture at the size it is shown: 1280x720 on the Steam Deck's
// 1280x800 screen, where the whole height made 1422x800 images that the present then shrank. Windows keeps the
// window's whole height (a 16:10 monitor renders for its full height and the present scales the picture down).
static float out_scale_of(const char *res) {
    int w = 0, h = 0;
    if (!res) wsys_client_size(&w, &h);
    else if (sscanf(res, "%dx%d", &w, &h) != 2) h = 0;
    if (h <= 0) gfx_cfg_window_size(&w, &h);
    float fh = (float)h;
#ifdef __linux__
    float shape = game_shape;
    if (w > 0 && shape > 0 && strcmp(cfg_value("PLUCKOMP_ASPECT"), "stretch") && (float)w / shape < fh)
        fh = (float)w / shape;
#endif
    float s = fh / (float)console_height();
    return s < 0.5f ? 0.5f : s > 4 ? 4 : s;
}

// The 3D render scale: 1, or PLUCKOMP_RENDER_SCALE (a percentage) set in the environment.
static float scene_scale(void) {
    if (!cfg_from_env("PLUCKOMP_RENDER_SCALE")) {
        int pct = cfg_int("PLUCKOMP_SCENE_SCALE");
        return (pct < 50 ? 50 : pct > 120 ? 120 : pct) / 100.0f;
    }
    int p = atoi(cfg_value("PLUCKOMP_RENDER_SCALE"));
    if (p <= 0) p = 100;
    return (p < 25 ? 25 : p > 400 ? 400 : p) / 100.0f;
}

void gfx_res_apply(void) {
    plat_mutex_lock(&res_lock);
    float out = out_scale_of(NULL), max = scene_scale();
    int dyn = cfg_bool("PLUCKOMP_DYNAMIC_RES");
    if (dyn != dyn_on || max != cur_max) {
        hold_until = 0;
        rt_log("gfx: dynamic resolution %s", dyn ? "on: the 3D render scale follows the GPU's load" : "off");
        perf_gpu_timing_force(dyn);
        win_start = win_frames = 0, win_busy_ns = 0;
        perf_gpu_busy_take();
    }
    // A new maximum starts dynamic resolution from it; else the scale in use stays inside the new range
    if (!dyn || max != cur_max || !dyn_on) cur_scene = max;
    dyn_on = dyn, cur_out = out, cur_max = max;
    vk_texture_set_render_scale(cur_out, cur_scene);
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
    vk_texture_set_render_scale(cur_out, cur_scene);
out:
    plat_mutex_unlock(&res_lock);
}

float gfx_game_shape(void) { return game_shape; }

// FMinimalViewInfo (Pikmin 4 v2.0.0): FOV, AspectRatio, bConstrainAspectRatio bit 0, ProjectionMode (1 orthographic)
#define VIEW_FOV 0x18
#define VIEW_ASPECT 0x2c
#define VIEW_PROJECTION 0x31

static float view_float(uint64_t view, int off) {
    float f;
    memcpy(&f, (const void *)(uintptr_t)(view + off), 4);
    return f;
}

static uint32_t float_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

// The shape to give a constrained view: the game's when it is wider than 16:9 and the view is a 16:9 perspective
// one, else 0 (the view's own).
static float view_widened(uint64_t view) {
    float g = game_shape, a = view_float(view, VIEW_ASPECT);
    if (g < 1.80f || fabsf(a - 16.0f / 9) > 0.02f) return 0;
    if (*(const volatile uint8_t *)(uintptr_t)(view + VIEW_PROJECTION) == 1) return 0;
    return g;
}

// UCanvasPanelSlot::SynchronizeProperties (recomp/patches.py; the game thread): in a game wider than 16:9, a slot
// holding a bar 1920 units wide (the console's width) and at most BAR_MAX tall, anchored to its canvas's left edge,
// centre or right edge and placed there, is stretched across the canvas instead, so a bar the game lays across the
// 16:9 screen spans the wider one. In a canvas 1920 wide that is the same layout. The button bar under the "Load
// rescue file now?" dialog is two such slots: a 1920x84 box at the right edge of a full-width strip and the bar
// image centred in it. Taller widgets (whole 16:9 panels, as the file select's) keep their shape and place.
// LayoutData (FAnchorData) at +0x38: Offsets (left, top, right, bottom; for an unstretched axis position and size),
// Anchors (minimum x, y, maximum x, y), Alignment (x, y).
#define SLOT_OFFSETS 0x38
#define SLOT_ANCHORS 0x48
#define SLOT_ALIGNMENT 0x58
#define BAR_MAX 200

void rt_canvas_slot_widen(uint64_t slot) {
    if (game_shape < 1.80f || !slot) return;
    float *o = (float *)(uintptr_t)(slot + SLOT_OFFSETS), *a = (float *)(uintptr_t)(slot + SLOT_ANCHORS);
    float al = view_float(slot, SLOT_ALIGNMENT);
    if (a[0] != a[2] || (a[0] != 0 && a[0] != 0.5f && a[0] != 1) || al != a[0] || o[0] != 0 ||
        fabsf(o[2] - 1920) > 0.5f)
        return;
    if (a[1] != a[3] || !(o[3] > 0) || o[3] > BAR_MAX) return;   // a bar: its height set, not stretched
    static volatile int32_t logged;
    if (!plat_xchg32(&logged, 1)) rt_log("gfx: 1920-wide bars stretched across the wider screen");
    a[0] = 0, a[2] = 1, o[0] = o[2] = 0;
}

// The aspect ratio CalculateProjectionMatrixGivenView uses for the constrained view at view (recomp/patches.py).
uint32_t rt_view_aspect_bits(uint64_t view) {
    float g = view_widened(view);
    return float_bits(g > 0 ? g : view_float(view, VIEW_ASPECT));
}

// Its horizontal FOV in degrees: for a widened view the one that keeps the vertical FOV of the view's own shape.
uint32_t rt_view_fov_bits(uint64_t view) {
    float fov = view_float(view, VIEW_FOV), g = view_widened(view);
    if (g <= 0 || !(fov > 0.001f) || !(fov < 179)) return float_bits(fov);
    const double deg = 3.14159265358979323846 / 180;
    double wide = 2 * atan(tan(fov * deg / 2) * g / view_float(view, VIEW_ASPECT)) / deg;
    return float_bits((float)(wide < 170 ? wide : 170));
}

float gfx_res_scene_scale(void) {
    plat_mutex_lock(&res_lock);
    float s = cur_scene;
    plat_mutex_unlock(&res_lock);
    return s;
}
