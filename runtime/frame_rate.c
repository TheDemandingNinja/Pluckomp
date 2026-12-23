// The frame limit (PLUCKOMP_FPS_LIMIT, the PC Settings page's Display tab): 30, the game's own rate, or a higher one.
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
// Cutscenes follow the clock too. They are level sequences, and the game sets its sequence players to step by
// FApp::FixedDeltaTime instead of the frame's delta: UMovieSceneSequencePlayer::Update (main+0x49a7600 in v2.0.0)
// takes FixedDeltaTime, the double at main+0x8e27fd8 (1/30), whenever the player's byte at +0x680 is set, which a
// virtual setter (main+0x49f5dd0) does, and the sequence actor's tick (main+0x501d9b0) does the same with its own
// flag. Measured at 144 fps before: the player's position went up one sequence frame (1/30 s) per game frame, so
// cutscenes ran 4.8 times too fast. The engine reads FixedDeltaTime only when FApp's benchmarking or fixed time step
// flag is set (the bytes at main+0x987efe8 and main+0x987efea; UEngine::UpdateTimeAndHandleMaxTickRate then takes
// the frame's delta from it), and neither is in this game. So above 30 each present copies FApp::DeltaTime, the
// double at main+0x8e27fe0 that the engine sets from the clock each frame, into FixedDeltaTime, and the cutscenes
// advance by real time. The value lags one frame behind the game's, which only shifts when a frame's time shows up.
// At 30 FixedDeltaTime goes back to the value it had. If it does not read 1/30 the first time, or either flag is set,
// it is left alone.
//
// Game code that steps by a fixed 1/30 s per frame, which the runtime cannot reach, is lifted to call
// rt_frame_step_bits instead (recomp/patches.py): the Pikmin's stuck checks and move target, issue 9. While the
// engine's fixed rate is on the step is 1/30 as the game had it; above 30 it is FApp::DeltaTime, which the engine set
// from the clock at the start of this frame, held to 1/240..1/10 s. The caller's scale multiplies it (-0.5 for the
// game's -1/60).
//
// The jump onto Oatchi (issue 26) steps its own velocity, which PhysX then moves the jumper by. PhysX moves nothing for
// more than 1/30 s in a frame, however long the frame was (MaxPhysicsDeltaTime), so rt_physics_step_bits is the step
// held to that: with the whole of a 0.1 s frame the jump fell three times too fast for the way it went.
// rt_frame_rate_bits makes a speed of the way an actor went in the last frame, so it is 1 / the last frame's step, not
// this one's: after a long frame Oatchi's 239 units/s read as 1000. The step of the frame before is only known when
// the last call was in that frame (GFrameCounter); a jump calls every frame, and its first call takes this frame's.
//
// PLUCKOMP_FPS_EXACT=N@K or N@K/S, for measuring (measure.c, which has to be on): the engine keeps its fixed frame
// rate, 30 at first and N from K frames after the Sth level with a traced actor began (default 1). So
// every frame lasts exactly 1/N s of game time whatever the machine does, and runs at two rates start from the same
// moment of the game: a level takes a varying number of presents to load. PLUCKOMP_FPS_LIMIT is ignored then.
// frame_exact_us is the game time since that start, which the "@" lines of an input script count in. With ":clock" at
// the end the game goes to a frame limit of N at that moment instead, stepping by the clock as for players, and
// frame_exact_us is real time.
//
// Threads: frame_rate_present runs on the presenting thread; the engine reads the flag on the game thread at the
// start of its next frame. The limit is read from cfg each present, so a change in the menu applies at once.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"

#define ENGINE_PTR 0xa0418a0u      // main offset of GEngine (v2.0.0)
#define ENGINE_TICK 0x5b66ac0u     // main offset of UEngine::UpdateTimeAndHandleMaxTickRate (v2.0.0): the check
#define ENGINE_FLAGS 0x7a4u
#define ENGINE_FIXED_BIT 0x40u
#define ENGINE_FIXED_RATE 0x7a8u
#define APP_FIXED_DT 0x8e27fd8u    // main offset of FApp::FixedDeltaTime (double)
#define APP_DT 0x8e27fe0u          // main offset of FApp::DeltaTime (double)
#define APP_BENCHMARKING 0x987efe8u // main offset of FApp::bIsBenchmarking
#define APP_FIXED_STEP 0x987efeau  // main offset of FApp::bUseFixedTimeStep
#define FRAME_COUNTER 0x98a8550u   // main offset of GFrameCounter
#define LIMIT_MIN_HZ 20
#define LIMIT_MAX_HZ 240

