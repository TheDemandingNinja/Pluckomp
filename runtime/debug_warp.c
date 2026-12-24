// The PC Settings page's Debug tab for Pikmin 4 v2.0.0 (debug.h): Unlock, Warp and Teleport. Research and how sure each
// offset is: notes/debug-warp.md (not in the repository); the same facts are summed up at each definition here.
//
// The switch: `debug_menu = 1` in <profile>/settings.ini, read once (cfg.c cfg_file_get, the file only: no
// environment variable, flag or key turns it on, and cfg_set refuses the name, so the menu's Apply never writes it).
// Missing or 0, debug_install installs nothing and logs nothing, and the menu shows no DEBUG tab.
//
// Only indirect calls can be rerouted (dispatch.c rt_dispatch_reroute), so the hooks sit on virtual functions:
// - APlayerController's virtual at main+0x58ce2b0 (vtable slot 130) runs once per present on the game thread, from the
//   title on, with the player controller in x0. Its wrapper runs the menu's requests there (guest calls go through
//   rt_call), then the game's own function. AMyPlayerController, the game's controller, overrides nothing but its
//   destructor, so this is the function the game's controller runs.
//
// Unlock: the game's "is area unlocked" (main+0x1d3cc50 -> main+0x1c56ad0) reads the player save's base camp records:
// *(*(main+0x93cb038)+0x1f8) is the player save, its +0xb00 an array of 0x28-byte records indexed by area id, two
// bytes {state, flag} per base camp. An area is unlocked when one of its camps has state 3 (Active in
// EAreaBaseCampState). The check is only reached by direct calls, so it cannot be wrapped: Unlock sets the first
// camp's state of every area to Active in the loaded save and keeps the old bytes, which Off puts back. A save the
// game writes while it is on keeps the unlock.
//
// Warp: the game's own level move (game_move below: main+0x1e99a40 with "PortalMove", the request filled from a portal
// of the current world and pointed at the map asked for), which keeps the day, the squad and the story going. A world
// with no portal (the prologue) falls back to UGameplayStatics::OpenLevel (main+0x54d8b40, the body behind the exec
// thunk at main+0x5d38b50) with the map's full package path, the travel Unreal's `open` does: it replaces the world,
// and the game then runs its own start flow again from the save's progress (from a prologue save: the "one month
// later" card and the ID badge screen) rather than going into the map asked for.
//
// Teleport: the player character is no pawn of the controller (AController::Pawn stays NULL). The controller's
// camera manager (APlayerController::PlayerCameraManager, +0x2c0) views the game's camera actor
// (APlayerCameraManager::ViewTarget.Target, +0xfa0), an ACarrotPlayerCamera, whose OrimaOwner (+0x860) is the
// captain the player moves (GLucky_C in the prologue: the one actor that moved with the stick, checked against every
// actor's position). Its root component (AActor::RootComponent, +0x130) holds the world location at +0x1d0; the move
// is AActor::TeleportTo (vtable +0x508, as AActor::K2_TeleportTo at main+0x50dc150 calls it) with bNoCheck set, so a
// move into geometry is not refused.
#include "debug.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "platform/platform.h"

// ---- v2.0.0 offsets in main
#define PC_TICK 0x58ce2b0u        // APlayerController virtual, slot 130: once per present on the game thread
#define FNAME_CTOR 0x37d14c0u     // FName(const TCHAR *, len, EFindName): x0 the UTF-16 text, x1 its length, w2 1 (add)
#define OPEN_LEVEL 0x54d8b40u     // UGameplayStatics::OpenLevel(WorldContext, FName, bool bAbsolute, const FString &)
#define SAVE_ROOT 0x93cb038u      // a game global: its +0x1f8 is the player save
#define SAVE_AT 0x1f8u
#define CAMPS_AT 0xb00u           // in the player save: TArray of base camp records, one per area id
#define CAMP_SIZE 0x28u
#define CAMP_ACTIVE 3             // EAreaBaseCampState::Active
#define PAWN_AT 0x258u            // AController::Pawn
#define CAM_MGR_AT 0x2c0u         // APlayerController::PlayerCameraManager
#define VIEW_TARGET_AT 0xfa0u     // APlayerCameraManager::ViewTarget.Target
#define OWNER_AT 0x860u           // ACarrotPlayerCamera::OrimaOwner
#define CAMERA_CLASS 0x942c120u   // ACarrotPlayerCamera::StaticClass's cached UClass
#define ROOT_AT 0x130u            // AActor::RootComponent
#define WORLD_POS_AT 0x1d0u       // USceneComponent's world transform, translation
#define REL_ROT_AT 0x128u         // USceneComponent::RelativeRotation
#define TELEPORT_VT 0x508u        // AActor::TeleportTo in the vtable
// Text the build check looks for: "Area%03d_P" and "MyPlayerController" in UTF-16, as v2.0.0's rodata holds them
#define CHECK1 0x829613cu
#define CHECK2 0x8218d6au
#define MOVE_UP 300.0f            // Unreal units (cm) for Move up

static int g_on = -1;             // the settings.ini switch, -1 before it is read
static int g_hooked;              // the build is v2.0.0 and the hook is in
static uint64_t g_base;
static GuestFn tick_original;

int debug_menu_on(void) {
    if (g_on < 0) {
        const char *v = cfg_file_get("PLUCKOMP_DEBUG_MENU");
        g_on = v && strcmp(v, "0") != 0;
    }
    return g_on;
}

// ---- requests from the window thread, run on the game thread
enum { REQ_NONE, REQ_WARP, REQ_SAVE, REQ_RETURN, REQ_UP, REQ_PORTALS, REQ_TO, REQ_ACTORS, REQ_NEAR };
static volatile int32_t g_req, g_req_arg, g_unlock;
// The result each row shows: 0 nothing yet, else one of these
enum { ST_NONE, ST_QUEUED, ST_DONE, ST_NO_PLAYER, ST_NOTHING_SAVED, ST_FAILED, ST_OFF };
static volatile int32_t g_status[8];   // REQ_WARP .. REQ_NEAR
static volatile int32_t g_saved;       // a position is saved
static float g_pos[3], g_rot[3];       // the saved one; written on the game thread before g_saved
static float g_to[3];                  // where the test hook's "to" goes; written on the game thread before the request
static char g_near[48];                // the class of actor its "near" goes to, the same

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

