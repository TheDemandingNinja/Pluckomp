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

Pikmin, captain and Oatchi: their states and movement (many of them shared by the three) have numbers of their own for one
frame. Each patch below names its function; they are of these kinds, with their functions in runtime/frame_rate.c:
- a timer that goes 1/30 s up or down takes the frame's step, a counter of frames the pulse. A countdown that does
  something once when it gets to 0 must not do it again while it is held there (countdown_once).
- velocity *= 0.9 in every frame, or x += (target - x) * k: what is left after two frames at 60 fps has to be what one
  leaves at 30, so the factor becomes a power of itself (KEEP, BLEND). Oatchi's jump does both to one velocity (MIX):
  above 30 fps he lost his speed too soon and jumped 30 units at 60 fps and 16 at 120 instead of 55.
- a float that goes up by a number in every frame, or a limit for one frame, takes the frame's part of it (THIRTIETHS).
- the way an actor went in the last frame, * 30 as its speed or compared with a distance as "stands still": the speed takes
  that frame's rate, and a limit for the square of the way the square of the frame's part (moved, moved_squared).
Many of the numbers are the actor's parameters, so a search for constants alone misses them.

Creatures: most have states and components of their own, with the same kinds of numbers for one frame; the patches after
those of the Pikmin, captain and Oatchi are theirs, found by the form of the code (x += (target - x) * k with x kept, a
count that is stored back, 1/30, the way since the last frame) and checked in recorded runs of caves. Where a creature goes two
parts of a way one after the other in one frame, both together become the frame's part (second_blend).

Two things all characters share made creatures act sooner than any code of their own did, both of the form "in one frame of
N": the turn in which an actor may look for a target (turn_load, turn_is), and the frame in which the engine moves on the
animation of a character out of view (out_of_view), whose end many AI states wait for. Both count 30ths now.

Outside the AI:
- the camera's follow, turn, recentre and zoom, the cursor, the ground's normal under a character, the life gauges and
  some menu animations are more of the kinds above.
- level sequences (cutscenes) step by FApp::FixedDeltaTime, 1/30 s: they take the frame's delta (SEQUENCE_STEP,
  runtime/frame_rate.c rt_sequence_step_bits).
- root motion: characters that are moved by their animation (most often as they die) turn the way it went into a speed
  by dividing by this frame's delta. The animation went that way in the last frame, so with uneven frame times the speed
  was off by as much as the two differ and the character moved in jerks, though as far in all; the last frame's step
  divides it (root_speed).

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


def countdown(r, n=None):
    """subs wR, wN, #1 by the pulse, for a branch that acts when the count is over."""
    return pulse(set_reg(0, r, f'subs32(c, (uint32_t)c->x[{r if n is None else n}], P)'))


def countdown_once(r):
    """countdown for a branch that acts when the count reaches 0: a count that is 0 already goes below it."""
    return pulse(set_reg(0, r, f'subs32(c, (uint32_t)c->x[{r}], P | !(uint32_t)c->x[{r}])'))


def turn_load(word):
    """ldr wT, [xN, #0x2c0], the actor manager's count of frames, as a count of 30ths: the word and its C."""
    t, n = word & 31, word >> 5 & 31
    return word, ('{ uint32_t rt_turn_count(uint32_t count); '
                  + set_reg(0, t, f'rt_turn_count(LD32(c->x[{n}] + 0x2c0))') + ' }')


def turn_is(word):
    """cmp wN, wM of an actor's turn, for a branch on equal: never equal in a frame without the pulse, so a turn that now
    lasts several frames is taken once."""
    n, m = word >> 5 & 31, word >> 16 & 31
    return word, pulse(f'subs32(c, P ? (uint32_t)c->x[{n}] : 1, P ? (uint32_t)c->x[{m}] : 0);')


def out_of_view(code):
    """C with O, whether the character at x19 (its FAnimUpdateRateParameters) has the update rate for one out of view, and
    the pulse P."""
    return pulse(f'uint32_t O = LD32(c->x[19] + 4) == LD32(c->x[19] + 0x18); {code}')


def bits(expr):
    """C for a float expression as bits."""
    return f'((union {{ float f; uint32_t u; }}){{.f = {expr}}}).u'


def as_float(expr):
    """C for float bits as a float."""
    return f'((union {{ uint32_t u; float f; }}){{.u = (uint32_t)({expr})}}).f'


def sreg(n):
    """C for S register n as a float."""
    return as_float(f'VGET({n})')


# Functions of runtime/frame_rate.c that return float bits, with their parameter
PHYSICS_STEP = 'rt_physics_step_bits', 'float scale'
THIRTIETHS = 'rt_frame_30ths_bits', 'float scale'
KEEP = 'rt_frame_keep_bits', 'float k'
BLEND = 'rt_frame_blend_bits', 'uint32_t k'
PART = 'rt_frame_part_bits', 'void'
MIX = 'rt_frame_mix_bits', 'uint32_t damp, uint32_t mix, int want_damp'
LAST_PART = 'rt_frame_last_part_bits', 'void'


def frame(fn, arg, code):
    """C around fn(arg), as bits in B and as a float in N. It declares fn itself, as pulse does."""
    return (f'{{ uint32_t {fn[0]}({fn[1]}); uint32_t B = {fn[0]}({arg}); '
            f'float N = {as_float("B")}; (void)N; {code} }}')


def frame_load(v, fn, arg):
    """fn(arg) into S register v, for a load or fmov of the game's number for one frame."""
    return frame(fn, arg, f'VSET({v}, B);')


def frame_add(d, n, m):
    """fadd sD, sN, M of a float expression M that comes with every frame, by the frame's length in 30ths."""
    return frame(THIRTIETHS, '1.0f', f'VSET({d}, {bits(f"{sreg(n)} + {m} * N")});')


def moved(code):
    """C around R, the frames per second of the frame an actor's last way is from, exactly 30 at the fixed 30."""
    return ('{ uint32_t rt_frame_rate_bits(void); uint32_t B = rt_frame_rate_bits(); if (B == 0x41efffff) B = '
            f'0x41f00000; float R = {as_float("B")}; {code} }}')


def moved_squared(v, k):
    """The float k, a limit for the square of an actor's way in one frame, into S register v."""
    return moved(f'VSET({v}, {bits(f"{k} * (30 / R) * (30 / R)")});')


def count_once(r, state):
    """ldr wR, [xSTATE, #0xc8] for a test that the state's count equals a number other than 0."""
    return pulse(set_reg(0, r, f'P ? LD32(c->x[{state}] + 0xc8) : 0'))


def frame_ldr(fn, word):
    """(word, C) for word, an ldr sT, [xN, #imm], of a number for one frame: KEEP, BLEND or THIRTIETHS of what it loads."""
    assert word >> 22 == 0x2f5
    load = f'LD32(c->x[{word >> 5 & 31}] + {(word >> 10 & 0xfff) * 4:#x})'
    return word, frame_load(word & 31, fn, f'(uint32_t){load}' if fn is BLEND else as_float(load))


def both(v, fn, k):
    """The number k of each frame into the two halves of V register v."""
    return frame(fn, k, f'VSET({v}, (uint64_t)B << 32 | B);')


def blend_reg(k, code):
    """C around BLEND of S register k, for a factor the code before computed or smoothed itself."""
    return frame(BLEND, f'(uint32_t)VGET({k})', code)


SEQUENCE_STEP = '{ uint64_t rt_sequence_step_bits(uint64_t fixed); VSET(1, rt_sequence_step_bits(LD64(c->x[9] + 0xfd8))); }'


def second_blend(k, k2, code):
    """C around F: k2, the part of the way after a first part k in the same frame, so that BLEND(k) * F is the frame's
    part of k * k2, and exactly k2 at 30 fps."""
    return (f'{{ float K = {k}, K2 = {k2}; uint32_t W = {bits("K * K2")}; '
            + frame(BLEND, 'W', f'float F = B == W ? K2 : N / K; {code}') + ' }')


def place(v, r=None):
    """scvtf s<v>, w<r> (or s<v>, s<v> without r) of a count of frames that says how far a movement is, after the code has
    stepped it by the pulse: with the part of a pulse gone since."""
    n = f'(int32_t)c->x[{r}]' if r is not None else f'(int32_t)VGET({v})'
    return frame(PART, '', f'int32_t C = {n}; VSET({v}, {bits("(float)C + N")});')


