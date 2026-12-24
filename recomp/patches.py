"""Instructions of the game that the generator lifts as other C: fixes for game code that the runtime cannot reach.

rt_dispatch_reroute (runtime/dispatch.c) only catches indirect calls, so a fix inside a function the game calls with
`bl` has to change the lifted code itself. Each patch names a module, the instruction's offset in it, the word the
generator expects there, and the C to emit instead (written with recomp/lifter.py set_reg and the V register macros
of runtime/simd.h, like the lifter's own output). A word that differs (another build of the game) is lifted as it
is, so a patch only applies to the build it was written for.

This file is not part of recomp/gen.py generator_key: the patches inside a chunk's functions go into that chunk's
key (chunk_patches), so a change here lifts only the chunks it touches.

Frame step (Pikmin 4 v2.0.0, issue 9): the game is written for a fixed 30 fps (runtime/frame_rate.c), and some of
its movement code takes 1/30 s (the float at main+0x7f8c1bc, or built with movz/movk) for the length of a frame. Each
of these loads takes runtime/frame_rate.c rt_frame_step_bits instead: the frame's delta above 30 fps, exactly 1/30
at it, so the 30 fps game is unchanged.

- main+0x1a60f50, a virtual of the Pikmin's movement that gets the frame's delta: a stuck check. It compares how far
  the Pikmin got along its path this frame with 0.66 * speed * 1/30; below that its stuck time (+0x610 of the
  movement component) goes up by 1/30, above it down by 1/60 (the float at main+0x7f8bc5c). At 60 fps a Pikmin
  walking freely covers speed / 60, always under the threshold, so every walking Pikmin counted as stuck and the
  Pikmin fell behind the captain. The threshold and the step take the frame's step, the 1/60 half of it.
- main+0x1a5fac0, called from it: a second stuck time that goes up by 1/30 per frame while the Pikmin moves less
  than 0.1 * speed * 1/30.
- main+0xd9e760, called from the Pikmin's AI (main+0x136e500 and others): puts a Pikmin's move target at most
  speed * 1/30 along the way, one frame of travel.

The jump onto Oatchi (issue 26) is a state of the Pikmin and the captain (vtable main+0x89c1c18) that adds its own
gravity: its enter and each of its updates call main+0x16d5020, which only this state uses. The launch comes from a
solver that works in seconds (main+0x177f870), so at 60 fps, with the gravity of two 30 fps frames in the time of one,
the jump was half as high and a third as long. Onto a standing Oatchi it still ended on his back, where the state puts
the jumper in one frame from wherever it is; onto a running one it often fell short and had to be tried again.
- main+0x16d5134 loads -980 / 30, one frame of gravity: it takes -980 * the frame's step, at most 1/30 s as in PhysX
  (runtime/frame_rate.c rt_physics_step_bits).
- main+0x16d50d8 loads 30, which makes a speed of the way Oatchi went in the last frame, for the jump to follow: it
  takes 1 / that frame's step (runtime/frame_rate.c rt_frame_rate_bits).
The winged Pikmin's version of the state (main+0x16d6d50) does both with the frame's delta already.

Frame counters: many waits of the game are a number of updates or physics frames, 30 a second as it was written, so at
60 fps they were half as long. The shared counters step by runtime/frame_rate.c rt_frame_pulse instead of 1; it is 1 in
30 frames per second of game time, 0 in the others and always 1 at 30 fps.
- main+0xe391a0 runs an AI state's update and counts the updates in state+0xc8, which starts at -1. The first two always
  count, as states do things at 0 and at 1, and the later ones take the pulse (runtime/frame_rate.c rt_state_count).
- main+0x219aca0, after the physics of a frame, counts the frames since an actor touched the ground (+0x1cd8, "on the
  ground" is less than 3) or anything (+0x1888) and counts +0x188c and +0x1ce0 down. main+0x1ba6380 counts movement
  steps without a contact (+0x13f4, +0x141c), main+0x1b9da60 counts +0x27ec down, main+0x1ba9f20 +0x500.
- Three of the countdowns branch on the flags of their subtraction, and store the result where they branch to. The
  subtraction stays and the store puts the 1 back when there is no pulse, so the branch goes as before.
- A count now keeps its value for some frames. Nearly all code that reads one asks whether it has reached a number,
  which is still right. Three functions do something once, at a state count of 10 (main+0x111cb20, 0x1a34db0,
  0x1861a20), and main+0xfdf810 whenever it is a multiple of a parameter: they see their number only in a frame with
  the pulse, of which each value has one.

Game aspect ratio (issue 12): Unreal sets the game's resolution through the cvar r.SetRes ("1920x1080w" docked,
"1280x720w" handheld, set by the engine's Switch code). Its sink, main+0x5b5d010, parses the cvar, compares the
result with GSystemResolution (ResX, ResY, WindowMode, bForceRefresh at main+0xa041980), and on a change stores it
there and resizes the game viewport's frame (GEngine->GameViewport->ViewportFrame->ResizeFrame), which makes the
window images and the screen-sized targets at that size. The parsed width goes through runtime/gfx_res.c
rt_game_width, which widens a 16:9 resolution to PLUCKOMP_GAME_ASPECT, so the game renders, frames its camera and
lays out its HUD for a wider screen. The patches here declare their functions themselves: a prototype in
runtime/cpu.h would recompile every generated chunk.

Pikmin 4's cameras constrain their view to 16:9 (FMinimalViewInfo bConstrainAspectRatio, bit 0 of +0x30, with
AspectRatio at +0x2c and FOV at +0x18, from the engine's reflection data), so on a wider viewport the engine draws the
scene in a 16:9 rectangle with black bars beside it. FMinimalViewInfo::CalculateProjectionMatrixGivenView,
main+0x5283620, takes that constrained path: it fits a rectangle of AspectRatio into the view (main+0x5b58a30) and
builds the projection from FOV and AspectRatio. Its three loads take runtime/gfx_res.c rt_view_aspect_bits and
rt_view_fov_bits instead, which, for a 16:9 perspective view in a wider game, give the game's shape and the
horizontal FOV that keeps the vertical one: the scene fills the screen and shows more to the sides (Hor+). Views
of another shape, orthographic ones and a 16:9 game are unchanged.

Some of the game's widgets lay a bar 1920 units wide (the console screen's width) across a full-screen canvas,
placed at its left edge, centre or right edge, as the button bar of the "Load rescue file now?" dialog; on a wider
screen it leaves a gap. UCanvasPanelSlot::SynchronizeProperties, main+0x4c7ab80, hands the slot's LayoutData (FAnchorData at
+0x38: Offsets, Anchors at +0x48, Alignment at +0x58) to Slate. Before its first load, runtime/gfx_res.c
rt_canvas_slot_widen turns such a slot, in a wider game, into one stretched across its canvas. At 16:9, and in a
canvas 1920 wide, that is the same layout.
"""
from lifter import Insn, set_reg