static void request(int req, int arg) {
    if (!g_hooked) {
        st(&g_status[req - REQ_WARP], ST_OFF);
        return;
    }
    st(&g_req_arg, arg);
    st(&g_status[req - REQ_WARP], ST_QUEUED);
    st(&g_req, req);
}

// ---- the warp list: the game's maps, from the directory index of romfs Carrot4-Switch.utoc
#define WARP_MAX 192
typedef struct { char label[24], path[112]; } Warp;
static Warp g_warp[WARP_MAX];
static int g_nwarp;
static int g_area_id[16], g_nareas;   // the area ids with a map (Area%03d_P, id < 12): Unlock's areas

// One map file: ".../Maps/<...>/<Name>_P.umap" under "<mount>Carrot4/Content/" becomes "/Game/<...>/<Name>_P". Areas,
// caves and Dandori battles (DDB) are listed; the rest (title, boot, transition, test maps) are not.
static void warp_add(const char *full) {
    const char *c = strstr(full, "Carrot4/Content/");
    size_t n = strlen(full);
    if (!c || n < 7 || strcmp(full + n - 7, "_P.umap") || g_nwarp == WARP_MAX) return;
    const char *name = strrchr(full, '/') + 1;
    Warp w;
    int k = 0;
    if (strstr(full, "/Maps/Main/Area/") && !strncmp(name, "Area", 4)) {
        int id = atoi(name + 4);
        snprintf(w.label, sizeof w.label, "AREA%03d", id);
        if (id > 0 && id < 12 && g_nareas < 16) g_area_id[g_nareas++] = id;
        k = 0;
    } else if (strstr(full, "/Maps/Madori/Cave/") && !strncmp(name, "Cave", 4)) {
        snprintf(w.label, sizeof w.label, "CAVE%.3s %.3s", name + 4, name + 8);   // Cave016_F19_P -> CAVE016 F19
        k = 1;
    } else if (strstr(full, "/Maps/Madori/Ddb/") && !strncmp(name, "DDB_", 4)) {
        snprintf(w.label, sizeof w.label, "DDB %.*s", (int)(n - (size_t)(name - full) - 7 - 4), name + 4);
        k = 2;
    } else {
        return;
    }
    for (char *p = w.label; *p; p++)
        if (*p == '_') *p = ' ';
    snprintf(w.path, sizeof w.path, "/Game/%.*s", (int)(n - (size_t)(c - full) - 16 - 5), c + 16);
    // keep areas, then caves, then battles, each in name order
    int at = g_nwarp;
    while (at > 0) {
        const Warp *p = &g_warp[at - 1];
        int pk = !strncmp(p->label, "AREA", 4) ? 0 : !strncmp(p->label, "CAVE", 4) ? 1 : 2;
        if (pk < k || (pk == k && strcmp(p->label, w.label) <= 0)) break;
        at--;
    }
    memmove(&g_warp[at + 1], &g_warp[at], (size_t)(g_nwarp - at) * sizeof *g_warp);
    g_warp[at] = w;
    g_nwarp++;
}

// FIoStoreTocHeader (Unreal IoStore, TOC version 2): the directory index follows the chunk ids (12 bytes), offsets
// and lengths (10), compression blocks, method names and, when signed, the signatures. FIoDirectoryIndexResource: the
// mount point, directory entries {name, first child, next sibling, first file}, file entries {name, next, user data}
// and the name table.
typedef struct { const uint8_t *p, *end; } Rd;
static uint32_t rd32(Rd *r) {
    uint32_t v = 0;
    if (r->end - r->p >= 4) memcpy(&v, r->p, 4);
    r->p += 4;
    return v;
}
static int rd_str(Rd *r, char *out, size_t cap) {   // ASCII FString; 0 on a UTF-16 or broken one
    int32_t n = (int32_t)rd32(r);
    if (n <= 0 || r->end - r->p < n || (size_t)n > cap) return 0;
    memcpy(out, r->p, (size_t)n);
    out[n - 1] = 0;
    r->p += n;
    return 1;
}

static void warp_scan(const char *utoc) {
    uint64_t size = 0;
    uint8_t *b = plat_file_read(utoc, &size);
    if (!b || size < 144 || memcmp(b, "-==--==--==--==-", 16)) {
        rt_log("debug: cannot read %s; no warp list", utoc);
        free(b);
        return;
    }
    uint32_t h[8];
    memcpy(h, b + 20, sizeof h);   // header size, entries, blocks, block entry size, methods, method name size, ...
    uint8_t flags = b[52 + 4 + 8 + 16];
    uint64_t o = (uint64_t)h[0] + (uint64_t)h[1] * 22 + (uint64_t)h[2] * h[3] + (uint64_t)h[4] * h[5];
    if (flags & 4) {   // signed: hash size, two hashes, one per block
        uint32_t hs = o + 4 <= size ? *(const uint32_t *)(b + o) : 0;
        o += 4 + (uint64_t)hs * 2 + (uint64_t)h[2] * 20;
    }
    if ((flags & 2) || !(flags & 8) || o + h[7] > size) {
        rt_log("debug: %s has no plain directory index (flags %#x); no warp list", utoc, flags);
        free(b);
        return;
    }
    Rd r = {b + o, b + o + h[7]};
    char mount[64];
    if (!rd_str(&r, mount, sizeof mount)) { free(b); return; }
    uint32_t nd = rd32(&r);
    const uint8_t *dirs = r.p;
    r.p += (uint64_t)nd * 16;
    uint32_t nf = rd32(&r);
    const uint8_t *files = r.p;
    r.p += (uint64_t)nf * 12;
    uint32_t ns = rd32(&r);
    const char **names = calloc(ns ? ns : 1, sizeof *names);
    char *pool = malloc(h[7]);
    size_t used = 0;
    for (uint32_t i = 0; names && pool && i < ns && r.p < r.end; i++) {
        if (!rd_str(&r, pool + used, h[7] - used)) break;
        names[i] = pool + used;
        used += strlen(pool + used) + 1;
    }
    if (r.p > r.end || !names || !pool) nd = 0;
    // Depth-first over the directories with an explicit stack of {dir, path length}
    struct { uint32_t d; int len; } stack[64];
    int sp = 0;
    char path[512];
    if (nd) stack[sp++] = (typeof(stack[0])){0, 0};
    while (sp) {
        uint32_t d = stack[--sp].d;
        int len = stack[sp].len;
        const uint32_t *e = (const uint32_t *)(dirs + (uint64_t)d * 16);   // name, first child, sibling, first file
        if (e[2] != 0xffffffffu && e[2] < nd && sp < 64) stack[sp++] = (typeof(stack[0])){e[2], len};
        if (e[0] != 0xffffffffu && e[0] < ns && names[e[0]])
            len += snprintf(path + len, sizeof path - (size_t)len, "%s/", names[e[0]]);
        if (len >= (int)sizeof path - 1) continue;
        for (uint32_t f = e[3]; f != 0xffffffffu && f < nf;) {
            const uint32_t *fe = (const uint32_t *)(files + (uint64_t)f * 12);
            if (fe[0] < ns && names[fe[0]]) {
                char full[640];
                snprintf(full, sizeof full, "%s%s%s", mount, path, names[fe[0]]);
                warp_add(full);
            }
            f = fe[1];
        }
        if (e[1] != 0xffffffffu && e[1] < nd && sp < 64) stack[sp++] = (typeof(stack[0])){e[1], len};
    }
    free(names);
    free(pool);
    free(b);
    rt_log("debug: %d warp destinations, %d areas, from %s", g_nwarp, g_nareas, utoc);
}