static int exact_hz = -1;       // PLUCKOMP_FPS_EXACT's N, 0 when it is unset, -1 before it is read
static uint64_t exact_age;      // its K
static int exact_level = 1;     // its S
static int exact_clock;         // 1 with its ":clock"
static uint64_t exact_ns;       // the clock at its start
static uint64_t exact_from;     // the present the exact rate started at, 0 before
static int64_t exact_us = -1;   // game time since then, -1 before

static uint64_t engine_slot;   // address of GEngine; 0 for another build
static int engine_state;       // 0 not looked at yet, 1 the fields matched, -1 left alone
static uint64_t app_base;      // main's base for FApp's fields; 0 for another build
static int app_state;          // 0 not looked at yet, 1 FixedDeltaTime read 1/30, -1 left alone
static double app_fixed_dt;    // FixedDeltaTime as the game set it
static PlatMutex rate_lock;    // rt_frame_rate_bits

static int exact_on(void) {
    if (exact_hz < 0) {
        const char *v = cfg_get("PLUCKOMP_FPS_EXACT");
        int hz = 0, end = 0;
        unsigned long long at = 0;
        if (v) {
            int n = sscanf(v, "%d@%llu%n/%d%n", &hz, &at, &end, &exact_level, &end);
            exact_clock = n >= 2 && !strcmp(v + end, ":clock");
            if (n < 2 || (v[end] && !exact_clock) || hz < 30 + exact_clock || hz > LIMIT_MAX_HZ || !at || exact_level < 1)
                rt_fatal("frame rate: PLUCKOMP_FPS_EXACT=%s is not N@FRAMES[/LEVEL][:clock] with N from 30 to %d", v, LIMIT_MAX_HZ);
            if (!cfg_get("PLUCKOMP_MEASURE") || !cfg_get("PLUCKOMP_MEASURE_CLASSES"))
                rt_fatal("frame rate: PLUCKOMP_FPS_EXACT needs PLUCKOMP_MEASURE and PLUCKOMP_MEASURE_CLASSES to find the level");
        }
        exact_age = at;
        exact_hz = hz;
    }
    return exact_hz > 0;
}

int64_t frame_exact_us(void) { return __atomic_load_n(&exact_us, __ATOMIC_RELAXED); }

// Above 30, FApp::FixedDeltaTime follows FApp::DeltaTime, so sequence players that step by it keep real time. At 30,
// the game's value.
static void app_fixed_dt_follow(int fixed) {
    volatile double *fdt = (volatile double *)(uintptr_t)(app_base + APP_FIXED_DT);
    if (!app_state) {
        app_fixed_dt = *fdt;
        app_state = app_fixed_dt == 1.0 / 30 ? 1 : -1;
        if (app_state < 0)
            rt_log("frame rate: FApp::FixedDeltaTime reads %g, not 1/30; cutscenes left at it", app_fixed_dt);
    }
    if (app_state < 0) return;
    if (*(const volatile uint8_t *)(uintptr_t)(app_base + APP_BENCHMARKING) ||
        *(const volatile uint8_t *)(uintptr_t)(app_base + APP_FIXED_STEP))
        return;
    double dt = *(const volatile double *)(uintptr_t)(app_base + APP_DT);
    *fdt = fixed || !(dt > 0) ? app_fixed_dt : dt;
}

static float frame_step(void) {
    float step = 1.0f / 30;
    if (engine_state > 0 && app_state > 0) {
        uint64_t e = *(volatile uint64_t *)(uintptr_t)engine_slot;
        int fixed = e && (*(const volatile uint8_t *)(uintptr_t)(e + ENGINE_FLAGS) & ENGINE_FIXED_BIT);
        if (e && (!fixed || frame_exact_us() >= 0)) {
            double dt = *(const volatile double *)(uintptr_t)(app_base + APP_DT);
            if (dt > 0)
                step = (float)(dt < 1.0 / LIMIT_MAX_HZ ? 1.0 / LIMIT_MAX_HZ : dt > 0.1 ? 0.1 : dt);
        }
    }
    return step;
}