def step(scale=1):
    """C for the frame's step times scale, as float bits."""
    return f'rt_frame_step_bits({float(scale)!r}f)'


def view_load(v, fn):
    """C loading float bits of runtime/gfx_res.c fn(view info at x20) into S register v."""
    return f'{{ uint32_t {fn}(uint64_t view); VSET({v}, (uint32_t){fn}(c->x[20])); }}'


def pulse(code):
    """C around the frame's pulse P, 0 or 1 (runtime/frame_rate.c). It declares the function itself, as a prototype in
    runtime/cpu.h would recompile every generated chunk."""
    return f'{{ int rt_frame_pulse(void); uint32_t P = (uint32_t)rt_frame_pulse(); {code} }}'


def count(r, op='+'):
    """add or sub wR, wR, #1 by the pulse."""
    return pulse(set_reg(0, r, f'(uint32_t)c->x[{r}] {op} P'))


def store_countdown(r, base, off):
    """str wR, [xBASE, #off] of a value the code before took 1 from, whether or not there was a pulse."""
    return pulse(f'ST32(c->x[{base}] + {off:#x}, (uint32_t)c->x[{r}] + (1 - P));')


def count_once(r, state):
    """ldr wR, [xSTATE, #0xc8] for a test that the state's count equals a number other than 0."""
    return pulse(set_reg(0, r, f'P ? LD32(c->x[{state}] + 0xc8) : 0'))