// ---- guest helpers, on the game thread inside the hook
static int readable(uint64_t a, uint64_t n) { return a && mem_guest_readable(a, n); }
static uint64_t rd64(uint64_t a) { return *(const uint64_t *)(uintptr_t)a; }

// Kept guest-visible for the calls: UTF-16 text, FVector, FRotator, an empty FString
static uint8_t *g_scratch;

// Unreal's UObject::IsA as the game inlines it: the class's struct base chain (+0x30, its depth at +0x38) holds the
// tested class's own chain entry at the tested class's depth.
static int is_a(uint64_t o, uint64_t cls) {
    if (!readable(o, 0x18) || !readable(cls, 0x40)) return 0;
    uint64_t c = rd64(o + 0x10);
    int32_t depth = *(const int32_t *)(uintptr_t)(cls + 0x38);
    if (!readable(c, 0x40) || depth < 0 || *(const int32_t *)(uintptr_t)(c + 0x38) < depth) return 0;
    uint64_t chain = rd64(c + 0x30);
    return readable(chain + (uint64_t)depth * 8, 8) && rd64(chain + (uint64_t)depth * 8) == cls + 0x30;
}

// The captain the player moves; 0 outside a level (title, loading).
static uint64_t pawn_of(uint64_t pc) {
    uint64_t pawn = 0;
    if (readable(pc + CAM_MGR_AT, 8) && readable(rd64(pc + CAM_MGR_AT) + VIEW_TARGET_AT, 8)) {
        uint64_t cam = rd64(rd64(pc + CAM_MGR_AT) + VIEW_TARGET_AT);
        if (is_a(cam, rd64(g_base + CAMERA_CLASS)) && readable(cam + OWNER_AT, 8)) pawn = rd64(cam + OWNER_AT);
    }
    if (!pawn && readable(pc + PAWN_AT, 8)) pawn = rd64(pc + PAWN_AT);   // a level where the game possesses one
    if (!readable(pawn + ROOT_AT, 8)) return 0;
    uint64_t root = rd64(pawn + ROOT_AT);
    return readable(root, WORLD_POS_AT + 12) && readable(rd64(pawn), TELEPORT_VT + 8) ? pawn : 0;
}

static int teleport(Cpu *c, uint64_t pawn, const float pos[3], const float rot[3]) {
    float *v = (float *)(void *)g_scratch;
    memcpy(v, pos, 12);
    memcpy(v + 4, rot, 12);
    uint64_t fn = rd64(rd64(pawn) + TELEPORT_VT);
    uint64_t ok = rt_call(c, fn, 5, pawn, (uint64_t)(uintptr_t)v, (uint64_t)(uintptr_t)(v + 4), (uint64_t)0,
                          (uint64_t)1);
    return (int)(ok & 1);
}

static void do_pos(Cpu *c, uint64_t pc, int req) {
    int slot = req - REQ_WARP;
    uint64_t pawn = pawn_of(pc);
    if (!pawn) {
        st(&g_status[slot], ST_NO_PLAYER);
        rt_log("debug: teleport: no player pawn");
        return;
    }
    uint64_t root = rd64(pawn + ROOT_AT);
    float pos[3], rot[3];
    memcpy(pos, (const void *)(uintptr_t)(root + WORLD_POS_AT), 12);
    memcpy(rot, (const void *)(uintptr_t)(root + REL_ROT_AT), 12);
    if (req == REQ_SAVE) {
        memcpy(g_pos, pos, 12);
        memcpy(g_rot, rot, 12);
        st(&g_saved, 1);
        st(&g_status[slot], ST_DONE);
        rt_log("debug: position saved: %.1f %.1f %.1f (pawn %#llx)", pos[0], pos[1], pos[2], (unsigned long long)pawn);
        return;
    }
    if (req == REQ_RETURN) {
        if (!ld(&g_saved)) {
            st(&g_status[slot], ST_NOTHING_SAVED);
            return;
        }
        memcpy(pos, g_pos, 12);
        memcpy(rot, g_rot, 12);
    } else if (req == REQ_TO) {
        memcpy(pos, g_to, 12);
    } else {
        pos[2] += MOVE_UP;
    }
    float was[3];
    memcpy(was, (const void *)(uintptr_t)(root + WORLD_POS_AT), 12);
    int ok = teleport(c, pawn, pos, rot);
    float *now = (float *)(uintptr_t)(root + WORLD_POS_AT);
    st(&g_status[slot], ok ? ST_DONE : ST_FAILED);
    rt_log("debug: %s from %.1f %.1f %.1f to %.1f %.1f %.1f: %s, now at %.1f %.1f %.1f",
           req == REQ_UP ? "move up" : req == REQ_TO ? "move" : "return", was[0], was[1], was[2], pos[0], pos[1], pos[2],
           ok ? "done" : "refused", now[0], now[1], now[2]);
}