static float physics_step(void) {
    float step = frame_step();
    return step > 1.0f / 30 ? 1.0f / 30 : step;
}

static uint32_t float_bits(float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    return bits;
}

uint32_t rt_frame_step_bits(float scale) { return float_bits(frame_step() * scale); }

uint32_t rt_physics_step_bits(float scale) { return float_bits(physics_step() * scale); }

// Frames per second for game code that has 30 there; at 30 fps it is the game's own 0x41efffff.
uint32_t rt_frame_rate_bits(void) {
    static uint64_t frame;
    static float step, last;
    float now = physics_step();
    if (!app_base) return float_bits(1.0f / now);
    uint64_t n = *(const volatile uint64_t *)(uintptr_t)(app_base + FRAME_COUNTER);
    plat_mutex_lock(&rate_lock);
    if (n != frame) last = n == frame + 1 ? step : now, step = now, frame = n;
    float r = 1.0f / last;
    plat_mutex_unlock(&rate_lock);
    return float_bits(r);
}

void frame_rate_install(void) {
    const RtLoaded *m = ldr_module(0);
    if (strcmp(m->name, "main") || ENGINE_PTR + 8 > m->size || !rt_dispatch_lookup(m->base + ENGINE_TICK)) {
        rt_log("frame rate: not the v2.0.0 main; the frame limit only paces presents");
        return;
    }
    plat_mutex_init(&rate_lock);
    engine_slot = m->base + ENGINE_PTR;
    app_base = m->base;
}

// Shared with the Display row so its preview is independent of the currently applied frame limit.
int frame_display_limit(void) {
    double d = gfx_window_refresh_hz();
    int hz = d >= LIMIT_MIN_HZ ? (int)(d + 0.5) : 60;
    return hz <= 30 ? 30 : hz > LIMIT_MAX_HZ ? LIMIT_MAX_HZ : hz;
}

double frame_limit_hz(void) {
    if (exact_on()) return frame_exact_us() >= 0 && exact_hz > 30 ? exact_hz : 0;
    const char *v = cfg_value("PLUCKOMP_FPS_LIMIT");
    int hz;
    if (!strcmp(v, "unlimited")) return INFINITY;   // no pacing: present_period gives 0
    hz = !strcmp(v, "display") ? frame_display_limit() : atoi(v);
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
    if (exact_on()) {
        uint64_t n = rt_presents() + 1;   // this present's number: boot.c counts it after this call
        if (!exact_from) {
            if (measure_age(exact_level) < exact_age) return;
            exact_from = n;
            exact_ns = plat_now_ns();
            app_fixed_dt_follow(1);
            if (!exact_clock) {
                float rate = (float)exact_hz;
                memcpy((void *)(uintptr_t)(e + ENGINE_FIXED_RATE), &rate, 4);
                if (app_state > 0) *(volatile double *)(uintptr_t)(app_base + APP_FIXED_DT) = 1.0 / exact_hz;
            }
            rt_log("frame rate: %s %d fps from present %llu", exact_clock ? "limited to" : "exactly", exact_hz, (unsigned long long)n);
            measure_started();
        }
        int64_t us = exact_clock ? (int64_t)((plat_now_ns() - exact_ns) / 1000)
                                 : (int64_t)((n - exact_from) * 1000000 / (uint64_t)exact_hz);
        __atomic_store_n(&exact_us, us, __ATOMIC_RELAXED);
        if (!exact_clock) return;
    }
    int want_fixed = frame_limit_hz() == 0;
    app_fixed_dt_follow(want_fixed);
    if (!!(*flags & ENGINE_FIXED_BIT) == want_fixed) return;
    *flags = (uint8_t)(want_fixed ? *flags | ENGINE_FIXED_BIT : *flags & ~ENGINE_FIXED_BIT);
    rt_log("frame rate: %s at present %llu", want_fixed ? "the game's fixed 30 fps" : "game time from the clock",
           (unsigned long long)rt_presents());
}