def place_before(v, r=None):
    """place for code that steps the count only after it has used it. The step to come is in the number already, less the
    one that a frame at 30 fps has not taken yet, so the movement goes on evenly over a pulse. It waits at 0 for the
    first."""
    n = f'(int32_t)c->x[{r}]' if r is not None else f'(int32_t)VGET({v})'
    return pulse(frame(PART, '', f'float A = (float)((int64_t){n} + (int64_t)P - 1) + N; VSET({v}, {bits("A > 0 ? A : 0")});'))


def root_speed(word, d, n):
    """fdiv s<d>, s<n>, s8 where s8 is this frame's delta, by the last frame's instead"""
    return word, frame(LAST_PART, '', f'VSET({d}, {bits(f"{sreg(n)} / ({sreg(8)} * N)")});')


# scvtf s0, w8 of a count that the code after compares for equality: not a number in a frame without the pulse
ONCE_AT = pulse(f'VSET(0, P ? {bits("(float)(int32_t)c->x[8]")} : 0x7fc00000u);')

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
        # main+0x219aca0: strb wzr, [x18, x12] with x12 0x1840, the note of a contact with the ground: gone after 1/30 s
        0x219ada4: (0x382c6a5f, '{ uint32_t rt_contact_age(uint32_t age); uint64_t A = c->x[18] + 0x1840; '
                                'ST8(A, rt_contact_age(LD8(A))); }'),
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
        # The main state of the Pikmin, the captain and Oatchi, main+0x13723c0: ldr s1, [x8, #0x2e8], -1/30 off +0x1f0 and
        # +0x1f4; ldr s1, [x8, #0x1bc], 1/30 onto +0x1c8 twice, +0x1e8 and +0x1f4
        0x1372f18: (0xbd42e901, f'VSET(1, (uint32_t){step(-1)});'),
        0x1372f38: (0xbd42e901, f'VSET(1, (uint32_t){step(-1)});'),
        0x1372fd4: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        0x13730ac: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        0x1377634: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        0x1377b1c: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        # main+0x13723c0: ldr s1, [x9, #0xc40], the square of the way in a frame below which an actor is stuck
        0x1377b60: (0xbd4c4121, moved_squared(1, as_float('LD32(c->x[9] + 0xc40)'))),
        # main+0x136e500, walking to a goal: fmov s0, #2.0, the same for the goal, near which the walk then ends
        0x136e654: (0x1e201000, moved_squared(0, '2.0f')),
        # main+0x1388a30: ldr s0, [x9, #0x5c], the same for one that stands, and fmov s3, #30.0 for its speed
        0x1388b20: (0xbd405d20, moved_squared(0, as_float('LD32(c->x[9] + 0x5c)'))),
        0x1388cb4: (0x1e27d003, moved('VSET(3, B);')),
        # main+0x1525720: fmov s1, #10.0, twice, the same for an actor to look at
        0x1526c28: (0x1e249001, moved_squared(1, '10.0f')),
        0x15270b4: (0x1e249001, moved_squared(1, '10.0f')),
        # main+0x1356560: scvtf s3, s3, how many frames ahead of another actor to aim
        0x1356954: (0x5e21d863, moved(f'VSET(3, {bits("(float)(int32_t)(uint32_t)VGET(3) * (R / 30)")});')),
        # main+0x174a780, a thrown Pikmin: fmov v0.2s, #30.0 and fmov s8, #30.0, its speed from its way in a frame
        0x174cff4: (0x0f01f7c0, moved('VSET(0, (uint64_t)B << 32 | B);')),
        0x174d014: (0x1e27d008, moved('VSET(8, B);')),
        # subs w8, w8, #1, a countdown of what the state looks at (+0x28 of it)
        0x1374920: (0x71000508, countdown(8)),
        # main+0x1369ee0, the Pikmin's part of it: ldr s1, [x8, #0x1bc], 1/30 onto a timer
        0x136a164: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        0x136a5f8: (0xbd41bd01, f'VSET(1, (uint32_t){step()});'),
        # main+0x174a780: movk w8, #0x3d08, lsl #16, one frame of the way to where the Pikmin will be
        0x174dba0: (0x72a7a108, frame(PHYSICS_STEP, '1.0f', set_reg(0, 8, 'B'))),
        # add w9, w8, #1, frames with the target unmoved, and add w8, w8, #1
        0x174aacc: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x174c3d8: (0x11000508, count(8)),
        # main+0x1a65350, walking: ldr s3, [x8], the part of the way to the new speed and velocity
        0x1a6543c: (0xbd400103, frame_load(3, BLEND, '(uint32_t)LD32(c->x[8])')),
        # fadd s2, s3, s2, what a speed goes up by in a frame
        0x1a6776c: (0x1e222862, frame_add(2, 3, sreg(2))),
        # main+0x1a641a0, the walking speed's two other curves: fmov s1, #1 and fadd s0, s0, s11 (1)
        0x1a6427c: (0x1e2e1001, frame_load(1, THIRTIETHS, '1.0f')),
        0x1a642f0: (0x1e2b2800, frame_add(0, 0, sreg(11))),
        # main+0x1a6a060, rising: fmul s1, s1, s2, the same part of the way to the new speed
        0x1a6a158: (0x1e220821, frame(BLEND, '(uint32_t)VGET(1)', f'VSET(1, {bits(f"N * {sreg(2)}")});')),
        # main+0x1ba8f60, every actor: subs w9, w8, #1 and twice subs w9, w9, #1, how long ago it stood on the ground
        # (a walk ends when that is over) and two more, and add w8, w8, #1, for how long it has
        0x1ba93e0: (0x71000509, countdown(9, 8)),
        0x1ba93f4: (0x71000529, countdown(9)),
        0x1ba9404: (0x71000529, countdown(9)),
        0x1ba9424: (0x11000508, count(8)),
        # main+0x1ba74a0: subs w9, w9, #1, a countdown that acts at 0
        0x1ba7c10: (0x71000529, countdown_once(9)),
        # main+0x1a72b80, following a path: subs w8, w8, #1, a countdown that acts at 0
        0x1a72e60: (0x71000508, countdown_once(8)),
        # main+0x1a74e20, following a path: add w9, w8, #1, frames going away from the goal, of 30
        0x1a752dc: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        # main+0x1ad3b10, the captain: subs w9, w9, #1, how long after moving it counts as moving, of 30 frames (what
        # follows it stops when that is over), and ldr s1, [x8, #0x2e8], a timer
        0x1ad57c0: (0x71000529, countdown_once(9)),
        0x1ad41c4: (0xbd42e901, f'VSET(1, (uint32_t){step(-1)});'),
        # main+0xddfdc0: sub w8, w8, #1, a random wait in frames that starts again when it is over
        0xddfe20: (0x51000508, count(8, '-')),
        # main+0x14005d0, Oatchi's jump: ldr s13 and ldr s2, how its velocity goes over to the one the stick asks for; ldr
        # s12, ldr s11 and ldr s0, the part of the way he turns to it and gets upright
        0x1400ab0: (0xbd5c4ead, frame_load(13, MIX, 'LD32(c->x[21] + 0x1c48), LD32(c->x[21] + 0x1c4c), 0')),
        0x1400b00: (0xbd5c4aa2, frame_load(2, MIX, 'LD32(c->x[21] + 0x1c48), LD32(c->x[21] + 0x1c4c), 1')),
        0x1400e78: (0xbd5c62ac, frame_load(12, BLEND, '(uint32_t)LD32(c->x[21] + 0x1c60)')),
        0x1401c08: (0xbd5c62ab, frame_load(11, BLEND, '(uint32_t)LD32(c->x[21] + 0x1c60)')),
        0x1400f6c: (0xbd5c66a0, frame_load(0, BLEND, '(uint32_t)LD32(c->x[21] + 0x1c64)')),
        # main+0x13e6150, Oatchi: ldr s0, [x19, #0x1954], the part of the way of a color
        0x13e7684: (0xbd595660, frame_load(0, BLEND, '(uint32_t)LD32(c->x[19] + 0x1954)')),
        # main+0xe65f40, a captain's movement: ldp s0, s1, [x19, #0xfc], s1 the part of the way to a new direction
        0xe661e8: (0x2d5f8660, frame(BLEND, '(uint32_t)LD32(c->x[19] + 0x100)',
                                     'VSET(0, (uint32_t)LD32(c->x[19] + 0xfc)); VSET(1, B);')),
        # main+0x15a43a0, all three: movk w9, #0x3f78, lsl #16 and a load, 0.97 of what turns them
        0x15a48f8: (0x72a7ef09, frame(KEEP, '0.97f', set_reg(0, 9, 'B'))),
        0x15a4918: (0xbd461962, frame_load(2, KEEP, '0.97f')),
        # main+0x174a780, a thrown Pikmin that homes in: mov v13.16b, v4.16b and ldr q4, [sp, #0x70], the part of the way
        # it turns to its target, and ldr s1, [x24, #0x7a0], the most it turns in a frame
        0x174b23c: (0x4ea41c8d, frame_load(13, BLEND, '(uint32_t)VGET(4)')),
        0x174b644: (0x3dc01fe4, frame_load(4, BLEND, '(uint32_t)LD32(c->sp + 0x70)')),
        0x174b2a0: (0xbd47a301, frame_load(1, THIRTIETHS, as_float('LD32(c->x[24] + 0x7a0)'))),
        # main+0x177d890 and main+0x177eaf0, turning the head to something: ldr s0/s1/s2, [x19, #0x1c], the part of the
        # way, and ldr s2, [x19, #0x18], what its weight goes up by
        0x177dcd8: (0xbd401e60, frame_load(0, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177dd90: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177e200: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177e2ac: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177eea8: (0xbd401e61, frame_load(1, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177ef60: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177e7e0: (0xbd401a62, frame_load(2, THIRTIETHS, as_float('LD32(c->x[19] + 0x18)'))),
        0x177f098: (0xbd401a62, frame_load(2, THIRTIETHS, as_float('LD32(c->x[19] + 0x18)'))),
        # main+0x1a6a540, standing: ldr s1, [x9], what is left of the velocity
        0x1a6a778: (0xbd400121, frame_load(1, KEEP, as_float('LD32(c->x[9])'))),
        # main+0xe058e0, the captain under control: fadd s0, s0, s1 (-1), how long the last order holds, in frames
        0xe086a8: (0x1e212800, frame_add(0, 0, sreg(1))),
        # main+0x1a64700, Oatchi in water: fadd s2, s2, s3, drag, and fadd s1, s1, s2, buoyancy or weight
        0x1a647b0: (0x1e232842, frame_add(2, 2, sreg(3))),
        0x1a647f0: (0x1e222821, frame_add(1, 2, sreg(1))),
        # main+0x162fc80 and main+0xe0ca40: movk w8/w9, #0x3f66, lsl #16 and a load, 0.9 of the velocity
        0x162fd1c: (0x72a7ecc8, frame(KEEP, '0.9f', set_reg(0, 8, 'B'))),
        0x162fd34: (0xbd405902, frame_load(2, KEEP, '0.9f')),
        0xe0cc60: (0x72a7ecc9, frame(KEEP, '0.9f', set_reg(0, 9, 'B'))),
        0xe0cc78: (0xbd405921, frame_load(1, KEEP, '0.9f')),
        # main+0xe7e9b0, a captain: movk w9 and a load, the same, and main+0x16e9680, a Pikmin: a load, 0.9 of a speed
        0xe7ea1c: (0x72a7ecc9, frame(KEEP, '0.9f', set_reg(0, 9, 'B'))),
        0xe7ea2c: (0xbd405922, frame_load(2, KEEP, '0.9f')),
        0x16e98f4: (0xbd405901, frame_load(1, KEEP, '0.9f')),
        # main+0x1674eb0: ldr s5, [x11, #0xc64], 0.3 of the angle left
        0x1675744: (0xbd4c6565, frame_load(5, BLEND, '(uint32_t)LD32(c->x[11] + 0xc64)')),
        # main+0x169c510 and main+0x169c870: fadd s0, s0, s1 (1), counts of frames in floats
        0x169c524: (0x1e212800, frame_add(0, 0, sreg(1))),
        0x169c9c8: (0x1e212800, frame_add(0, 0, sreg(1))),
        # main+0x13d6c40 and main+0x13dbb90: add w8, w8, #1 and add w9, w8, #1, +0x1fe0
        0x13d8388: (0x11000508, count(8)),
        0x13dbccc: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        # main+0x141afe0, Oatchi's component: subs w10, w10, #1, a countdown
        0x141b258: (0x7100054a, countdown(10)),
        # main+0x14d5a90: ucvtf s0, w9 and sub w9, w9, #1, a countdown that is also how much is left of a movement
        0x14d5aec: (0x1e230120, pulse(frame(PART, '', 'float part = N; ' + frame(
            THIRTIETHS, '1.0f', f'VSET(0, {bits("(float)((uint32_t)c->x[9] - P) - part + N")});')))),
        0x14d5af0: (0x51000529, count(9, '-')),
        # main+0x1701200: add w8, w8, #1, a count at whose 0 the movement starts, and scvtf s0, w8, how far it is
        0x17012e4: (0x11000508, pulse(set_reg(0, 8, '(uint32_t)c->x[8] + ((uint32_t)c->x[8] ? P : 1)'))),
        0x17012f0: (0x1e220100, frame(PART, '', f'VSET(0, {bits("(float)(int32_t)c->x[8] + N")});')),
        # Creatures. The part of the way x += (target - x) * k goes in a frame, loaded from the parameters: main+0xe51120
        # (ChappyControlComponent) three times, 0xe96f70, 0xf7e3b0, 0x10d5770, 0x1135860, 0x1180f90, 0x12082e0, 0x1258200,
        # 0x126c470 twice, 0x12b9530, 0x12d8210 four times, 0x131df60, 0x14d8e20, 0x14e61e0 twice, 0x17dc0a0, 0x1807150 twice
        0xe51b78: frame_ldr(BLEND, 0xbd400321),
        0xe52fac: frame_ldr(BLEND, 0xbd471281),
        0xe52fc8: frame_ldr(BLEND, 0xbd471281),
        0xe9703c: frame_ldr(BLEND, 0xbd49e902),
        0xf7e408: frame_ldr(BLEND, 0xbd5bad02),
        0x10d587c: frame_ldr(BLEND, 0xbd41aa82),
        0x1135938: frame_ldr(BLEND, 0xbd422280),
        0x1181228: frame_ldr(BLEND, 0xbd45faa4),
        0x1208580: frame_ldr(BLEND, 0xbd41e903),
        0x12588e0: frame_ldr(BLEND, 0xbd400101),
        0x126c6bc: frame_ldr(BLEND, 0xbd431ac2),
        0x126c8dc: frame_ldr(BLEND, 0xbd431ac1),
        0x12b96fc: frame_ldr(BLEND, 0xbd40fd02),
        0x12d83d4: frame_ldr(BLEND, 0xbd414f22),
        0x12d8480: frame_ldr(BLEND, 0xbd414b21),
        0x12d8f34: frame_ldr(BLEND, 0xbd414f20),
        0x12d8f98: frame_ldr(BLEND, 0xbd414f22),
        0x131dfb4: frame_ldr(BLEND, 0xbd49e902),
        0x14d8e6c: frame_ldr(BLEND, 0xbd405a60),
        0x14e62d4: frame_ldr(BLEND, 0xbd45e101),
        0x14e6648: frame_ldr(BLEND, 0xbd45e122),
        0x17dc220: frame_ldr(BLEND, 0xbd501d00),
        0x18074b4: frame_ldr(BLEND, 0xbd48ed23),
        0x18074d4: frame_ldr(BLEND, 0xbd408102),
        # main+0xf29820 and main+0x1350ab0: ldp s1, s2, the target and the part of the way
        0xf299c4: (0x2d590b21, frame(BLEND, '(uint32_t)LD32(c->x[25] + 0xcc)',
                                     'VSET(1, (uint32_t)LD32(c->x[25] + 0xc8)); VSET(2, B);')),
        0x1350ac8: (0x2d400901, frame(BLEND, '(uint32_t)LD32(c->x[8] + 4)',
                                      'VSET(1, (uint32_t)LD32(c->x[8])); VSET(2, B);')),
        # main+0xef19f0, 0x1128a60, 0x11881b0, 0x12b63a0: half of the way in a frame, movi, fmov or in s9
        0xef1ca8: (0x0f0167e4, both(4, BLEND, '0x3f000000u')),
        0xef1cd4: (0x1e2c1004, frame_load(4, BLEND, '0x3f000000u')),
        0x1128eb4: (0x0f0167e4, both(4, BLEND, '0x3f000000u')),
        0x1128ebc: (0x1e290842, frame(BLEND, '(uint32_t)VGET(9)', f'VSET(2, {bits(f"{sreg(2)} * N")});')),
        0x1188270: (0x1e2c1002, frame_load(2, BLEND, '0x3f000000u')),
        0x12b646c: (0x1e2c1002, frame_load(2, BLEND, '0x3f000000u')),
        # main+0x111d530: movi v2.2s and fmov s3, half of the velocity is left
        0x111d644: (0x0f0167e2, both(2, KEEP, '0.5f')),
        0x111d64c: (0x1e2c1003, frame_load(3, KEEP, '0.5f')),
        # main+0x18b5020: movk w8, #0x3e19, lsl #16 and ldr s12, 0.15 of the way
        0x18b5100: (0x72a7c328, frame(BLEND, '0x3e19999au', set_reg(0, 8, 'B'))),
        0x18b510c: frame_ldr(BLEND, 0xbd4b990c),
        # main+0xf5e510: fadd s2, s0, s1, the part of the way as a sum
        0xf5e584: (0x1e212802, frame(BLEND, bits(f'{sreg(0)} + {sreg(1)}'), 'VSET(2, B);')),
        # main+0x101e710 and main+0x101f7e0, where feet stand: ldr s0 twice and ldp s0, s8, and str d0, [sp] three times, the
        # parts of the way of three blends
        0x101e7c0: frame_ldr(BLEND, 0xbd400680),
        0x101e7d0: frame_ldr(BLEND, 0xbd400a80),
        0x101e7dc: (0x2d41a280, frame(BLEND, '(uint32_t)LD32(c->x[20] + 0xc)',
                                      'VSET(0, B); VSET(8, (uint32_t)LD32(c->x[20] + 0x10));')),
        0x101fcb0: (0xfd0003e0, frame(BLEND, '(uint32_t)VGET(0)', 'ST64(c->sp, (uint64_t)B);')),
        0x101fcc4: (0xfd000be0, frame(BLEND, '(uint32_t)VGET(0)', 'ST64(c->sp + 0x10, (uint64_t)B);')),
        0x101fcd8: (0xfd0013e0, frame(BLEND, '(uint32_t)VGET(0)', 'ST64(c->sp + 0x20, (uint64_t)B);')),
        # Turning to something with main+0x10d6190, a lerp of rotations by s0, from main+0x10d5fe0, 0x11b84d0 (twice),
        # 0x1515b30, 0x1517270 (ldr s0), 0x1128a60 and 0x1361450 (mov v0.16b, v9.16b)
        0x10d605c: frame_ldr(BLEND, 0xbd41caa0),
        0x11b8988: frame_ldr(BLEND, 0xbd417e60),
        0x11b8cb4: frame_ldr(BLEND, 0xbd417a60),
        0x1515cec: frame_ldr(BLEND, 0xbd405d00),
        0x151733c: frame_ldr(BLEND, 0xbd47e100),
        0x1128e78: (0x4ea91d20, frame_load(0, BLEND, '(uint32_t)VGET(9)')),
        0x136158c: (0x4ea91d20, frame_load(0, BLEND, '(uint32_t)VGET(9)')),
        # main+0x1269410 too: ldr s10, the part, and fmov s1, #1.5, the most it turns in a frame
        0x12695fc: frame_ldr(BLEND, 0xbd400aca),
        0x1269650: (0x1e2f1001, frame_load(1, THIRTIETHS, '1.5f')),
        # Walking, main+0x10d7e30, 0x1361790 and 0x11b8f90: the speed goes a part (0.1 or a parameter) of the way to the new
        # one, at most 2 or 66 in a frame, and the velocity that same part and then another part of it
        0x10d7e90: (0x1e290800, frame(BLEND, '(uint32_t)VGET(9)', f'VSET(0, {bits(f"{sreg(0)} * N")});')),
        0x10d7eac: (0x1e201001, frame_load(1, THIRTIETHS, '2.0f')),
        0x10d7ef4: (0x72a7b988, frame(BLEND, '0x3dcccccdu', set_reg(0, 8, 'B'))),
        0x10d7f08: (0x1e290800, frame(BLEND, '(uint32_t)VGET(9)', f'VSET(0, {bits(f"{sreg(0)} * N")});')),
        0x10d7f1c: (0xbd4026c4, second_blend('0.1f', as_float('LD32(c->x[22] + 0x24)'), f'VSET(4, {bits("F")});')),
        0x13617c4: frame_ldr(BLEND, 0xbd405d01),
        0x13617f0: frame_ldr(THIRTIETHS, 0xbd490d01),
        0x13617f8: (0x72a7b988, frame(BLEND, '0x3dcccccdu', set_reg(0, 8, 'B'))),
        0x1361828: (0x72a7d548, second_blend('0.1f', '0.333f', set_reg(0, 8, bits('F')))),
        0x11b8fd8: (0x1e200840, frame(BLEND, '(uint32_t)VGET(2)', f'VSET(0, {bits(f"N * {sreg(0)}")});')),
        0x11b900c: (0x1e201001, frame_load(1, THIRTIETHS, '2.0f')),
        0x11b903c: (0x3dc003e2, frame_load(2, BLEND, '(uint32_t)LD32(c->sp)')),
        0x11b9058: (0x72a7d548, second_blend(as_float('LD32(c->sp)'), '0.333f', set_reg(0, 8, bits('F')))),
        0x11b9074: (0xbd4cd502, second_blend(as_float('LD32(c->sp)'), '0.333f', f'VSET(2, {bits("F")});')),
        # main+0x13502b0, turning: fmul s9 and s10, the least and the most in a frame, fmul s0, s8, s0, the part of the angle
        # left, and fmul s0, s0, s1, the part of the way to that turn
        0x135030c: (0x1e200829, frame_load(9, THIRTIETHS, f'{sreg(1)} * {sreg(0)}')),
        0x1350310: (0x1e20084a, frame_load(10, THIRTIETHS, f'{sreg(2)} * {sreg(0)}')),
        0x1350318: (0x1e200900, frame(BLEND, '(uint32_t)VGET(0)', f'VSET(0, {bits(f"{sreg(8)} * N")});')),
        0x135036c: (0x1e210800, frame(BLEND, '(uint32_t)VGET(0)', f'VSET(0, {bits(f"N * {sreg(1)}")});')),
        # main+0x13514a0, in the air: fsub s1, s2 (1), s1, how much of the velocity is left
        0x1351710: (0x1e213841, frame_load(1, KEEP, f'{sreg(2)} - {sreg(1)}')),
        # main+0x127a280: fadd s0, s1, s0, the chance in each update that a creature shakes the Pikmin on it off
        0x127a374: (0x1e202820, frame(BLEND, bits(f'{sreg(1)} + {sreg(0)}'), 'VSET(0, B);')),
        # Counts of frames, in their states or parameters: main+0xe94210 and 0x1a34db0 (up)
        0xe94410: (0x11000508, count(8)),
        0x1a34ea8: (0x11000508, count(8)),
        0x1a34f88: (0x11000508, count(8)),
        # main+0xe6dcf0, 0xfcdaa0, 0xfcf1a0 (down to 0)
        0xe6deec: (0x51000508, count(8, '-')),
        0xfcdac0: (0x51000529, count(9, '-')),
        0xfcf228: (0x51000508, count(8, '-')),
        # and with a branch when it is over: main+0xe6dcf0, 0xe99080, 0x134b2f0, 0x153eaa0, 0x1a34db0
        0xe6df04: (0x71000508, countdown(8)),
        0xe99084: (0x71000529, countdown(9)),
        0x134b358: (0x71000508, countdown(8)),
        0x153ead4: (0x71000508, countdown(8)),
        0x1a35064: (0x71000508, countdown(8)),
        # main+0xd94000: ldr s1, -1/30 of the speed down, where the creature was a frame ago; main+0xf72ac0: ldr s0, 1/30, where
        # it will be in the next, to end at the nearest place; main+0x1ef09e0: ldr s1, -1/30 onto a timer
        0xd940cc: (0xbd42e941, f'VSET(1, (uint32_t){step(-1)});'),
        0xf72c50: (0xbd41bd00, f'VSET(0, (uint32_t){step()});'),
        0x1ef0c34: (0xbd42e921, f'VSET(1, (uint32_t){step(-1)});'),
        # main+0xe7bf70: fmov s0, #3.0, and main+0x1327f60: scvtf s3, s3, how many frames ahead the way in the last one goes
        0xe7c28c: (0x1e211000, moved(f'VSET(0, {bits("3 * (R / 30)")});')),
        0x1328174: (0x5e21d863, moved(f'VSET(3, {bits("(float)(int32_t)(uint32_t)VGET(3) * (R / 30)")});')),
        # Turns: the actor manager counts its frames (+0x2c0, in main+0x2184580), and a creature, Pikmin or captain looks for a
        # target only when that count leaves its remainder (+0x5e8) divided by its number of turns (+0x5e4). The turns came
        # round four times as often at 120 fps, so a creature that waits for one attacked up to 0.6 s sooner.
        0x2184aa8: (0x11000508, '{ uint32_t rt_turn_count_up(uint32_t count); '
                                + set_reg(0, 8, 'rt_turn_count_up((uint32_t)c->x[8])') + ' }'),
        0xe49474: turn_load(0xb942c129), 0xe4948c: turn_is(0x6b08013f),
        0xe9fb7c: turn_load(0xb942c14a), 0xe9fb94: turn_is(0x6b08015f),
        0xf1afdc: turn_load(0xb942c14a), 0xf1aff4: turn_is(0x6b08015f),
        0xf1b954: turn_load(0xb942c14a), 0xf1b96c: turn_is(0x6b08015f),
        0x12b98bc: turn_load(0xb942c14a), 0x12b98d4: turn_is(0x6b08015f),
        0x152aecc: turn_load(0xb942c16b), 0x152aee4: turn_is(0x6b09017f),
        0x153de18: turn_load(0xb942c14a), 0x153de30: turn_is(0x6b09015f),
        0x15fb520: turn_load(0xb942c129), 0x15fb538: turn_is(0x6b08013f),
        0x160817c: turn_load(0xb942c12b), 0x1608194: turn_is(0x6b08017f),
        0x1bdbdbc: turn_load(0xb942c14a), 0x1bdbdd4: turn_is(0x6b08015f),
        # main+0xda79e0 rolls a new number each time the count is a multiple of a parameter.
        0xda7af4: turn_load(0xb942c129),
        0xda7b08: (0x1b0aa569, pulse(set_reg(0, 9, '((uint32_t)c->x[9] - (uint32_t)c->x[11] * (uint32_t)c->x[10]) | (P ^ 1)'))),
        # main+0x2195720 marks something an actor noticed with the count, and main+0x2182750 forgets it 90 later.
        0x2195738: turn_load(0xb942c108),
        0x2182908: turn_load(0xb942c129),
        # main+0x537e140, FAnimUpdateRateParameters::SetTrailMode. The engine moves a character's animation on in every
        # frame whose number, shifted per character, its update rate (+4) divides: 1 to 4 by distance, and out of view the
        # rate at +0x18, which the game sets to 50. That is 1.7 s at 30 fps and 0.4 s at 120, and AI states wait for the end
        # of an animation or its events. Out of view the number goes up at the pulses only, a frame between two is
        # skipped, and so are the counts of skipped frames (+0x80, +0x84), which bring on an update when they reach the rate.
        # In view the rate stays one of frames: more frames then show finer movement, and the wait is 0.1 s at most.
        0x537e204: (0x0b0a012c, out_of_view('uint32_t rt_frames_between(void); '
                                           + set_reg(0, 12, '(uint32_t)c->x[9] + (uint32_t)c->x[10]'
                                                            ' - (O ? rt_frames_between() : 0)'))),
        0x537e210: (0x1b0ab12e, out_of_view(set_reg(0, 14, '((uint32_t)c->x[12] - (uint32_t)c->x[9] * (uint32_t)c->x[10])'
                                                           ' | (O & (P ^ 1))'))),
        0x537e22c: (0x1b0bb1ad, out_of_view(set_reg(0, 13, '((uint32_t)c->x[12] - (uint32_t)c->x[13] * (uint32_t)c->x[11])'
                                                           ' | (O & (P ^ 1))'))),
        0x537e248: (0x1100058c, out_of_view(set_reg(0, 12, '(uint32_t)c->x[12] + (O ? P : 1)'))),
        0x537e25c: (0x110005ad, out_of_view(set_reg(0, 13, '(uint32_t)c->x[13] + (O ? P : 1)'))),
        # Camera, main+0x19f9430: what follows its target by a factor of each frame: the distance (+0xa20), the turn (a slerp
        # and +0xa28, one of four factors in s9), the place looked at (+0x840, +0xa08) and the FOV (+0x958). The factors of
        # the place are themselves smoothed (+0x87c, +0x880, +0x884), so they become the frame's where they are used and
        # stay in memory as the game has them.
        0x19f959c: frame_ldr(BLEND, 0xbd4a5660),
        0x19f95d8: frame_ldr(BLEND, 0xbd403b09), 0x19f9a38: (0xbd684e69, frame_load(9, BLEND, '(uint32_t)LD32(c->x[19] + 0x284c)')),
        0x19f9b04: frame_ldr(BLEND, 0xbd403f09), 0x19f9c3c: frame_ldr(BLEND, 0xbd404309),
        0x19f9784: frame_ldr(BLEND, 0xbd487a61),
        0x19f97b4: (0x0f819061, blend_reg(1, f'uint64_t T = (uint64_t)VGET(3); VSET(1, (uint64_t){bits(as_float("T >> 32") + " * N")}'
                                             f' << 32 | {bits(as_float("T") + " * N")});')),
        0x19f97b8: (0x1e250800, blend_reg(0, f'VSET(0, {bits(f"N * {sreg(5)}")});')),
        0x19f97f4: frame_ldr(BLEND, 0xbd405d22),
        0x19f983c: (0x0f809060, blend_reg(0, f'uint64_t T = (uint64_t)VGET(3); VSET(0, (uint64_t){bits(as_float("T >> 32") + " * N")}'
                                             f' << 32 | {bits(as_float("T") + " * N")});')),
        0x19f9854: (0x1e220821, blend_reg(1, f'VSET(1, {bits(f"N * {sreg(2)}")});')),
        0x19f9888: frame_ldr(BLEND, 0xbd497260),
        # main+0x19fdde0, where the camera goes: ldr s3, 0.2, and movk w8, 0.2 for x and y, of the way to the place it
        # should be at; +0x2894, how far it is lifted over what is in its way, goes down by +0x2878 in every frame.
        0x19ff10c: frame_ldr(BLEND, 0xbd49e903),
        0x19ff114: (0x72a7c988, frame(BLEND, '0x3e4ccccdu', set_reg(0, 8, 'B'))),
        0x19ff3e8: frame_ldr(THIRTIETHS, 0xbd687a62),
        # main+0x1b1e9b0, called there: ldr s2, 0.1. main+0x19f84d0: the fade of what is near the camera (+0x91c)
        0x1b1eac0: frame_ldr(BLEND, 0xbd405d02),
        0x19f8930: frame_ldr(BLEND, 0xbd685260), 0x19f8b40: frame_ldr(BLEND, 0xbd405d02),
        # main+0x19f3c10: fmov s2 and s3, #0.5, and movi v3.2s, 0.5; fmul s0, s0, s2, the height of the ground
        0x19f3c9c: (0x1e2c1002, frame_load(2, BLEND, '0x3f000000u')),
        0x19f3cfc: (0x1e2c1003, frame_load(3, BLEND, '0x3f000000u')),
        0x19f3d18: (0x0f0167e3, both(3, BLEND, '0x3f000000u')),
        0x19f527c: (0x1e220800, blend_reg(2, f'VSET(0, {bits(f"{sreg(0)} * N")});')),
        # main+0x19ed5c0: ldr s1, a limit for the way of the captain in the last frame (s0), which it takes as his speed and
        # smooths into +0x2dec by one of two factors, ldr s2, [x8]
        0x19f1b7c: (0xbd6df261, moved(f'VSET(0, {bits(f"{sreg(0)} * (R / 30)")}); VSET(1, (uint32_t)LD32(c->x[19] + 0x2df0));')),
        0x19f1ce0: frame_ldr(BLEND, 0xbd400102),
        # main+0x1cce530, the camera of the first person view: ldr s3 and ldr s1, [x20, x8]
        0x1cce738: (0xbc686a83, frame_load(3, BLEND, '(uint32_t)LD32(c->x[20] + c->x[8])')),
        0x1cce7e4: (0xbc686a81, frame_load(1, BLEND, '(uint32_t)LD32(c->x[20] + c->x[8])')),
        # main+0x1adf910, the size and height of the cursor's ring: ldr s0; main+0x1adfa20: ldr s1, -1/30 onto its timer
        0x1adf99c: frame_ldr(BLEND, 0xbd424c00),
        0x1adfc30: (0xbd42e901, f'VSET(1, (uint32_t){step(-1)});'),
        # main+0x1a7bbc0, the ground's normal under a character: ldr q4, [sp], 0.1
        0x1a7bd98: (0x3dc003e4, frame_load(4, BLEND, '(uint32_t)LD32(c->sp)')),
        # main+0x1b05710 and main+0x1b06600, the life gauge: ldr s9, [x19, x8] and ldr s8, [x0, x8]; main+0x2ef9610 and
        # main+0x32ae130, values and places the UI and effects move to a target: ldr s2, and ldur d3 after s2, 0.01 or 0.02
        0x1b05a04: (0xbc686a69, frame_load(9, BLEND, '(uint32_t)LD32(c->x[19] + c->x[8])')),
        0x1b0662c: (0xbc686808, frame_load(8, BLEND, '(uint32_t)LD32(c->x[0] + c->x[8])')),
        0x2ef9614: frame_ldr(BLEND, 0xbd460802),
        0x32ae20c: (0xfc4b4263, 'VSET(3, LD64(c->x[19] + 0xb4)); ' + blend_reg(2, 'VSET(2, B);')),
        # Menus: animations whose place is a count of frames * a rate (main+0x259b2a0, 0x259b4c0, two in 0x25a86b0,
        # 0x27410e0), and one that goes round by 0.2 in every frame (main+0x260aa80, ldr s1)
        0x259b2d4: (0x11000508, count(8)), 0x259b4f8: (0x11000508, count(8)),
        0x25a8870: (0x11000529, count(9)), 0x25a89e8: (0x11000508, count(8)),
        0x27410e8: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x260ae8c: frame_ldr(THIRTIETHS, 0xbd49e901),
        # More of them, found by their count being turned into a float: the add of the count by the pulse, and the scvtf
        # with the part of a pulse. These step the count before they use it: main+0x22c8580 (two and a wait), 0x27461b0
        # and 0x274ae60 (each after a delay in frames), 0x2984200, 0x2c86720, 0x2caa3f0, 0x2cf0be0, 0x21a8b20 (a number
        # that counts up); 0x2747350 draws by the count of 0x27461b0
        0x22c861c: (0x11000508, count(8)), 0x22c8624: (0x1e220100, place(0, 8)),
        0x22c8670: (0x11000508, count(8)), 0x22c8678: (0x1e220100, place(0, 8)),
        0x22c86cc: (0x11000508, count(8)),
        0x27461f0: (0x11000508, count(8)),
        0x2746208: (0x11000508, count(8)), 0x2746210: (0x1e220100, place(0, 8)),
        0x27474a8: (0x5e21d800, place(0)),
        0x274ae9c: (0x11000508, count(8)),
        0x274aebc: (0x11000508, count(8)), 0x274aec0: (0x1e220100, place(0, 8)),
        0x2984234: (0x11000508, count(8)), 0x298423c: (0x1e220100, place(0, 8)),
        0x2c86778: (0x11000508, count(8)), 0x2c86780: (0x1e220100, place(0, 8)),
        0x2caa420: (0x11000508, count(8)), 0x2caa428: (0x1e220100, place(0, 8)),
        0x2cf0c08: (0x11000508, count(8)), 0x2cf0c10: (0x1e220100, place(0, 8)),
        0x21a90b4: (0x11000529, count(9)), 0x21a90b8: (0x1e220120, place(0, 9)),
        0x28b43d0: (0x1100054a, count(10)), 0x28b43d8: (0x1e220140, place(0, 10)),
        # These step it after: main+0x221c6f0, 0x22c8700, 0x2315b70 (0x2315f30 its delay, over when the count is the
        # limit), 0x23b7a40, 0x2469ed0, 0x246bc20, 0x265ab50, 0x273ae10, 0x2740ab0, 0x27df630, 0x27e1ea0 (only a wait),
        # 0x2e5b9d0
        0x221c79c: (0x5e21d800, place_before(0)), 0x221c7e8: (0x11000508, count(8)),
        0x22c8730: (0x5e21d800, place_before(0)), 0x22c87a0: (0x11000508, count(8)),
        0x2315c80: (0x5e21d808, place_before(0) + ' VSET(8, (uint32_t)VGET(0));'),
        0x2315d08: (0x5e21d800, place_before(0)), 0x2315cc8: (0x11000508, count(8)),
        0x2315f74: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x23b7a6c: (0x5e21d800, place_before(0)), 0x23b7ad0: (0x11000508, count(8)),
        0x2469f94: (0x5e21d800, place_before(0)), 0x246a060: (0x11000508, count(8)),
        0x246bd1c: (0x5e21d800, place_before(0)), 0x246bde0: (0x11000508, count(8)),
        0x265ac4c: (0x5e21d800, place_before(0)), 0x265ad10: (0x11000508, count(8)),
        0x273ae30: (0x1e220100, place_before(0, 8)), 0x273ae50: (0x11000508, count(8)),
        0x2740ad8: (0x5e21d800, place_before(0)), 0x2740b84: (0x11000508, count(8)),
        0x27df6c0: (0x5e21d800, place_before(0)), 0x27df710: (0x11000508, count(8)),
        0x27e2c40: (0x11000508, count(8)),
        0x2e5bb60: (0x1e220100, place_before(0, 8)), 0x2e5bb80: (0x11000508, count(8)),
        # main+0x240ca00 in step 0: ldr w8, [x19, #0x698], a count that starts an animation while it is 0: once
        0x240cc5c: (0xb9469a68, pulse(set_reg(0, 8, 'P ? LD32(c->x[19] + 0x698) : 1'))),
        # main+0x240ca00 acts at three counts of its time line (+0x698), which it compares as floats: scvtf s0, w8, a
        # NaN in a frame without the pulse, so it acts once at each. scvtf s1, w8 at 0x240cb0c: the count less a start,
        # how far a movement is; +0x69c is that of another
        0x240ca88: (0x1e220100, ONCE_AT), 0x240ce24: (0x1e220100, ONCE_AT), 0x240d078: (0x1e220100, ONCE_AT),
        0x240cab0: (0x11000508, count(8)), 0x240cb0c: (0x1e220101, place_before(1, 8)),
        0x240d0a8: (0x5e21d821, place_before(1)), 0x240d174: (0x11000508, count(8)),
        # main+0x298f080, 0x298f490 and 0x298f6f0, counts compared with limits; cmp w8, #1 for what the second does at 1
        0x298f438: (0x11000508, count(8)), 0x298f6b0: (0x11000508, count(8)), 0x298f8e8: (0x11000508, count(8)),
        0x298f4b4: (0x7100051f, pulse('subs32(c, P ? (uint32_t)c->x[8] : 0, 1);')),
        # main+0x21f2120, a list of items that moves by one, and its parts 0x21f8d00, 0x21f8da0 and 0x21f9020. The last
        # two go from where an item is, not from where it began, so their fmul takes BLEND of how far the count is: s2,
        # and s1 before cmp w9, #1. main+0x25ad9e0 (w2 the count, s3 before mov w20, w1) and 0x25ae240 for 0x25a86b0 the
        # same
        0x21f2184: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x21f2230: (0x5e21d800, place(0)), 0x21f23c0: (0x5e21d800, place(0)), 0x21f24e4: (0x5e21d800, place(0)),
        0x21f2538: (0x5e21d800, place(0)), 0x21f2630: (0x5e21d800, place(0)), 0x21f2678: (0x1e220120, place(0, 9)),
        0x21f8d2c: (0x5e21d800, place(0)), 0x21f8de0: (0x5e21d800, place(0)),
        0x21f8e1c: (0x1e220863, blend_reg(2, f'VSET(3, {bits(f"{sreg(3)} * N")});')),
        0x21f8e20: (0x1e220824, blend_reg(2, f'VSET(4, {bits(f"{sreg(1)} * N")});')),
        0x21f8e5c: (0x1e220863, blend_reg(2, f'VSET(3, {bits(f"{sreg(3)} * N")});')),
        0x21f9048: (0x5e21d801, 'VSET(1, (uint32_t)VGET(0)); ' + place(1)),
        0x21f906c: (0x7100053f, blend_reg(1, 'VSET(1, B);') + ' subs32(c, (uint32_t)c->x[9], 1);'),
        0x25a88a8: (0x11000529, count(9)), 0x25a8a90: (0x11000529, count(9)),
        0x25ada08: (0x1e220041, place(1, 2)), 0x25ae264: (0x1e220041, place(1, 2)),
        0x25ada70: (0x2a0103f4, blend_reg(3, 'VSET(3, B);') + ' ' + set_reg(0, 20, '(uint32_t)c->x[1]')),
        # Countdowns in frames: main+0xd4a100, an affordance that gives up on who does not come (three), 0x1a212f0 and
        # 0x2068a70: subs w8, w8, #1 (w11 in the second), over below 0
        0xd4b27c: (0x71000508, countdown(8)), 0xd4b3f8: (0x7100056b, countdown(11)), 0xd4bde0: (0x71000508, countdown(8)),
        0x1a2131c: (0x71000508, countdown_once(8)), 0x2068c5c: (0x71000508, countdown(8)),
        # main+0x27468a0 and 0x28b4a00 step the count after they have used it, and set it back to 0 at the end: csinc
        # w8, wzr, w8, ge
        0x2746be0: (0x5e21d800, place_before(0)),
        0x2746ca8: (0x1a88a7e8, pulse(set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[8] + P'))),
        0x28b4ffc: (0x5e21d800, place_before(0)),
        0x28b5138: (0x1a88a7e8, pulse(set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[8] + P'))),
        # main+0x2323060, 0x2646730 and 0x2870910, counts that go round: the add, and the csel or csinc that takes the
        # count or 0. The first does something at a count of 0, so its two loads give 1 in a frame without the pulse
        0x23230cc: (0xb9453269, pulse(set_reg(0, 9, 'P ? LD32(c->x[19] + 0x530) : 1'))),
        0x23230dc: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x23230e4: (0x1a88a7e8, set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[9]')),
        0x232311c: (0xb9453669, pulse(set_reg(0, 9, 'P ? LD32(c->x[19] + 0x534) : 1'))),
        0x232312c: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x2323134: (0x1a88a7e8, set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[9]')),
        0x26467f4: (0x11000508, count(8)), 0x264680c: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x2646814: (0x1a88d7e8, set_reg(0, 8, 'COND_LE(c) ? 0 : (uint32_t)c->x[9]')),
        0x2870978: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x2870980: (0x1a88a7e8, set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[9]')), 0x28709cc: (0x11000508, count(8)),
        # Movements that step a count and then use it: add w8, w9, #1 and scvtf s0, w8. main+0x241a474 and 0x22d4ad0 use it first
        0x21eb8b4: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x273614c: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x2751d88: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x27b504c: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x23f001c: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))), 0x21eb8c4: (0x1e220100, place(0, 8)),
        0x273615c: (0x1e220100, place(0, 8)), 0x2751d98: (0x1e220100, place(0, 8)),
        0x27b505c: (0x1e220100, place(0, 8)), 0x23f002c: (0x1e220100, place(0, 8)),
        # main+0x22d4ad0, an item of a list: scvtf s2, w8, then the add
        0x22d4b38: (0x1e220102, place_before(2, 8)), 0x22d4b3c: (0x11000508, count(8)),
        0x241a474: (0x1e220121, place_before(1, 9)),
        0x241a488: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        # Waits that count frames up to a limit
        0x21f1488: (0x11000508, count(8)), 0x24eb830: (0x11000508, count(8)), 0x24e9ce0: (0x11000508, count(8)),
        0x27cad2c: (0x11000508, count(8)), 0x242d684: (0x11000508, count(8)), 0x2c25d60: (0x11000508, count(8)),
        0x2d66a7c: (0x11000508, count(8)), 0x23f3d30: (0x11000508, count(8)), 0x1876de4: (0x11000508, count(8)),
        0x28ad7ec: (0x11000508, count(8)), 0x1873528: (0x11000508, count(8)), 0xef20d0: (0x11000508, count(8)),
        0x1a6a970: (0x11000508, count(8)), 0x1a6aa70: (0x11000508, count(8)), 0x1269a20: (0x11000508, count(8)),
        0x1ba3f48: (0x11000508, count(8)), 0x1ba4020: (0x11000508, count(8)), 0x2a78b38: (0x11000529, count(9)),
        0x111a180: (0x11000529, count(9)), 0x16a95d8: (0x11000529, count(9)),
        0x186d968: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x27dd3f4: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x27dd4d8: (0x11000508, count(8)),   # the same count in another state
        # main+0x27d1020, the same waits of another screen: +0x520 and +0x528; main+0x15a6dd0: +0x13d4, up to +0x13d0
        0x27d1114: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))), 0x27d134c: (0x11000508, count(8)),
        0x15ab144: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x2e63364: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x14d5218: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x151e3a4: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x17368ec: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x1f62d84: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x19f53fc: (0x1100054b, pulse(set_reg(0, 11, '(uint32_t)c->x[10] + P'))),
        # main+0x2c23000, a list that shows one more item in each frame
        0x2c23024: (0x11000508, count(8)), 0x2c2307c: (0x11000529, count(9)),
        # Countdowns in frames, over below 0 or at 0 and below
        0x239c1f8: (0x71000508, countdown(8)), 0x259b084: (0x71000508, countdown(8)),
        0x25b5ab4: (0x71000508, countdown(8)), 0x2a88e64: (0x71000508, countdown(8)),
        0x2a8977c: (0x71000508, countdown(8)), 0x2af4544: (0x71000508, countdown(8)),
        0x2af50c4: (0x71000508, countdown(8)), 0x2bf1230: (0x71000508, countdown(8)),
        0x2bf170c: (0x71000508, countdown(8)), 0x2bf1d28: (0x71000508, countdown(8)),
        0x2bf10b4: (0x71000508, countdown(8)), 0x2bf4f70: (0x71000508, countdown(8)),
        0x2bf6ac0: (0x71000508, countdown(8)), 0x2c05404: (0x71000508, countdown(8)),
        0x2c058b0: (0x71000508, countdown(8)), 0x2c09088: (0x71000508, countdown(8)),
        0x2c1dd84: (0x71000508, countdown(8)), 0x2c289a4: (0x71000508, countdown(8)),
        0x2bed2e4: (0x71000508, countdown(8)), 0x24daf04: (0x71000508, countdown(8)),
        0x284af14: (0x71000508, countdown(8)), 0x120ccd4: (0x71000508, countdown_once(8)),
        0x163b660: (0x71000508, countdown(8)), 0x16de4b8: (0x71000508, countdown(8)),
        0x16e7708: (0x71000508, countdown(8)), 0x1a9ca64: (0x71000508, countdown_once(8)),
        0x1a9ca70: (0x71000508, countdown_once(8)), 0x1b284cc: (0x71000508, countdown_once(8)),
        0x1bd993c: (0x71000508, countdown_once(8)), 0x1e77934: (0x71000508, countdown(8)),
        0x1f5560c: (0x71000508, countdown_once(8)), 0x28bc594: (0x71000508, countdown_once(8)),
        0x2c1e4c8: (0x71000509, countdown(9, 8)), 0x2a896c4: (0x71000509, countdown(9, 8)),
        0x2af5014: (0x71000509, countdown(9, 8)), 0x122864c: (0x71000509, pulse(set_reg(0, 9, 'subs32(c, (uint32_t)c->x[8], P | !(uint32_t)c->x[8])'))),
        0x1e02aec: (0x71000529, countdown(9)), 0x2960768: (0x710005ad, countdown(13)),
        # More of them, whose store is not after the step but at the other end of its branch, or in another state of the
        # same screen: +0x5c4 of main+0x2c1dc90
        0x2c1dd58: (0x71000508, countdown(8)), 0x2c1ddc4: (0x71000508, countdown(8)),
        0x2c1ded0: (0x71000508, countdown(8)), 0x2c1df0c: (0x71000508, countdown(8)),
        0x2c1e000: (0x71000508, countdown(8)), 0x2c1e374: (0x71000508, countdown(8)),
        0x2c1e3f0: (0x71000508, countdown(8)), 0x2c1e408: (0x71000508, countdown(8)),
        # +0x598 of main+0x2c05350 and 0x2c087f0
        0x2c0547c: (0x71000508, countdown(8)), 0x2c05654: (0x71000508, countdown(8)),
        0x2c057c0: (0x71000508, countdown(8)), 0x2c05840: (0x71000508, countdown(8)),
        0x2c08830: (0x71000508, countdown(8)),
        # +0x5ac of main+0x2bf4dd0, 0x2bf6800 and 0x2bf6b10; +0x560 of 0x2bf0fb0; +0x558 of 0x2bed220; +0xe8 of 0x1f552b0
        0x2bf4e00: (0x71000508, countdown(8)), 0x2bf4ea4: (0x71000508, countdown(8)),
        0x2bf6850: (0x71000508, countdown(8)), 0x2bf6b50: (0x71000508, countdown(8)),
        0x2bf14cc: (0x71000508, countdown(8)), 0x2bed460: (0x71000508, countdown(8)),
        0x2bed6d4: (0x71000508, countdown(8)), 0x2bed7f0: (0x71000508, countdown(8)),
        0x1f554bc: (0x71000508, countdown(8)),
        # Oatchi, main+0x13e6150: +0x2104, +0x21d8 and +0x3268; +0x794 of main+0x15a6dd0; main+0x21957a0; main+0x1610840
        0x13e67c0: (0x71000508, countdown(8)), 0x13e71bc: (0x71000508, countdown(8)),
        0x13e7b40: (0x71000508, countdown(8)), 0x15aac48: (0x71000508, countdown(8)),
        0x2195ab4: (0x71000508, countdown(8)), 0x1610878: (0x71000528, countdown(8, 9)),
        # +0x444, which main+0x239a5f0 and 0x27d1020 wait for. The code after goes on in every frame once it is 0
        0x239a6d0: (0x71000509, pulse(set_reg(0, 9, 'subs32(c, (uint32_t)c->x[8], P | !(uint32_t)c->x[8])'))),
        0x27d11ac: (0x71000509, pulse(set_reg(0, 9, 'subs32(c, (uint32_t)c->x[8], P | !(uint32_t)c->x[8])'))),
        # Countdowns that act when they reach 0
        0x27e2774: (0x71000508, countdown_once(8)), 0x285fa44: (0x71000508, countdown_once(8)),
        0x285fa98: (0x71000508, countdown_once(8)), 0x2a5bcc0: (0x71000508, countdown_once(8)),
        0x2a7e068: (0x71000508, countdown_once(8)), 0x2a86be4: (0x71000508, countdown_once(8)),
        0x2af17c4: (0x71000508, countdown_once(8)), 0x2860014: (0x71000508, countdown_once(8)),
        0x2d06fb4: (0x71000508, countdown_once(8)), 0x1478880: (0x71000508, countdown_once(8)),
        0x14788d0: (0x71000508, countdown_once(8)), 0x16b9ce8: (0x71000508, countdown_once(8)),
        0x2b941ec: (0x71000508, countdown_once(8)), 0x2c284e0: (0x71000508, countdown_once(8)),
        # A thrown Pikmin, main+0x174a780 (+0x50); main+0x16b87f0 (+0xd8); main+0x2077eb0 (+0x50 and +0x54)
        0x174a7dc: (0x71000508, countdown_once(8)), 0x16b88dc: (0x71000508, countdown_once(8)),
        0x2077edc: (0x71000508, countdown_once(8)), 0x2077ee8: (0x71000508, countdown_once(8)),
        # Not here, as they count uses and not frames: main+0x1bae8d0, which lets go of a lock (+0x504) that 116 places take,
        # main+0x20676a0, whose +0xac goes up and down again around one round of a list, and main+0x1c46350, which takes one
        # off a stock (+0x120) that main+0x1c488e0 fills up again to its limit (+0xd8)
        # sub of a count that is tested before it
        0x247d280: (0x51000508, count(8, '-')), 0x1e958c0: (0x51000508, count(8, '-')),
        0x1e99160: (0x51000508, count(8, '-')),
        0x12de5c0: (0x51000508, count(8, '-')),
        0x16a77ac: (0x51000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] - P'))),
        0x1cc89f8: (0x5100052a, pulse(set_reg(0, 10, '(uint32_t)c->x[9] - P'))),
        # main+0x1726e40 makes one thing in each frame while its count lasts: subs w8, w8, #1, below 0 in a frame
        # without the pulse
        0x1726f40: (0x71000508, pulse(set_reg(0, 8, 'subs32(c, P ? (uint32_t)c->x[8] : 0, 1)'))),
        # main+0xe4e1e0: add w8, w9, #1, and str w8, [x20, #0x1fe0] before cbnz w8, which acts at a count of 0: once
        0xe4f47c: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0xe4f484: (0xb91fe288, pulse('ST32(c->x[20] + 0x1fe0, (uint32_t)c->x[8]); ' + set_reg(0, 8, 'P ? (uint32_t)c->x[8] : 1'))),
        # main+0xe4a3f0, the same count in another state: add w9, w8, #1; and sub w8, w8, #1, a wait that is over at 0
        0xe4c388: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0xe4ab90: (0x51000508, count(8, '-')),
        # main+0x2190ec0 passes the turn of who may search or cast a ray this frame, +0x2d0, +0x2f8 and +0x320 of the
        # game's context. A creature compares the first and the last with its own number in every frame, so they pass
        # with the pulse, and in a frame without it bit 30 is set, which makes it nobody's turn. A wait for +0x2f8 ends
        # at the first match: only the count of frames before it passes, +0x314
        0x219175c: (0xb942d268, set_reg(0, 8, 'LD32(c->x[19] + 0x2d0) & 0xbfffffff')),
        0x2191764: (0x11000508, count(8)),
        0x2191774: (0xb902d268, pulse('ST32(c->x[19] + 0x2d0, (uint32_t)c->x[8] | (P ? 0 : 0x40000000));')),
        0x21918e0: (0x11000508, count(8)),
        0x21918e8: (0xb9432268, set_reg(0, 8, 'LD32(c->x[19] + 0x320) & 0xbfffffff')),
        0x21918f0: (0x11000508, count(8)),
        0x21918fc: (0xb9032268, pulse('ST32(c->x[19] + 0x320, (uint32_t)c->x[8] | (P ? 0 : 0x40000000));')),
        # main+0x290c5c0, a screen's steps: fmov s1, #-1, what a wait in frames goes up by, kept as a whole number
        0x290c840: (0x1e3e1001, pulse('VSET(1, P ? 0xbf800000u : 0);')),
        # main+0x169ce00: fmov s0, #30, the speed that covers a way in one frame
        0x169d15c: (0x1e27d000, frame(THIRTIETHS, '1.0f', f'VSET(0, {bits("30 / N")});')),
        # main+0x1b27c40, one that falls slowly: fmul v9.2s, v9.2s, v1.2s and fmul s0, s8, s0, what each frame leaves of its
        # velocity, across and down
        0x1b27ccc: (0x2e21dd29, '{ uint32_t rt_frame_keep_bits(float k); uint64_t V = VGET(9), K = VGET(1), R = 0; '
                                'for (int i = 0; i < 64; i += 32) { '
                                f'float k = {as_float("rt_frame_keep_bits(" + as_float("K >> i") + ")")}; '
                                f'R |= (uint64_t){bits(as_float("V >> i") + " * k")} << i; }} VSET(9, R); }}'),
        0x1b27cd4: (0x1e200900, frame(KEEP, sreg(0), f'VSET(0, {bits(f"{sreg(8)} * N")});')),
        # main+0xe15fd0, an AI task that gives up after a number of frames without getting nearer: add w9, w9, #1
        0xe164e8: (0x11000529, count(9)),
        # main+0x49a7600 and main+0x501d9b0, the tick of a level sequence and of its player: ldr d1, FApp::FixedDeltaTime,
        # which the game's cutscenes step by instead of the frame's delta
        0x49a761c: (0xfd47ed21, SEQUENCE_STEP),
        0x501d9cc: (0xfd47ed21, SEQUENCE_STEP),
        # Root motion: fdiv, the way of an animation step as a speed (1 / s8). The step was the last frame's, and s8 is the
        # delta of this one. main+0x1ba3670 is the shared one, the others are states that do the same themselves
        # (main+0x163a1b0, 0x1685550 twice, 0x1695020 twice, 0x16e3360) and a component (main+0x1b13200).
        0x1ba36f0: root_speed(0x1e281842, 2, 2),
        0x163a20c: root_speed(0x1e281842, 2, 2),
        0x1685800: root_speed(0x1e281842, 2, 2), 0x1685b3c: root_speed(0x1e281842, 2, 2),
        0x1695998: root_speed(0x1e281842, 2, 2), 0x1695bf8: root_speed(0x1e281842, 2, 2),
        0x16e33e4: root_speed(0x1e281962, 2, 11),
        0x1b132a8: root_speed(0x1e28192e, 14, 9),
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