// ---- Warp through the game's own move
// The game's flow is a tree of sequence objects (vtable slot 5 the update, the state at +0xd4, the current child at
// +0x60, a pending one at +0xb0; main+0x1b7b820 ticks a node, its child, and installs a pending child). The root's
// update (main+0x1e90d60) is reached indirectly, so its wrapper keeps the root; the deepest node under it is the
// sequence playing now.
// A move is main+0x1e99a40(sequence, FName "PortalMove" from main+0x93c66d8, params): it makes a PortalMove sequence
// (vtable main+0x8a328a0) the child of the given one, with a copy of params. The game's callers (the area flow at
// main+0x1f69f60 and main+0x1f6a5bc) build a 0xf8-byte params block, fill the request at +0x10 from a
// UPortalTriggerComponent with main+0x1ef5220, and pass it. Warp does the same with a portal of the current world:
// find_portal picks, and writes the destination over the request (+0x2c ToLevelName, +0x34 ToSubLevelName,
// +0x3c ToPortalNumber, +0x40 ToBaseCampId).
#define ROOT_SEQ_UPDATE 0x1e90d60u
#define SEQ_CHILD 0x60u
#define SEQ_PENDING 0xb0u
#define MOVE_SUBMIT 0x1e99a40u
#define MOVE_FROM_PORTAL 0x1ef5220u
#define PORTAL_MOVE_NAME 0x93c66d8u   // FName "PortalMove", set by the game at start
#define PORTAL_TO_LEVEL 0x248u         // UPortalTriggerComponent::ToLevelName
#define NAME_POOL 0x98bd640u           // FNamePool: entry blocks at +0x28
#define OBJ_CHUNKS 0x98d75f0u          // GUObjectArray: chunks of 64K items of 0x18 bytes, object pointer first
#define OBJ_COUNT 0x98d7604u
#define PARAMS_SIZE 0xf8u
static GuestFn root_original;
static volatile uint64_t g_root_seq;

static void root_seq_update(Cpu *c) {
    __atomic_store_n(&g_root_seq, c->x[0], __ATOMIC_RELAXED);
    __attribute__((musttail)) return root_original(c);
}

// An FName's plain text (FNamePool entry: a 16-bit header, length << 6, bit 0 wide; then the characters)
static const char *fname_str(uint32_t idx, char *buf, size_t cap) {
    uint64_t blk = rd64(g_base + NAME_POOL + 0x28 + (uint64_t)(idx >> 16) * 8);
    if (!readable(blk, 2)) return snprintf(buf, cap, "?"), buf;
    const uint8_t *e = (const uint8_t *)(uintptr_t)(blk + (uint64_t)(idx & 0xffff) * 2);
    int h = e[0] | e[1] << 8, len = h >> 6;
    if ((h & 1) || len >= (int)cap) return snprintf(buf, cap, "?"), buf;
    snprintf(buf, cap, "%.*s", len, (const char *)e + 2);
    return buf;
}

// A UPortalTriggerComponent of the current world to fill the request from: one that leads nowhere (ToLevelName None,
// the placeholders the level generator places) when there is one, else the first. A real entrance carries its own
// set-up into the move: warping through Cave006's entrance this way ended in a crash in the parent sequence's update
// (main+0x1f209b0, the game singleton gone), while a placeholder with the destination written over it landed in the
// cave.
static uint64_t find_portal(void) {
    uint64_t want = 0;
    uint32_t total = *(const uint32_t *)(uintptr_t)(g_base + OBJ_COUNT);
    uint64_t chunks = rd64(g_base + OBJ_CHUNKS), any = 0;
    for (uint32_t i = 0; i < total; i++) {
        uint64_t chunk = rd64(chunks + (uint64_t)(i >> 16) * 8);
        if (!chunk) continue;
        uint64_t o = rd64(chunk + (uint64_t)(i & 0xffff) * 0x18);
        if (!readable(o, PORTAL_TO_LEVEL + 0x98) || !readable(rd64(o + 0x10), 0x20)) continue;
        char n[64];
        if (strcmp(fname_str(*(const uint32_t *)(uintptr_t)(rd64(o + 0x10) + 0x18), n, sizeof n), "PortalTriggerComponent"))
            continue;
        if (!strncmp(fname_str(*(const uint32_t *)(uintptr_t)(o + 0x18), n, sizeof n), "Default__", 9)) continue;
        if (rd64(o + PORTAL_TO_LEVEL) == want) return o;
        if (!any) any = o;
    }
    return any;
}

// The sequence playing now: the deepest node under the root. 0 when none is known or one is still pending.
static uint64_t current_sequence(void) {
    uint64_t s = __atomic_load_n(&g_root_seq, __ATOMIC_RELAXED);
    for (int d = 0; d < 16 && readable(s, 0xe0); d++) {
        uint64_t child = rd64(s + SEQ_CHILD);
        if (!readable(child, 0xe0)) return rd64(s + SEQ_PENDING) ? 0 : s;
        s = child;
    }
    return 0;
}

// The game's own callers park the issuing sequence after main+0x1e99a40 in a waiting state of their class (the area
// flow writes 3 or 0xa to +0xd4, the character edit sequence 0xa, ReturnLevel). Warp issues from whatever sequence is
// playing, whose states it does not know; left running, its update went on while the move tore the level down and
// read the game singleton after it was gone (main+0x1f209b0, the opening sequence: a crash reading 0x4c0). So Warp
// reroutes that class's update (vtable slot 5, called indirectly by main+0x1b7b820) to park_update, which skips it for
// the one object Warp issued from while its child or pending child is the PortalMove sequence. The move rebuilds the
// sequence tree for the new level, so the parked object is not resumed; any other object runs as before.
#define SEQ_UPDATE_VT 0x28u
#define PORTAL_MOVE_VT 0x8a328a0u      // the PortalMove sequence's vtable
#define PARK_MAX 32
static uint64_t park_addr[PARK_MAX];
static GuestFn park_orig[PARK_MAX];
static int park_n;
static volatile uint64_t g_parked;

