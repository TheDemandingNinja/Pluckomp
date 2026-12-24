// The measurement mode for frame rate work (Pikmin 4 v2.0.0 only; docs/building.md, "Measuring at another frame
// rate"): PLUCKOMP_MEASURE=FILE writes what chosen actors do, frame by frame, so runs at two frame rates can be
// compared (tools/compare_trace.py). Nothing is installed and nothing is read from the game without it. It pairs with
// PLUCKOMP_FPS_EXACT (frame_rate.c), whose clock the times are in, and "@" lines of an input script (input.c).
//
// Only indirect calls can be rerouted (dispatch.c rt_dispatch_reroute), so the hooks sit on virtual functions:
// - the AI components' TickComponent (main+0xe47800): x0 the component, its actor at +0x208, its state machine's root
//   state at +0x218, each state's child state at +0x68. One line per actor and frame for the actors whose class name
//   begins with one of PLUCKOMP_MEASURE_CLASSES (comma separated; "*" is every actor). The first of them marks the
//   levels: one begins when it runs for the first time, at another address or after LEVEL_GAP presents without a tick.
//   measure_age counts the presents since then. It goes on while the actor does not tick, as behind a full-screen menu,
//   so an input script can press its way through one.
// - the enter, update, contact and exit functions of the state in which a Pikmin jumps onto Oatchi (vtable
//   main+0x89c1c18): one line per call, for every Pikmin.
// - the player controller's per-frame virtual (main+0x58ce2b0, as in debug_warp.c, which may have it first): a "cam" line
//   with the view of its camera manager, in the game and in cutscenes: the place, the angles (pitch, yaw, roll) as the
//   speed, the field of view as the result * 1000. The manager made it at the end of the last frame, whose time it gets.
// - the tick of a level sequence's actor, main+0x501d9b0: a "seq" line with where its player is, in seconds, as x.
// A state holds its actor at +0x60, the number of its updates at +0xc8, and this one its parameters at +0x90, with a
// weak pointer to the actor it jumps to at +0x14 (index, serial number).
//
// The file is CSV with a header; "kind" says which hook wrote a line. Hooks run on whichever thread the game calls them
// from, so writing takes a lock.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "platform/platform.h"

#define AI_TICK 0xe47800u
#define PC_TICK 0x58ce2b0u
#define SEQ_TICK 0x501d9b0u
#define CAM_MGR 0x2c0u            // APlayerController::PlayerCameraManager
#define VIEW_TARGET 0xfa0u        // APlayerCameraManager::ViewTarget: the actor, then at +0x10 its FMinimalViewInfo
#define SEQ_PLAYER 0x250u         // ALevelSequenceActor::SequencePlayer
#define SEQ_RATE 0x580u           // the player's position: the rate it counts in (two ints), the frame at +0x14, its part
#define JUMP_ENTER 0x16d47f0u
#define JUMP_UPDATE 0x16d5400u
#define JUMP_CONTACT 0x16d6240u
#define JUMP_EXIT 0x16d6610u
#define NAME_POOL 0x98bd640u      // FNamePool, entry blocks at +0x28
#define OBJ_CHUNKS 0x98d75f0u     // GUObjectArray: chunks of 64K items of 0x18 bytes
#define OBJ_COUNT 0x98d7604u
#define GAME_CONFIG 0x93d1570u    // the game's GameConfig object
#define CHECK2 0x8218d6au         // "MyPlayerController" in UTF-16, as debug_warp.c debug_install checks
#define ACTOR_POS 0x16e0u
#define ACTOR_VEL 0x16b8u
#define ACTOR_AIR_FRAMES 0x1cd8u  // physics frames since ground contact
#define CLASS_MAX 1024
#define LEVEL_GAP 30u

static uint64_t g_base;
static FILE *g_out;
static PlatMutex g_lock;
static char g_want[256];
static int64_t g_flushed;
static volatile uint64_t g_level_at;     // the present the current level began at
static volatile int g_level;             // how many have begun
static uint64_t g_first, g_first_at;     // the actor that marks them and its last present, under g_lock
static GuestFn ai_tick, pc_tick, seq_tick, jump_enter, jump_update, jump_contact, jump_exit;
static struct { uint64_t cls, fname; char name[64]; int wanted, first; } g_class[CLASS_MAX];   // under g_lock
static int g_nclass;

static uint64_t rd64(uint64_t a) { return *(const uint64_t *)(uintptr_t)a; }
static uint32_t rd32(uint64_t a) { return *(const uint32_t *)(uintptr_t)a; }

static void fname(uint64_t at, char *buf, size_t cap) {
    uint32_t idx = rd32(at), num = rd32(at + 4);
    uint64_t blk = rd64(g_base + NAME_POOL + 0x28 + (uint64_t)(idx >> 16) * 8);
    snprintf(buf, cap, "?");
    if (!mem_guest_readable(blk, 2)) return;
    const uint8_t *e = (const uint8_t *)(uintptr_t)(blk + (uint64_t)(idx & 0xffff) * 2);
    int h = e[0] | e[1] << 8, len = h >> 6;
    if ((h & 1) || len >= (int)cap - 12) return;   // a wide name, or too long
    if (num) snprintf(buf, cap, "%.*s_%u", len, (const char *)e + 2, num - 1);
    else snprintf(buf, cap, "%.*s", len, (const char *)e + 2);
}

