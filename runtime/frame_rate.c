// The frame limit (PLUCKOMP_FPS_LIMIT, the F1 menu's Game tab): 30, the game's own rate, or a higher one.
//
// Pikmin 4 runs Unreal Engine 4 with a fixed frame rate: UEngine's bUseFixedFrameRate is set and FixedFrameRate is 30,
// so UEngine::UpdateTimeAndHandleMaxTickRate (main+0x5b66ac0 in v2.0.0) advances the game clock by exactly 1/30 s per
// frame and sleeps (0.1 ms SleepThread steps) until 1/30 s has passed. NVN's present interval is 2 as well. Unpaced
// presents alone still gave 29.9 fps.
//
// A limit above 30 clears bUseFixedFrameRate: the engine then takes the frame's delta from the clock, as UE4 does on
// PC, and stops waiting; the present pacer (nvn_api_obj.c present_period) holds each frame to the limit instead of
// the game's interval. Measured windowed with a 144 limit on the way to the title: 128.6 fps mean (was 29.9), and
// the intro movie kept its wall-clock speed. Game logic that counts frames instead of time runs faster at a higher
// limit: the title's logo wait (docs/coverage.md) is 246 frames, so it ends sooner. At 30 the flag is set back and the
// game is paced as on a console. "unlimited" turns the fixed rate off and paces nothing: frames come as fast as the
// game, the GPU and the present mode allow (fifo still holds them to the monitor). A number is held to 240 at most.
//
// The engine object is UE4's GEngine, a pointer at main+0xa0418a0 in v2.0.0; the flags byte at +0x7a4 holds
// bUseFixedFrameRate in bit 6, FixedFrameRate is the float at +0x7a8. For another build, or a byte and float that do
// not read 1 and 30 the first time, nothing is touched and the limit only paces presents.
//
// Threads: frame_rate_present runs on the presenting thread; the engine reads the flag on the game thread at the
// start of its next frame. The limit is read from cfg each present, so a change in the menu applies at once.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "gfx.h"
#include "host.h"

#define ENGINE_PTR 0xa0418a0u      // main offset of GEngine (v2.0.0)
#define ENGINE_TICK 0x5b66ac0u     // main offset of UEngine::UpdateTimeAndHandleMaxTickRate (v2.0.0): the check
#define ENGINE_FLAGS 0x7a4u
#define ENGINE_FIXED_BIT 0x40u
#define ENGINE_FIXED_RATE 0x7a8u
#define LIMIT_MIN_HZ 20
#define LIMIT_MAX_HZ 240

static uint64_t engine_slot;   // address of GEngine; 0 for another build
static int engine_state;       // 0 not looked at yet, 1 the fields matched, -1 left alone

void frame_rate_install(void) {
    const RtLoaded *m = ldr_module(0);
    if (strcmp(m->name, "main") || ENGINE_PTR + 8 > m->size || !rt_dispatch_lookup(m->base + ENGINE_TICK)) {
        rt_log("frame rate: not the v2.0.0 main; the frame limit only paces presents");
        return;
    }
    engine_slot = m->base + ENGINE_PTR;
}

double frame_limit_hz(void) {
    const char *v = cfg_value("PLUCKOMP_FPS_LIMIT");
    int hz;
    if (!strcmp(v, "unlimited")) return INFINITY;   // no pacing: present_period gives 0
    if (!strcmp(v, "display")) {
        double d = gfx_window_refresh_hz();
        hz = d >= LIMIT_MIN_HZ ? (int)(d + 0.5) : 60;
    } else {
        hz = atoi(v);
    }
    if (hz <= 30) return 0;
    return hz > LIMIT_MAX_HZ ? LIMIT_MAX_HZ : hz;
}

void frame_rate_present(void) {
    if (!engine_slot || engine_state < 0) return;
    uint64_t e = *(volatile uint64_t *)(uintptr_t)engine_slot;
    if (!e) return;
    volatile uint8_t *flags = (volatile uint8_t *)(uintptr_t)(e + ENGINE_FLAGS);
    if (!engine_state) {
        float rate;
        memcpy(&rate, (const void *)(uintptr_t)(e + ENGINE_FIXED_RATE), 4);
        if (!(*flags & ENGINE_FIXED_BIT) || rate != 30.0f) {
            rt_log("frame rate: the engine's fixed frame rate reads %d at %.3g, not 1 at 30; left alone",
                   !!(*flags & ENGINE_FIXED_BIT), rate);
            engine_state = -1;
            return;
        }
        engine_state = 1;
    }
    int want_fixed = frame_limit_hz() == 0;
    if (!!(*flags & ENGINE_FIXED_BIT) == want_fixed) return;
    *flags = (uint8_t)(want_fixed ? *flags | ENGINE_FIXED_BIT : *flags & ~ENGINE_FIXED_BIT);
    rt_log("frame rate: %s at present %llu", want_fixed ? "the game's fixed 30 fps" : "game time from the clock",
           (unsigned long long)rt_presents());
}