static int is_portal_move(uint64_t s) { return readable(s, 8) && rd64(s) == g_base + PORTAL_MOVE_VT; }

static void park_update(Cpu *c) {
    int i = 0;
    while (i < park_n && park_addr[i] != c->pc) i++;
    if (i == park_n) rt_fatal("debug: park_update entered for %#llx", (unsigned long long)c->pc);
    uint64_t s = c->x[0];
    if (s && s == __atomic_load_n(&g_parked, __ATOMIC_RELAXED)) {
        if (is_portal_move(rd64(s + SEQ_CHILD)) || is_portal_move(rd64(s + SEQ_PENDING))) {
            ret_x(c, 0);   // as the update's idle states return
            return;
        }
        __atomic_store_n(&g_parked, 0, __ATOMIC_RELAXED);
        rt_log("debug: warp: the parked sequence runs again");
    }
    __attribute__((musttail)) return park_orig[i](c);
}

static int park(uint64_t seq) {
    uint64_t a = rd64(rd64(seq) + SEQ_UPDATE_VT);
    for (int i = 0; i < park_n; i++)
        if (park_addr[i] == a) return __atomic_store_n(&g_parked, seq, __ATOMIC_RELAXED), 1;
    GuestFn o = rt_dispatch_lookup(a);
    if (park_n == PARK_MAX || !o || !rt_dispatch_reroute(a, park_update)) return 0;
    park_addr[park_n] = a;
    park_orig[park_n++] = o;
    __atomic_store_n(&g_parked, seq, __ATOMIC_RELAXED);
    return 1;
}

// 1 when the game's move was asked for
static int game_move(Cpu *c, uint64_t name) {
    uint64_t seq = current_sequence(), portal = find_portal();
    if (seq && is_portal_move(seq)) {
        rt_log("debug: warp: a move is still running; not asked again");
        return 1;
    }
    if (seq && !park(seq)) {
        rt_log("debug: warp: cannot park the sequence's update at main+%#llx; falling back to OpenLevel",
               (unsigned long long)(rd64(rd64(seq) + SEQ_UPDATE_VT) - g_base));
        return 0;
    }
    if (!seq || !portal) {
        __atomic_store_n(&g_parked, 0, __ATOMIC_RELAXED);
        rt_log("debug: warp: no %s; falling back to OpenLevel", seq ? "portal in this world" : "sequence to move from");
        return 0;
    }
    // The params block as main+0x1f69f60 builds it before main+0x1ef5220
    uint8_t *p = g_scratch + 512;
    memset(p, 0, PARAMS_SIZE);
    static const uint8_t c58[16] = {0xff, 0xff, 0xff, 0xff}, cc0[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff};
    uint64_t v;
    *(uint32_t *)(void *)p = 4;
    *(uint16_t *)(void *)(p + 4) = 1;
    p[0x20] = 4;
    v = 0xffffffffull; memcpy(p + 0x18, &v, 8);
    v = 0xffffffff00000000ull; memcpy(p + 0x34, &v, 8);
    v = ~0ull; memcpy(p + 0x4c, &v, 8);
    memcpy(p + 0x58, c58, 16);
    *(uint16_t *)(void *)(p + 0x68) = 0xc;
    v = 0xffffffffull; memcpy(p + 0x70, &v, 8); memcpy(p + 0xa0, &v, 8);
    memcpy(p + 0xc0, cc0, 16);
    memcpy(p + 8, &portal, 8);
    rt_call(c, g_base + MOVE_FROM_PORTAL, 2, (uint64_t)(uintptr_t)(p + 0x10), portal);
    uint8_t *req = p + 0x10;
    char from[64], to[64];
    uint64_t had;
    memcpy(&had, req + 0x2c, 8);
    fname_str((uint32_t)had, to, sizeof to);
    fname_str(*(const uint32_t *)(uintptr_t)(portal + 0x18), from, sizeof from);
    {   // point it at the map asked for, at its first entrance, no base camp
        uint64_t none = 0;
        int32_t first = 0, camp = -1;
        memcpy(req + 0x2c, &name, 8);
        memcpy(req + 0x34, &none, 8);
        memcpy(req + 0x3c, &first, 4);
        memcpy(req + 0x40, &camp, 4);
    }
    char dest[64];
    rt_log("debug: warp: game move to %s from portal %s (it led to %s), sequence vt main+%#llx",
           fname_str((uint32_t)name, dest, sizeof dest), from, to, (unsigned long long)(rd64(seq) - g_base));
    rt_call(c, g_base + MOVE_SUBMIT, 3, seq, rd64(g_base + PORTAL_MOVE_NAME), (uint64_t)(uintptr_t)p);
    return 1;
}

// Test hook "portals": every portal of the world and where it leads, and the sequence playing now
static void log_portals(void) {
    uint32_t total = *(const uint32_t *)(uintptr_t)(g_base + OBJ_COUNT);
    uint64_t chunks = rd64(g_base + OBJ_CHUNKS), seq = current_sequence();
    int n = 0;
    for (uint32_t i = 0; i < total; i++) {
        uint64_t chunk = rd64(chunks + (uint64_t)(i >> 16) * 8);
        if (!chunk) continue;
        uint64_t o = rd64(chunk + (uint64_t)(i & 0xffff) * 0x18);
        if (!readable(o, PORTAL_TO_LEVEL + 0x98) || !readable(rd64(o + 0x10), 0x20)) continue;
        char cn[64], on[64], to[64], sub[64];
        if (strcmp(fname_str(*(const uint32_t *)(uintptr_t)(rd64(o + 0x10) + 0x18), cn, sizeof cn), "PortalTriggerComponent") ||
            !strncmp(fname_str(*(const uint32_t *)(uintptr_t)(o + 0x18), on, sizeof on), "Default__", 9))
            continue;
        rt_log("debug: portal %s type %u number %d -> %s / %s portal %d camp %d", on, *(const uint8_t *)(uintptr_t)(o + 0x241),
               *(const int32_t *)(uintptr_t)(o + 0x244), fname_str(*(const uint32_t *)(uintptr_t)(o + 0x248), to, sizeof to),
               fname_str(*(const uint32_t *)(uintptr_t)(o + 0x250), sub, sizeof sub), *(const int32_t *)(uintptr_t)(o + 0x258),
               *(const int32_t *)(uintptr_t)(o + 0x2d8));
        n++;
    }
    rt_log("debug: %d portal(s); sequence playing: %s main+%#llx", n, seq ? "vtable" : "none",
           seq ? (unsigned long long)(rd64(seq) - g_base) : 0ull);
}