// The index in g_class of an object's class, whose name is looked up once. The FName is compared too: a level's classes
// go with it, and another may take the address. Under g_lock.
static int class_of(uint64_t obj) {
    uint64_t cls = rd64(obj + 0x10), name = rd64(cls + 0x18);
    for (int i = 0; i < g_nclass; i++)
        if (g_class[i].cls == cls && g_class[i].fname == name) return i;
    if (g_nclass == CLASS_MAX) return CLASS_MAX - 1;
    int i = g_nclass++;
    g_class[i].cls = cls, g_class[i].fname = name;
    fname(cls + 0x18, g_class[i].name, sizeof g_class[i].name);
    for (const char *w = g_want; *w; w += strcspn(w, ","), w += *w == ',') {
        size_t n = strcspn(w, ",");
        if (n && (*w == '*' || !strncmp(g_class[i].name, w, n))) g_class[i].wanted = 1, g_class[i].first |= w == g_want;
    }
    return i;
}

static void line(const char *kind, uint64_t actor, int cls, uint64_t state, int result, uint64_t target) {
    float p[3], v[3], t[3] = {0};
    memcpy(p, (const void *)(uintptr_t)(actor + ACTOR_POS), 12);
    memcpy(v, (const void *)(uintptr_t)(actor + ACTOR_VEL), 12);
    if (target) memcpy(t, (const void *)(uintptr_t)(target + ACTOR_POS), 12);
    int64_t us = frame_exact_us();
    fprintf(g_out, "%s,%.6f,%llu,%s,%llx,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%llx,%d,%d,%d,%.3f,%.3f,%.3f\n", kind,
            (double)us / 1e6, (unsigned long long)rt_presents(), g_class[cls].name, (unsigned long long)actor, p[0], p[1],
            p[2], v[0], v[1], v[2], state ? (unsigned long long)(rd64(state) - g_base) : 0ull,
            state ? (int)rd32(state + 0xc8) : 0, (int)rd32(actor + ACTOR_AIR_FRAMES), result, t[0], t[1], t[2]);
    if (us - g_flushed > 1000000) fflush(g_out), g_flushed = us;
}

static void ai_tick_hook(Cpu *c) {
    uint64_t actor = rd64(c->x[0] + 0x208), state = rd64(c->x[0] + 0x218);
    if (actor) {
        for (uint64_t s; state && (s = rd64(state + 0x68)); state = s) {}
        plat_mutex_lock(&g_lock);
        int cls = class_of(actor);
        if (g_class[cls].first && rt_presents() != g_first_at) {
            uint64_t n = rt_presents();
            if (actor != g_first || n - g_first_at >= LEVEL_GAP) {
                __atomic_store_n(&g_level_at, n, __ATOMIC_RELAXED);
                __atomic_store_n(&g_level, g_level + 1, __ATOMIC_RELEASE);
                rt_log("measure: level %d: %s runs from present %llu", g_level, g_class[cls].name, (unsigned long long)n);
            }
            g_first = actor, g_first_at = n;
        }
        if (g_class[cls].wanted && frame_exact_us() >= 0) line("ai", actor, cls, state, 0, 0);
        plat_mutex_unlock(&g_lock);
    }
    __attribute__((musttail)) return ai_tick(c);
}

static void plain_line(const char *kind, int64_t us, uint64_t obj, const float v[6], int result) {
    plat_mutex_lock(&g_lock);
    fprintf(g_out, "%s,%.6f,%llu,%s,%llx,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,0,0,0,%d,0,0,0\n", kind, (double)us / 1e6,
            (unsigned long long)rt_presents(), g_class[class_of(obj)].name, (unsigned long long)obj, v[0], v[1], v[2], v[3],
            v[4], v[5], result);
    plat_mutex_unlock(&g_lock);
}

static void pc_tick_hook(Cpu *c) {
    static int64_t last = -1;   // the last frame's time
    int64_t us = frame_exact_us();
    frame_exact_tick();
    uint64_t mgr = rd64(c->x[0] + CAM_MGR);
    if (last >= 0 && us > last && mgr) {
        uint64_t target = rd64(mgr + VIEW_TARGET);
        float v[7];
        memcpy(v, (const void *)(uintptr_t)(mgr + VIEW_TARGET + 0x10), sizeof v);
        if (target) plain_line("cam", last, target, v, (int)(v[6] * 1000));
    }
    last = us;
    __attribute__((musttail)) return pc_tick(c);
}

