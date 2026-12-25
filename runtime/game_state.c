// Pikmin 4's boot sequence in the log: "game: boot sequence <State>" whenever its state changes, so a run shows how far
// the game got (the title screen is OnMenuTitle / MenuTitle, leaving it is Finish).
//
// The sequence's update (main+0x1f58780 in v2.0.1) takes the sequence object in x0 and keeps its state, an index into
// the state names, as a u32 at +0xd4 (it writes 0xa FirstBootDone, 0x1a OnMenuTitle, ...). The names are the game's
// own: main's rodata holds them as one string, "OnStart, OnFirstBoot, ..., MenuTitle, Finish", which the update turns
// into a name table on its first call (29 names). The update is only reached through indirect calls, so its dispatch
// slot is pointed at a host wrapper that logs the state on entry and runs the lifted function.
//
// The offsets are v2.0.1's; for another build the names string is not where it is looked for and nothing is installed.
#include <string.h>

#include "debug.h"
#include "dispatch.h"
#include "host.h"

#define SEQ_UPDATE 0x1f58780u    // main offset of the boot sequence update
#define SEQ_STATE 0xd4u          // its state in the sequence object
#define SEQ_NAMES 0x7fb34afu     // main offset of the state names string
#define SEQ_COUNT 29
#define SEQ_FIRST "OnStart, OnFirstBoot, "

static GuestFn seq_original;
static const char *seq_name[SEQ_COUNT];
static int seq_len[SEQ_COUNT];
static volatile int64_t seq_logged = -1;

static void seq_update(Cpu *c) {
    uint32_t s = *(const uint32_t *)(uintptr_t)(c->x[0] + SEQ_STATE);
    if ((int64_t)s != __atomic_exchange_n(&seq_logged, (int64_t)s, __ATOMIC_RELAXED)) {
        if (s < SEQ_COUNT)
            rt_log("game: boot sequence %.*s (%u) at present %llu", seq_len[s], seq_name[s], s,
                   (unsigned long long)rt_presents());
        else rt_log("game: boot sequence state %u at present %llu", s, (unsigned long long)rt_presents());
    }
    __attribute__((musttail)) return seq_original(c);
}

void game_state_install(void) {
    debug_install();   // the PC Settings page's Debug tab: nothing unless settings.ini turns it on
    game_settings_install();   // game_settings.c: the PC Settings button in the game's Options screens
    const RtLoaded *m = ldr_module(0);
    if (strcmp(m->name, "main") || SEQ_NAMES + 512 > m->size) return;
    const char *p = (const char *)(uintptr_t)(m->base + SEQ_NAMES);
    if (strncmp(p, SEQ_FIRST, strlen(SEQ_FIRST))) {
        rt_log("game: not the v2.0.1 main; no boot sequence log");
        return;
    }
    for (int i = 0; i < SEQ_COUNT; i++) {
        size_t n = strcspn(p, ",");
        seq_name[i] = p;
        seq_len[i] = (int)n;
        if (!p[n] && i + 1 < SEQ_COUNT) return;   // fewer names than the update knows: not the build looked for
        p += n + (p[n] ? 2 : 0);
    }
    uint64_t a = m->base + SEQ_UPDATE;
    seq_original = rt_dispatch_lookup(a);
    if (!seq_original || !rt_dispatch_reroute(a, seq_update)) {
        rt_log("game: cannot reroute the boot sequence update at main+%#x; no boot sequence log", SEQ_UPDATE);
        return;
    }
}