// Test hook "actors": the class and place of every actor of the world but the engine's own and the plain scenery, to find
// a creature for "to". Most creatures only come into the world, or start to run, when the captain gets near.
#define STRUCT_SUPER 0x40u             // UStruct::SuperStruct
static int is_actor(uint64_t cls) {   // remembers the classes it has seen: a check of memory is a call to the OS
    static struct { uint64_t cls; int actor; } seen[4096];
    unsigned h = (unsigned)(cls >> 4) * 2654435761u >> 20;
    if (seen[h].cls == cls) return seen[h].actor;
    char n[64];
    int actor = 0;
    for (uint64_t k = cls; !actor && readable(k, STRUCT_SUPER + 8); k = rd64(k + STRUCT_SUPER))
        actor = !strcmp(fname_str(*(const uint32_t *)(uintptr_t)(k + 0x18), n, sizeof n), "Actor");
    seen[h].cls = cls, seen[h].actor = actor;
    return actor;
}

// The next actor in the object array from *i on, 0 at its end: its class, its name and its place.
static int next_actor(uint32_t *i, char cn[64], char on[64], float p[3]) {
    uint32_t total = *(const uint32_t *)(uintptr_t)(g_base + OBJ_COUNT);
    uint64_t chunks = rd64(g_base + OBJ_CHUNKS);
    while (*i < total) {
        uint32_t k = (*i)++;
        uint64_t chunk = rd64(chunks + (uint64_t)(k >> 16) * 8);
        if (!chunk) continue;
        uint64_t o = rd64(chunk + (uint64_t)(k & 0xffff) * 0x18);
        if (!o || !is_actor(rd64(o + 0x10))) continue;   // an object in the array is there, as for the game's own walks
        uint64_t root = rd64(o + ROOT_AT);
        if (!readable(root, WORLD_POS_AT + 12)) continue;
        fname_str(*(const uint32_t *)(uintptr_t)(rd64(o + 0x10) + 0x18), cn, 64);
        fname_str(*(const uint32_t *)(uintptr_t)(o + 0x18), on, 64);
        if (!strncmp(on, "Default__", 9) || !strncmp(cn, "StaticMesh", 10)) continue;
        memcpy(p, (const void *)(uintptr_t)(root + WORLD_POS_AT), 12);
        return 1;
    }
    return 0;
}

static void log_actors(void) {
    uint32_t i = 0;
    int n = 0;
    char cn[64], on[64];
    float p[3];
    for (; next_actor(&i, cn, on, p); n++) rt_log("debug: actor %s %s %.0f:%.0f:%.0f", cn, on, p[0], p[1], p[2]);
    rt_log("debug: %d actor(s)", n);
}

// Test hook "near=<class>": beside the actor of that class that is nearest to the captain, on the captain's side of it.
#define NEAR_DIST 150.0f
#define PARKED_Z -9000.0f              // the game keeps spare actors far below the world
static void do_near(Cpu *c, uint64_t pc) {
    uint64_t pawn = pawn_of(pc);
    uint32_t i = 0;
    char cn[64], on[64];
    float me[3], p[3], best = 0;
    int found = 0;
    if (pawn) memcpy(me, (const void *)(uintptr_t)(rd64(pawn + ROOT_AT) + WORLD_POS_AT), 12);
    while (pawn && next_actor(&i, cn, on, p)) {
        float dx = me[0] - p[0], dy = me[1] - p[1], d = dx * dx + dy * dy;
        if (strcmp(cn, g_near) || p[2] < PARKED_Z || (found && d >= best)) continue;
        float s = d > 1 ? NEAR_DIST / sqrtf(d) : 0;
        g_to[0] = p[0] + dx * s, g_to[1] = p[1] + dy * s, g_to[2] = p[2] + 30;
        best = d, found = 1;
    }
    if (found) do_pos(c, pc, REQ_TO);
    else rt_log("debug: near: no %s", pawn ? g_near : "player pawn");
}

static void do_warp(Cpu *c, uint64_t pc, int i) {
    if (i < 0 || i >= g_nwarp) return;
    const char *path = g_warp[i].path;
    uint16_t *t = (uint16_t *)(void *)(g_scratch + 64);
    size_t n = strlen(path);
    for (size_t k = 0; k <= n; k++) t[k] = (uint8_t)path[k];
    uint64_t name = rt_call(c, g_base + FNAME_CTOR, 3, (uint64_t)(uintptr_t)t, (uint64_t)n, (uint64_t)1);
    // The game's own move names a cave or battle floor without the map's _P (portals lead to "Cave006_F00"), an area
    // as its map (main+0x1cac3a0 makes "Area%03d_P"); OpenLevel takes the full path
    const char *shortname = strrchr(path, '/') + 1;
    n = strlen(shortname);
    if (strncmp(shortname, "Area", 4) && n > 2 && !strcmp(shortname + n - 2, "_P")) n -= 2;
    for (size_t k = 0; k < n; k++) t[k] = (uint8_t)shortname[k];
    t[n] = 0;
    uint64_t level = rt_call(c, g_base + FNAME_CTOR, 3, (uint64_t)(uintptr_t)t, (uint64_t)n, (uint64_t)1);
    if (game_move(c, level)) {
        st(&g_status[0], ST_DONE);
        return;
    }
    memset(g_scratch + 32, 0, 16);   // FString Options: no data, 0, 0
    rt_log("debug: warp to %s (%s) through UGameplayStatics::OpenLevel", g_warp[i].label, path);
    rt_call(c, g_base + OPEN_LEVEL, 4, pc, name, (uint64_t)1, (uint64_t)(uintptr_t)(g_scratch + 32));
    st(&g_status[0], ST_DONE);
}