static void seq_tick_hook(Cpu *c) {
    uint64_t actor = c->x[0];
    seq_tick(c);
    uint64_t p = rd64(actor + SEQ_PLAYER);
    int64_t us = frame_exact_us();
    if (!p || us < 0) return;
    int32_t at[6];   // rate (numerator, denominator), three fields, the frame
    float part;
    memcpy(at, (const void *)(uintptr_t)(p + SEQ_RATE), sizeof at);
    memcpy(&part, (const void *)(uintptr_t)(p + SEQ_RATE + 0x18), 4);
    if (!at[0]) return;
    float v[6] = {(float)((at[5] + (double)part) * at[1] / at[0])};
    plain_line("seq", us, actor, v, 0);
}

// The actor the jump goes to, or 0 when it is gone
static uint64_t jump_target(uint64_t state) {
    uint64_t par = rd64(state + 0x90);
    uint32_t idx = rd32(par + 0x14), serial = rd32(par + 0x18);
    if (!serial || idx >= rd32(g_base + OBJ_COUNT)) return 0;
    uint64_t item = rd64(rd64(g_base + OBJ_CHUNKS) + (uint64_t)(idx >> 16) * 8) + (uint64_t)(idx & 0xffff) * 0x18;
    return rd32(item + 0x10) == serial ? rd64(item) : 0;
}

static void jump_line(const char *kind, uint64_t state, int result) {
    uint64_t actor = rd64(state + 0x60);
    if (!actor || frame_exact_us() < 0) return;
    plat_mutex_lock(&g_lock);
    line(kind, actor, class_of(actor), state, result, jump_target(state));
    plat_mutex_unlock(&g_lock);
}

static void jump_enter_hook(Cpu *c) {
    uint64_t state = c->x[0];
    jump_line("jump-enter", state, 0);
    jump_enter(c);
}

// The update returns 0 while the jump goes on
static void jump_update_hook(Cpu *c) {
    uint64_t state = c->x[0];
    jump_update(c);
    uint64_t r = c->x[0];
    jump_line("jump-update", state, (int)(uint32_t)r);
}

static void jump_contact_hook(Cpu *c) {
    jump_line("jump-contact", c->x[0], 0);
    __attribute__((musttail)) return jump_contact(c);
}

static void jump_exit_hook(Cpu *c) {
    jump_line("jump-exit", c->x[0], 0);
    __attribute__((musttail)) return jump_exit(c);
}

static void hook(uint32_t off, GuestFn fn, GuestFn *orig) {
    *orig = rt_dispatch_lookup(g_base + off);
    if (!*orig || !rt_dispatch_reroute(g_base + off, fn)) rt_fatal("measure: cannot reroute main+%#x", off);
}

int measure_level(void) { return __atomic_load_n(&g_level, __ATOMIC_ACQUIRE); }

uint64_t measure_age(int level) {
    if (measure_level() < level) return 0;
    uint64_t n = rt_presents(), at = __atomic_load_n(&g_level_at, __ATOMIC_RELAXED);
    return n < at ? 0 : n - at + 1;
}

// Once the exact rate starts: the two GameConfig fields the movement code picks its path by
void measure_started(void) {
    uint64_t cfg = g_out ? rd64(g_base + GAME_CONFIG) : 0;
    if (!cfg) return;
    rt_log("measure: GameConfig +0x1078 (ApplyReservedMethod) %u, +0xccc %u",
           *(const uint8_t *)(uintptr_t)(cfg + 0x1078), *(const uint8_t *)(uintptr_t)(cfg + 0xccc));
}

void measure_install(void) {
    const char *path = cfg_get("PLUCKOMP_MEASURE"), *want = cfg_get("PLUCKOMP_MEASURE_CLASSES");
    if (!path) return;
    const RtLoaded *m = ldr_module(0);
    static const char check[] = "MyPlayerController";
    int ok = !strcmp(m->name, "main") && CHECK2 + 64 < m->size;
    for (size_t i = 0; ok && i < sizeof check; i++) ok = ((const uint16_t *)(uintptr_t)(m->base + CHECK2))[i] == (uint8_t)check[i];
    if (!ok) rt_fatal("measure: not the v2.0.0 main");
    g_out = fopen(path, "w");
    if (!g_out) rt_fatal("measure: cannot write %s", path);
    g_base = m->base;
    snprintf(g_want, sizeof g_want, "%s", want ? want : "");
    plat_mutex_init(&g_lock);
    fprintf(g_out, "kind,time,present,class,actor,x,y,z,vx,vy,vz,state,ticks,air,result,tx,ty,tz\n");
    if (*g_want) hook(AI_TICK, ai_tick_hook, &ai_tick);
    hook(PC_TICK, pc_tick_hook, &pc_tick);
    hook(SEQ_TICK, seq_tick_hook, &seq_tick);
    hook(JUMP_ENTER, jump_enter_hook, &jump_enter);
    hook(JUMP_UPDATE, jump_update_hook, &jump_update);
    hook(JUMP_CONTACT, jump_contact_hook, &jump_contact);
    hook(JUMP_EXIT, jump_exit_hook, &jump_exit);
    rt_log("measure: tracing to %s", path);
}