# {module: {offset: (expected word, C)}}
PATCHES = {
    'main': {
        # v2.0.0 CAkVPLSrcCbxNode::ComputeVolumeRays, str s0, [x19, #0x10]. Scale the freshly
        # calculated linear source gain before UpdateConnections distributes it to dry and auxiliary paths.
        0xd6dd4: (0xbd001260, '{ uint32_t rt_wwise_gain(uint64_t ctx, uint32_t gain); '
                              'ST32(c->x[19] + 0x10, rt_wwise_gain(c->x[20], (uint32_t)VGET(0))); }'),
        # main+0x1a60f50: ldr s0, [x8, #0x1bc], the threshold's and the stuck time's step
        0x1a612e8: (0xbd41bd00, f'VSET(0, (uint32_t){step()});'),
        # main+0x1a60f50: ldr s0, [x8, #0xc5c], -1/60 off the stuck time while the Pikmin gets on
        0x1a6130c: (0xbd4c5d00, f'VSET(0, (uint32_t){step(-0.5)});'),
        # main+0x1a5fac0: ldr s2, [x8, #0x1bc], the threshold's step
        0x1a5fb84: (0xbd41bd02, f'VSET(2, (uint32_t){step()});'),
        # main+0x1a5fac0: ldr s1, [x8, #0x1bc], the stuck time's step
        0x1a5fbb8: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        # main+0xd9e760: ldr s1, [x8, #0x1bc], the comparison speed * step
        0xd9ea6c: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        # main+0xd9e760: movk w8, #0x3d08, lsl #16 after movz w8, #0x8889, the step itself
        0xd9ea80: (0x72a7a108, set_reg(0, 8, step())),
        # main+0x16d5020: mov w11, #0x41efffff, frames per second, for Oatchi's speed
        0x16d50d8: (0x12b7c20b, '{ uint32_t rt_frame_rate_bits(void); ' + set_reg(0, 11, 'rt_frame_rate_bits()') + ' }'),
        # main+0x16d5020: ldr s3, [x11, #0x878], one frame of gravity
        0x16d5134: (0xbd487963, '{ uint32_t rt_physics_step_bits(float scale); VSET(3, (uint32_t)rt_physics_step_bits(-980.0f)); }'),
        # main+0xe391a0: add w8, w8, #1, the count of updates of the AI state at x0
        0xe391c0: (0x11000508, '{ uint32_t rt_state_count(uint64_t state, uint32_t count); '
                               + set_reg(0, 8, 'rt_state_count(c->x[0], (uint32_t)c->x[8])') + ' }'),
        # main+0x219aca0: add w0, w0, #1, physics frames since ground contact
        0x219ad78: (0x11000400, count(0)),
        # main+0x219aca0: add w1, w1, #1, physics frames since any contact
        0x219ad9c: (0x11000421, count(1)),
        # main+0x219aca0: str w0, [x18, #0x188c] and str w0, [x18, #0x1ce0], two countdowns
        0x219bae0: (0xb9188e40, store_countdown(0, 18, 0x188c)),
        0x219ae70: (0xb91ce240, store_countdown(0, 18, 0x1ce0)),
        # main+0x1ba6380: add w8, w8, #1, steps without a contact, twice
        0x1ba657c: (0x11000508, count(8)),
        0x1ba6654: (0x11000508, count(8)),
        # main+0x1b9da60: sub w8, w8, #1, the countdown +0x27ec
        0x1ba0398: (0x51000508, count(8, '-')),
        # main+0x1ba9f20: str w8, [x19, #0x500], a countdown
        0x1baab34: (0xb9050268, store_countdown(8, 19, 0x500)),
        # main+0x111cb20, 0x1a34db0 and 0x1861a20: the state's count, compared with 10
        0x111cc28: (0xb940ca68, count_once(8, 19)),
        0x1a34dc4: (0xb940c808, count_once(8, 0)),
        0x1861a2c: (0xb940c808, count_once(8, 0)),
        # main+0xfdf810: msub w8, w10, w9, w8, the state's count modulo a parameter, 0 when it is time
        0xfdf860: (0x1b09a148, pulse(set_reg(0, 8, '((uint32_t)c->x[8] - (uint32_t)c->x[10] * (uint32_t)c->x[9]) | (P ^ 1)'))),
        # main+0x5b5d010, the sink of r.SetRes: ldr w20, [sp, #0xc], the width parsed from the cvar ([sp, #8] the
        # height)
        0x5b5d098: (0xb9400ff4, '{ uint32_t rt_game_width(uint32_t w, uint32_t h); '
                                + set_reg(0, 20, 'rt_game_width(LD32(c->sp + 0xc), LD32(c->sp + 8))') + ' }'),
        # main+0x5283620 (x20 the view info): ldr s0, [x20, #0x2c], the shape of the constrained view rectangle
        0x5283648: (0xbd402e80, view_load(0, 'rt_view_aspect_bits')),
        # ldr s0, [x20, #0x18], the FOV of the constrained projection
        0x5283678: (0xbd401a80, view_load(0, 'rt_view_fov_bits')),
        # ldr s10, [x20, #0x2c], its aspect ratio
        0x528367c: (0xbd402e8a, view_load(10, 'rt_view_aspect_bits')),
        # main+0x4c7ab80 (x0 the slot): ldp s0, s1, [x0, #0x38], the first two offsets of its LayoutData
        0x4c7ab94: (0x2d470400, '{ void rt_canvas_slot_widen(uint64_t slot); rt_canvas_slot_widen(c->x[0]); '
                                'VSET(0, (uint32_t)LD32(c->x[0] + 0x38)); VSET(1, (uint32_t)LD32(c->x[0] + 0x3c)); }'),
    },
}


def patched(module, a, word):
    """The Insn to emit at absolute address a of module instead of lifting word, or None."""
    p = PATCHES.get(module.name, {}).get(a - module.base)
    if p is None or p[0] != word:
        return None
    return Insn('op', p[1])


def chunk_patches(name, base, fns):
    """The patches inside the functions fns [(entry, end), ...] of module name at base, for the chunk's key."""
    out = []
    for off, p in sorted(PATCHES.get(name, {}).items()):
        a = base + off
        if any(e <= a < end for e, end in fns):
            out.append([off, p[0], p[1]])
    return out