// ---- Unlock
#define UNLOCK_MAX 16
static struct { uint64_t at; uint8_t old; } g_changed[UNLOCK_MAX];
static int g_nchanged;
static uint64_t g_changed_save;   // the player save g_changed belongs to
static int g_unlock_applied;

// The base camp records of the loaded player save and their count; 0 when no save is loaded.
static uint64_t camps(int32_t *count) {
    uint64_t root = g_base + SAVE_ROOT;
    if (!readable(rd64(root), SAVE_AT + 8)) return 0;
    uint64_t save = rd64(rd64(root) + SAVE_AT);
    if (!readable(save + CAMPS_AT, 16)) return 0;
    uint64_t arr = rd64(save + CAMPS_AT);
    int32_t n = *(const int32_t *)(uintptr_t)(save + CAMPS_AT + 8);
    if (n < 12 || n > 64 || !readable(arr, (uint64_t)n * CAMP_SIZE)) return 0;
    *count = n;
    return arr;
}

static uint64_t current_save(void) {
    uint64_t root = g_base + SAVE_ROOT;
    return readable(rd64(root), SAVE_AT + 8) ? rd64(rd64(root) + SAVE_AT) : 0;
}

static void unlock_update(void) {
    int on = ld(&g_unlock);
    uint64_t save = current_save();
    if (save != g_changed_save) {   // another save was loaded: the old bytes belong to the one that is gone
        if (g_nchanged) rt_log("debug: unlock: the save changed; %d area(s) of the old one left as they were", g_nchanged);
        g_nchanged = 0;
        g_changed_save = save;
        g_unlock_applied = 0;
    }
    if (on && !g_unlock_applied) {
        int32_t n;
        uint64_t arr = camps(&n);
        if (!arr) return;   // no save loaded yet: try again next frame
        for (int i = 0; i < g_nareas && g_nchanged < UNLOCK_MAX; i++) {
            if (g_area_id[i] >= n) continue;
            uint8_t *s = (uint8_t *)(uintptr_t)(arr + (uint64_t)g_area_id[i] * CAMP_SIZE);
            if (*s == CAMP_ACTIVE) continue;
            g_changed[g_nchanged].at = (uint64_t)(uintptr_t)s;
            g_changed[g_nchanged++].old = *s;
            rt_log("debug: unlock: area %d base camp 0 state %u -> %d", g_area_id[i], *s, CAMP_ACTIVE);
            *s = CAMP_ACTIVE;
        }
        g_unlock_applied = 1;
        rt_log("debug: unlock on: %d area(s) changed in the loaded save", g_nchanged);
    } else if (!on && g_unlock_applied) {
        int back = 0;
        for (int i = 0; i < g_nchanged; i++) {
            uint8_t *s = (uint8_t *)(uintptr_t)g_changed[i].at;
            if (*s == CAMP_ACTIVE) *s = g_changed[i].old, back++;   // the game's own change since then stays
        }
        rt_log("debug: unlock off: %d area(s) put back", back);
        g_nchanged = 0;
        g_unlock_applied = 0;
    }
}

// ---- test hook
// PLUCKOMP_DEBUG_TEST=<present>:<action>,...: the actions the menu's rows request, at those presents, for headless
// checks. Actions: save, return, up, unlock, unlock0, warp=<label> (as the Warp row shows it), portals, actors (both
// list to the log), to=<x>:<y>:<z>, which moves the captain there, and near=<class>, beside such an actor. <level>+<present> counts from the start of a level
// as an input script does (measure.c measure_age, with PLUCKOMP_MEASURE): a level takes a varying number of presents to
// load. It only acts while settings.ini has turned the Debug tab on (debug_install installs nothing otherwise).
#define TEST_MAX 16
static struct { uint64_t at; int level; char what[48]; } g_test[TEST_MAX];
static int g_ntest, g_test_next;

static void test_parse(void) {
    const char *e = cfg_get("PLUCKOMP_DEBUG_TEST");
    while (e && *e && g_ntest < TEST_MAX) {
        char *colon;
        uint64_t at = strtoull(e, &colon, 10);
        g_test[g_ntest].level = 0;
        if (*colon == '+') g_test[g_ntest].level = (int)at, at = strtoull(colon + 1, &colon, 10);
        if (*colon != ':') break;
        size_t n = strcspn(colon + 1, ",");
        g_test[g_ntest].at = at;
        snprintf(g_test[g_ntest++].what, sizeof g_test[0].what, "%.*s", (int)n, colon + 1);
        e = colon + 1 + n + (colon[1 + n] == ',');
    }
    if (g_ntest) rt_log("debug: test hook: %d action(s)", g_ntest);
}

static void test_frame(void) {
    if (g_test_next >= g_ntest) return;
    int level = g_test[g_test_next].level;
    if ((level ? measure_age(level) : rt_presents()) < g_test[g_test_next].at) return;
    const char *w = g_test[g_test_next++].what;
    rt_log("debug: test hook: %s at present %llu", w, (unsigned long long)rt_presents());
    if (!strcmp(w, "save")) debug_pos(DEBUG_POS_SAVE);
    else if (!strcmp(w, "return")) debug_pos(DEBUG_POS_RETURN);
    else if (!strcmp(w, "up")) debug_pos(DEBUG_POS_UP);
    else if (!strcmp(w, "unlock")) debug_set_unlock(1);
    else if (!strcmp(w, "unlock0")) debug_set_unlock(0);
    else if (!strcmp(w, "portals")) request(REQ_PORTALS, 0);
    else if (!strcmp(w, "actors")) request(REQ_ACTORS, 0);
    else if (sscanf(w, "to=%f:%f:%f", &g_to[0], &g_to[1], &g_to[2]) == 3) request(REQ_TO, 0);
    else if (sscanf(w, "near=%47s", g_near) == 1) request(REQ_NEAR, 0);
    else if (!strncmp(w, "warp=", 5)) {
        for (int i = 0; i < g_nwarp; i++)
            if (!strcmp(g_warp[i].label, w + 5)) debug_warp(i);
    }
}

// ---- the hook
static void pc_tick(Cpu *c) {
    static uint32_t frame;
    if (g_test_next < g_ntest) test_frame();
    int req = ld(&g_req);
    // Unlock also looks again every 30 frames while on: a save loaded since then gets it too
    if (req || ld(&g_unlock) != g_unlock_applied || (ld(&g_unlock) && ++frame % 30 == 0)) {
        // The guest calls clobber the argument registers the game's function is about to read
        uint64_t x[9];
        __uint128_t v[8];
        memcpy(x, c->x, sizeof x);
        memcpy(v, c->v, sizeof v);
        uint64_t pc = c->x[0];
        if (req && __atomic_compare_exchange_n(&g_req, &req, REQ_NONE, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            if (req == REQ_WARP) do_warp(c, pc, ld(&g_req_arg));
            else if (req == REQ_PORTALS) log_portals();
            else if (req == REQ_ACTORS) log_actors();
            else if (req == REQ_NEAR) do_near(c, pc);
            else do_pos(c, pc, req);
        }
        unlock_update();
        memcpy(c->x, x, sizeof x);
        memcpy(c->v, v, sizeof v);
    }
    __attribute__((musttail)) return tick_original(c);
}

void debug_install(void) {
    if (!debug_menu_on()) return;
    rt_log("debug: menu enabled by settings.ini");
    const RtLoaded *m = ldr_module(0);
    static const char want1[] = "Area%03d_P", want2[] = "MyPlayerController";
    int ok = !strcmp(m->name, "main") && CHECK1 + 64 < m->size && CHECK2 + 64 < m->size;
    for (size_t i = 0; ok && i < sizeof want1; i++) ok = ((const uint16_t *)(uintptr_t)(m->base + CHECK1))[i] == (uint8_t)want1[i];
    for (size_t i = 0; ok && i < sizeof want2; i++) ok = ((const uint16_t *)(uintptr_t)(m->base + CHECK2))[i] == (uint8_t)want2[i];
    if (!ok) {
        rt_log("debug: not the v2.0.0 main; the DEBUG tab's actions are off");
        return;
    }
    g_base = m->base;
    char utoc[PLAT_PATH_MAX];
    snprintf(utoc, sizeof utoc, "%s/Carrot4/Content/Paks/Carrot4-Switch.utoc", rt_config()->romfs);
    warp_scan(utoc);
    g_scratch = mem_kernel_alloc(1024, 16);
    uint64_t a = g_base + PC_TICK;
    tick_original = rt_dispatch_lookup(a);
    if (!g_scratch || !tick_original || !rt_dispatch_reroute(a, pc_tick)) {
        rt_log("debug: cannot reroute the player controller tick at main+%#x; the DEBUG tab's actions are off", PC_TICK);
        return;
    }
    g_hooked = 1;
    root_original = rt_dispatch_lookup(g_base + ROOT_SEQ_UPDATE);
    if (!root_original || !rt_dispatch_reroute(g_base + ROOT_SEQ_UPDATE, root_seq_update))
        rt_log("debug: cannot reroute the root sequence update at main+%#x; Warp uses OpenLevel only", ROOT_SEQ_UPDATE);
    test_parse();
    rt_log("debug: player controller tick at main+%#x rerouted", PC_TICK);
}

// ---- the window thread
int debug_unlock(void) { return ld(&g_unlock); }

void debug_set_unlock(int on) {
    if (on == ld(&g_unlock)) return;
    rt_log("debug: unlock %s requested", on ? "on" : "off");
    st(&g_unlock, on);
}

int debug_warp_count(void) { return g_nwarp; }
const char *debug_warp_label(int i) { return i >= 0 && i < g_nwarp ? g_warp[i].label : ""; }
void debug_warp(int i) {
    if (i >= 0 && i < g_nwarp) request(REQ_WARP, i);
}
void debug_pos(int action) { request(action == DEBUG_POS_SAVE ? REQ_SAVE : action == DEBUG_POS_RETURN ? REQ_RETURN : REQ_UP, 0); }

static const char *status_text(int s) {
    switch (s) {
    case ST_QUEUED: return "WAIT";
    case ST_DONE: return "DONE";
    case ST_NO_PLAYER: return "NO PLAYER";
    case ST_NOTHING_SAVED: return "NOTHING SAVED";
    case ST_FAILED: return "REFUSED";
    case ST_OFF: return "NOT THIS BUILD";
    }
    return NULL;
}

const char *debug_pos_text(int action, char *buf, size_t cap) {
    int slot = (action == DEBUG_POS_SAVE ? REQ_SAVE : action == DEBUG_POS_RETURN ? REQ_RETURN : REQ_UP) - REQ_WARP;
    int s = ld(&g_status[slot]);
    if (action == DEBUG_POS_SAVE && ld(&g_saved) && s != ST_NO_PLAYER && s != ST_OFF) {
        snprintf(buf, cap, "%.0f %.0f %.0f", g_pos[0], g_pos[1], g_pos[2]);
        return buf;
    }
    const char *t = status_text(s);
    if (t) return t;
    if (action == DEBUG_POS_RETURN) return ld(&g_saved) ? "GO" : "NOTHING SAVED";
    if (action == DEBUG_POS_UP) {
        snprintf(buf, cap, "+%.0f", MOVE_UP);
        return buf;
    }
    return "NOT SAVED";
}

const char *debug_warp_text(int i, char *buf, size_t cap) {
    if (!g_nwarp) return g_hooked ? "NO MAPS FOUND" : "NOT THIS BUILD";
    int s = ld(&g_status[0]);
    snprintf(buf, cap, "%s%s", debug_warp_label(i), s == ST_QUEUED ? " (WAIT)" : "");
    return buf;
}
