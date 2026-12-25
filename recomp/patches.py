"""Instructions of the game that the generator lifts as other C: fixes for game code that the runtime cannot reach.

rt_dispatch_reroute (runtime/dispatch.c) only catches indirect calls, so a fix inside a function the game calls with
`bl` has to change the lifted code itself. Each patch names a module, the instruction's offset in it, the word the
generator expects there, and the C to emit instead (written with recomp/lifter.py set_reg and the V register macros
of runtime/simd.h, like the lifter's own output). A word that differs (another build of the game) is lifted as it
is, so a patch only applies to the build it was written for; recomp/gen.py says how many did not. The offsets are
v2.0.1's: tools/port_addresses.py finds them again in another version.

This file is not part of recomp/gen.py generator_key: the patches inside a chunk's functions go into that chunk's
key (chunk_patches), so a change here lifts only the chunks it touches.

Frame step (Pikmin 4 v2.0.1, issue 9): the game is written for a fixed 30 fps (runtime/frame_rate.c), and some of
its movement code takes 1/30 s (the float at main+0x7f8adbc, or built with movz/movk) for the length of a frame. Each
of these loads takes runtime/frame_rate.c rt_frame_step_bits instead: the frame's delta above 30 fps, exactly 1/30
at it, so the 30 fps game is unchanged.

- main+0x1a60f30, a virtual of the Pikmin's movement that gets the frame's delta: a stuck check. It compares how far
  the Pikmin got along its path this frame with 0.66 * speed * 1/30; below that its stuck time (+0x610 of the
  movement component) goes up by 1/30, above it down by 1/60 (the float at main+0x7f8a85c). At 60 fps a Pikmin
  walking freely covers speed / 60, always under the threshold, so every walking Pikmin counted as stuck and the
  Pikmin fell behind the captain. The threshold and the step take the frame's step, the 1/60 half of it.
- main+0x1a5faa0, called from it: a second stuck time that goes up by 1/30 per frame while the Pikmin moves less
  than 0.1 * speed * 1/30.
- main+0xd9e760, called from the Pikmin's AI (main+0x136e520 and others): puts a Pikmin's move target at most
  speed * 1/30 along the way, one frame of travel.

The jump onto Oatchi (issue 26) is a state of the Pikmin and the captain (vtable main+0x89bfc18) that adds its own
gravity: its enter and each of its updates call main+0x16d5040, which only this state uses. The launch comes from a
solver that works in seconds (main+0x177f890), so at 60 fps, with the gravity of two 30 fps frames in the time of one,
the jump was half as high and a third as long. Onto a standing Oatchi it still ended on his back, where the state puts
the jumper in one frame from wherever it is; onto a running one it often fell short and had to be tried again.
- main+0x16d5154 loads -980 / 30, one frame of gravity: it takes -980 * the frame's step, at most 1/30 s as in PhysX
  (runtime/frame_rate.c rt_physics_step_bits).
- main+0x16d50f8 loads 30, which makes a speed of the way Oatchi went in the last frame, for the jump to follow: it
  takes 1 / that frame's step (runtime/frame_rate.c rt_frame_rate_bits).
The winged Pikmin's version of the state (main+0x16d6d70) does both with the frame's delta already.

Frame counters: many waits of the game are a number of updates or physics frames, 30 a second as it was written, so at
60 fps they were half as long. The shared counters step by runtime/frame_rate.c rt_frame_pulse instead of 1; it is 1 in
30 frames per second of game time, 0 in the others and always 1 at 30 fps.
- main+0xe391a0 runs an AI state's update and counts the updates in state+0xc8, which starts at -1. The first two always
  count, as states do things at 0 and at 1, and the later ones take the pulse (runtime/frame_rate.c rt_state_count).
- main+0x219aa00, after the physics of a frame, counts the frames since an actor touched the ground (+0x1cd8, "on the
  ground" is less than 3) or anything (+0x1888) and counts +0x188c and +0x1ce0 down. main+0x1ba6340 counts movement
  steps without a contact (+0x13f4, +0x141c), main+0x1b9da20 counts +0x27ec down, main+0x1ba9ee0 +0x500.
- Three of the countdowns branch on the flags of their subtraction, and store the result where they branch to. The
  subtraction stays and the store puts the 1 back when there is no pulse, so the branch goes as before.
- A count now keeps its value for some frames. Nearly all code that reads one asks whether it has reached a number,
  which is still right. Three functions do something once, at a state count of 10 (main+0x111cb40, 0x1a34d90,
  0x1861a40), and main+0xfdf830 whenever it is a multiple of a parameter: they see their number only in a frame with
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
"1280x720w" handheld, set by the engine's Switch code). Its sink, main+0x5b5c900, parses the cvar, compares the
result with GSystemResolution (ResX, ResY, WindowMode, bForceRefresh at main+0xa03e980), and on a change stores it
there and resizes the game viewport's frame (GEngine->GameViewport->ViewportFrame->ResizeFrame), which makes the
window images and the screen-sized targets at that size. The parsed width goes through runtime/gfx_res.c
rt_game_width, which widens a 16:9 resolution to PLUCKOMP_GAME_ASPECT, so the game renders, frames its camera and
lays out its HUD for a wider screen. The patches here declare their functions themselves: a prototype in
runtime/cpu.h would recompile every generated chunk.

Pikmin 4's cameras constrain their view to 16:9 (FMinimalViewInfo bConstrainAspectRatio, bit 0 of +0x30, with
AspectRatio at +0x2c and FOV at +0x18, from the engine's reflection data), so on a wider viewport the engine draws the
scene in a 16:9 rectangle with black bars beside it. FMinimalViewInfo::CalculateProjectionMatrixGivenView,
main+0x5282f10, takes that constrained path: it fits a rectangle of AspectRatio into the view (main+0x5b58320) and
builds the projection from FOV and AspectRatio. Its three loads take runtime/gfx_res.c rt_view_aspect_bits and
rt_view_fov_bits instead, which, for a 16:9 perspective view in a wider game, give the game's shape and the
horizontal FOV that keeps the vertical one: the scene fills the screen and shows more to the sides (Hor+). Views
of another shape, orthographic ones and a 16:9 game are unchanged.

Some of the game's widgets lay a bar 1920 units wide (the console screen's width) across a full-screen canvas,
placed at its left edge, centre or right edge, as the button bar of the "Load rescue file now?" dialog; on a wider
screen it leaves a gap. UCanvasPanelSlot::SynchronizeProperties, main+0x4c7a470, hands the slot's LayoutData (FAnchorData at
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


SEQUENCE_STEP = '{ uint64_t rt_sequence_step_bits(uint64_t fixed); VSET(1, rt_sequence_step_bits(LD64(c->x[9] + 0xf70))); }'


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
        # v2.0.1 CAkVPLSrcCbxNode::ComputeVolumeRays, str s0, [x19, #0x10]. Scale the freshly
        # calculated linear source gain before UpdateConnections distributes it to dry and auxiliary paths.
        0xd6dd4: (0xbd001260, '{ uint32_t rt_wwise_gain(uint64_t ctx, uint32_t gain); '
                              'ST32(c->x[19] + 0x10, rt_wwise_gain(c->x[20], (uint32_t)VGET(0))); }'),
        # main+0x1a60f30: ldr s0, [x8, #0xdbc], the threshold's and the stuck time's step
        0x1a612c8: (0xbd4dbd00, f'VSET(0, (uint32_t){step()});'),
        # main+0x1a60f30: ldr s0, [x8, #0x85c], -1/60 off the stuck time while the Pikmin gets on
        0x1a612ec: (0xbd485d00, f'VSET(0, (uint32_t){step(-0.5)});'),
        # main+0x1a5faa0: ldr s2, [x8, #0xdbc], the threshold's step
        0x1a5fb64: (0xbd4dbd02, f'VSET(2, (uint32_t){step()});'),
        # main+0x1a5faa0: ldr s1, [x8, #0xdbc], the stuck time's step
        0x1a5fb98: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        # main+0xd9e760: ldr s1, [x8, #0xdbc], the comparison speed * step
        0xd9ea6c: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        # main+0xd9e760: movk w8, #0x3d08, lsl #16 after movz w8, #0x8889, the step itself
        0xd9ea80: (0x72a7a108, set_reg(0, 8, step())),
        # main+0x16d5040: mov w11, #0x41efffff, frames per second, for Oatchi's speed
        0x16d50f8: (0x12b7c20b, '{ uint32_t rt_frame_rate_bits(void); ' + set_reg(0, 11, 'rt_frame_rate_bits()') + ' }'),
        # main+0x16d5040: ldr s3, [x11, #0x478], one frame of gravity
        0x16d5154: (0xbd447963, '{ uint32_t rt_physics_step_bits(float scale); VSET(3, (uint32_t)rt_physics_step_bits(-980.0f)); }'),
        # main+0xe391a0: add w8, w8, #1, the count of updates of the AI state at x0
        0xe391c0: (0x11000508, '{ uint32_t rt_state_count(uint64_t state, uint32_t count); '
                               + set_reg(0, 8, 'rt_state_count(c->x[0], (uint32_t)c->x[8])') + ' }'),
        # main+0x219aa00: add w0, w0, #1, physics frames since ground contact
        0x219aad8: (0x11000400, count(0)),
        # main+0x219aa00: add w1, w1, #1, physics frames since any contact
        0x219aafc: (0x11000421, count(1)),
        # main+0x219aa00: strb wzr, [x18, x12] with x12 0x1840, the note of a contact with the ground: gone after 1/30 s
        0x219ab04: (0x382c6a5f, '{ uint32_t rt_contact_age(uint32_t age); uint64_t A = c->x[18] + 0x1840; '
                                'ST8(A, rt_contact_age(LD8(A))); }'),
        # main+0x219aa00: str w0, [x18, #0x188c] and str w0, [x18, #0x1ce0], two countdowns
        0x219b840: (0xb9188e40, store_countdown(0, 18, 0x188c)),
        0x219abd0: (0xb91ce240, store_countdown(0, 18, 0x1ce0)),
        # main+0x1ba6340: add w8, w8, #1, steps without a contact, twice
        0x1ba653c: (0x11000508, count(8)),
        0x1ba6614: (0x11000508, count(8)),
        # main+0x1b9da20: sub w8, w8, #1, the countdown +0x27ec
        0x1ba0358: (0x51000508, count(8, '-')),
        # main+0x1ba9ee0: str w8, [x19, #0x500], a countdown
        0x1baaaf4: (0xb9050268, store_countdown(8, 19, 0x500)),
        # main+0x111cb40, 0x1a34d90 and 0x1861a40: the state's count, compared with 10
        0x111cc48: (0xb940ca68, count_once(8, 19)),
        0x1a34da4: (0xb940c808, count_once(8, 0)),
        0x1861a4c: (0xb940c808, count_once(8, 0)),
        # main+0xfdf830: msub w8, w10, w9, w8, the state's count modulo a parameter, 0 when it is time
        0xfdf880: (0x1b09a148, pulse(set_reg(0, 8, '((uint32_t)c->x[8] - (uint32_t)c->x[10] * (uint32_t)c->x[9]) | (P ^ 1)'))),
        # The main state of the Pikmin, the captain and Oatchi, main+0x13723e0: ldr s1, [x8, #0xee8], -1/30 off +0x1f0 and
        # +0x1f4; ldr s1, [x8, #0xdbc], 1/30 onto +0x1c8 twice, +0x1e8 and +0x1f4
        0x1372f38: (0xbd4ee901, f'VSET(1, (uint32_t){step(-1)});'),
        0x1372f58: (0xbd4ee901, f'VSET(1, (uint32_t){step(-1)});'),
        0x1372ff4: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        0x13730cc: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        0x1377654: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        0x1377b3c: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        # main+0x13723e0: ldr s1, [x9, #0x840], the square of the way in a frame below which an actor is stuck
        0x1377b80: (0xbd484121, moved_squared(1, as_float('LD32(c->x[9] + 0x840)'))),
        # main+0x136e520, walking to a goal: fmov s0, #2.0, the same for the goal, near which the walk then ends
        0x136e674: (0x1e201000, moved_squared(0, '2.0f')),
        # main+0x1388a50: ldr s0, [x9, #0xc5c], the same for one that stands, and fmov s3, #30.0 for its speed
        0x1388b40: (0xbd4c5d20, moved_squared(0, as_float('LD32(c->x[9] + 0xc5c)'))),
        0x1388cd4: (0x1e27d003, moved('VSET(3, B);')),
        # main+0x1525740: fmov s1, #10.0, twice, the same for an actor to look at
        0x1526c48: (0x1e249001, moved_squared(1, '10.0f')),
        0x15270d4: (0x1e249001, moved_squared(1, '10.0f')),
        # main+0x1356580: scvtf s3, s3, how many frames ahead of another actor to aim
        0x1356974: (0x5e21d863, moved(f'VSET(3, {bits("(float)(int32_t)(uint32_t)VGET(3) * (R / 30)")});')),
        # main+0x174a7a0, a thrown Pikmin: fmov v0.2s, #30.0 and fmov s8, #30.0, its speed from its way in a frame
        0x174d014: (0x0f01f7c0, moved('VSET(0, (uint64_t)B << 32 | B);')),
        0x174d034: (0x1e27d008, moved('VSET(8, B);')),
        # subs w8, w8, #1, a countdown of what the state looks at (+0x28 of it)
        0x1374940: (0x71000508, countdown(8)),
        # main+0x1369f00, the Pikmin's part of it: ldr s1, [x8, #0xdbc], 1/30 onto a timer
        0x136a184: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        0x136a618: (0xbd4dbd01, f'VSET(1, (uint32_t){step()});'),
        # main+0x174a7a0: movk w8, #0x3d08, lsl #16, one frame of the way to where the Pikmin will be
        0x174dbc0: (0x72a7a108, frame(PHYSICS_STEP, '1.0f', set_reg(0, 8, 'B'))),
        # add w9, w8, #1, frames with the target unmoved, and add w8, w8, #1
        0x174aaec: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x174c3f8: (0x11000508, count(8)),
        # main+0x1a65330, walking: ldr s3, [x8], the part of the way to the new speed and velocity
        0x1a6541c: (0xbd400103, frame_load(3, BLEND, '(uint32_t)LD32(c->x[8])')),
        # fadd s2, s3, s2, what a speed goes up by in a frame
        0x1a6774c: (0x1e222862, frame_add(2, 3, sreg(2))),
        # main+0x1a64180, the walking speed's two other curves: fmov s1, #1 and fadd s0, s0, s11 (1)
        0x1a6425c: (0x1e2e1001, frame_load(1, THIRTIETHS, '1.0f')),
        0x1a642d0: (0x1e2b2800, frame_add(0, 0, sreg(11))),
        # main+0x1a6a040, rising: fmul s1, s1, s2, the same part of the way to the new speed
        0x1a6a138: (0x1e220821, frame(BLEND, '(uint32_t)VGET(1)', f'VSET(1, {bits(f"N * {sreg(2)}")});')),
        # main+0x1ba8f20, every actor: subs w9, w8, #1 and twice subs w9, w9, #1, how long ago it stood on the ground
        # (a walk ends when that is over) and two more, and add w8, w8, #1, for how long it has
        0x1ba93a0: (0x71000509, countdown(9, 8)),
        0x1ba93b4: (0x71000529, countdown(9)),
        0x1ba93c4: (0x71000529, countdown(9)),
        0x1ba93e4: (0x11000508, count(8)),
        # main+0x1ba7460: subs w9, w9, #1, a countdown that acts at 0
        0x1ba7bd0: (0x71000529, countdown_once(9)),
        # main+0x1a72b60, following a path: subs w8, w8, #1, a countdown that acts at 0
        0x1a72e40: (0x71000508, countdown_once(8)),
        # main+0x1a74e00, following a path: add w9, w8, #1, frames going away from the goal, of 30
        0x1a752bc: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        # main+0x1ad3af0, the captain: subs w9, w9, #1, how long after moving it counts as moving, of 30 frames (what
        # follows it stops when that is over), and ldr s1, [x8, #0xee8], a timer
        0x1ad57a0: (0x71000529, countdown_once(9)),
        0x1ad41a4: (0xbd4ee901, f'VSET(1, (uint32_t){step(-1)});'),
        # main+0xddfdc0: sub w8, w8, #1, a random wait in frames that starts again when it is over
        0xddfe20: (0x51000508, count(8, '-')),
        # main+0x14005f0, Oatchi's jump: ldr s13 and ldr s2, how its velocity goes over to the one the stick asks for; ldr
        # s12, ldr s11 and ldr s0, the part of the way he turns to it and gets upright
        0x1400ad0: (0xbd5c4ead, frame_load(13, MIX, 'LD32(c->x[21] + 0x1c48), LD32(c->x[21] + 0x1c4c), 0')),
        0x1400b20: (0xbd5c4aa2, frame_load(2, MIX, 'LD32(c->x[21] + 0x1c48), LD32(c->x[21] + 0x1c4c), 1')),
        0x1400e98: (0xbd5c62ac, frame_load(12, BLEND, '(uint32_t)LD32(c->x[21] + 0x1c60)')),
        0x1401c28: (0xbd5c62ab, frame_load(11, BLEND, '(uint32_t)LD32(c->x[21] + 0x1c60)')),
        0x1400f8c: (0xbd5c66a0, frame_load(0, BLEND, '(uint32_t)LD32(c->x[21] + 0x1c64)')),
        # main+0x13e6170, Oatchi: ldr s0, [x19, #0x1954], the part of the way of a color
        0x13e76a4: (0xbd595660, frame_load(0, BLEND, '(uint32_t)LD32(c->x[19] + 0x1954)')),
        # main+0xe65f40, a captain's movement: ldp s0, s1, [x19, #0xfc], s1 the part of the way to a new direction
        0xe661e8: (0x2d5f8660, frame(BLEND, '(uint32_t)LD32(c->x[19] + 0x100)',
                                     'VSET(0, (uint32_t)LD32(c->x[19] + 0xfc)); VSET(1, B);')),
        # main+0x15a43c0, all three: movk w9, #0x3f78, lsl #16 and a load, 0.97 of what turns them
        0x15a4918: (0x72a7ef09, frame(KEEP, '0.97f', set_reg(0, 9, 'B'))),
        0x15a4938: (0xbd421962, frame_load(2, KEEP, '0.97f')),
        # main+0x174a7a0, a thrown Pikmin that homes in: mov v13.16b, v4.16b and ldr q4, [sp, #0x70], the part of the way
        # it turns to its target, and ldr s1, [x24, #0x7a0], the most it turns in a frame
        0x174b25c: (0x4ea41c8d, frame_load(13, BLEND, '(uint32_t)VGET(4)')),
        0x174b664: (0x3dc01fe4, frame_load(4, BLEND, '(uint32_t)LD32(c->sp + 0x70)')),
        0x174b2c0: (0xbd47a301, frame_load(1, THIRTIETHS, as_float('LD32(c->x[24] + 0x7a0)'))),
        # main+0x177d8b0 and main+0x177eb10, turning the head to something: ldr s0/s1/s2, [x19, #0x1c], the part of the
        # way, and ldr s2, [x19, #0x18], what its weight goes up by
        0x177dcf8: (0xbd401e60, frame_load(0, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177ddb0: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177e220: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177e2cc: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177eec8: (0xbd401e61, frame_load(1, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177ef80: (0xbd401e62, frame_load(2, BLEND, '(uint32_t)LD32(c->x[19] + 0x1c)')),
        0x177e800: (0xbd401a62, frame_load(2, THIRTIETHS, as_float('LD32(c->x[19] + 0x18)'))),
        0x177f0b8: (0xbd401a62, frame_load(2, THIRTIETHS, as_float('LD32(c->x[19] + 0x18)'))),
        # main+0x1a6a520, standing: ldr s1, [x9], what is left of the velocity
        0x1a6a758: (0xbd400121, frame_load(1, KEEP, as_float('LD32(c->x[9])'))),
        # main+0xe058e0, the captain under control: fadd s0, s0, s1 (-1), how long the last order holds, in frames
        0xe086a8: (0x1e212800, frame_add(0, 0, sreg(1))),
        # main+0x1a646e0, Oatchi in water: fadd s2, s2, s3, drag, and fadd s1, s1, s2, buoyancy or weight
        0x1a64790: (0x1e232842, frame_add(2, 2, sreg(3))),
        0x1a647d0: (0x1e222821, frame_add(1, 2, sreg(1))),
        # main+0x162fca0 and main+0xe0ca40: movk w8/w9, #0x3f66, lsl #16 and a load, 0.9 of the velocity
        0x162fd3c: (0x72a7ecc8, frame(KEEP, '0.9f', set_reg(0, 8, 'B'))),
        0x162fd54: (0xbd4c5902, frame_load(2, KEEP, '0.9f')),
        0xe0cc60: (0x72a7ecc9, frame(KEEP, '0.9f', set_reg(0, 9, 'B'))),
        0xe0cc78: (0xbd4c5921, frame_load(1, KEEP, '0.9f')),
        # main+0xe7e9c0, a captain: movk w9 and a load, the same, and main+0x16e96a0, a Pikmin: a load, 0.9 of a speed
        0xe7ea2c: (0x72a7ecc9, frame(KEEP, '0.9f', set_reg(0, 9, 'B'))),
        0xe7ea3c: (0xbd4c5922, frame_load(2, KEEP, '0.9f')),
        0x16e9914: (0xbd4c5901, frame_load(1, KEEP, '0.9f')),
        # main+0x1674ed0: ldr s5, [x11, #0x864], 0.3 of the angle left
        0x1675764: (0xbd486565, frame_load(5, BLEND, '(uint32_t)LD32(c->x[11] + 0x864)')),
        # main+0x169c530 and main+0x169c890: fadd s0, s0, s1 (1), counts of frames in floats
        0x169c544: (0x1e212800, frame_add(0, 0, sreg(1))),
        0x169c9e8: (0x1e212800, frame_add(0, 0, sreg(1))),
        # main+0x13d6c60 and main+0x13dbbb0: add w8, w8, #1 and add w9, w8, #1, +0x1fe0
        0x13d83a8: (0x11000508, count(8)),
        0x13dbcec: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        # main+0x141b000, Oatchi's component: subs w10, w10, #1, a countdown
        0x141b278: (0x7100054a, countdown(10)),
        # main+0x14d5ab0: ucvtf s0, w9 and sub w9, w9, #1, a countdown that is also how much is left of a movement
        0x14d5b0c: (0x1e230120, pulse(frame(PART, '', 'float part = N; ' + frame(
            THIRTIETHS, '1.0f', f'VSET(0, {bits("(float)((uint32_t)c->x[9] - P) - part + N")});')))),
        0x14d5b10: (0x51000529, count(9, '-')),
        # main+0x1701220: add w8, w8, #1, a count at whose 0 the movement starts, and scvtf s0, w8, how far it is
        0x1701304: (0x11000508, pulse(set_reg(0, 8, '(uint32_t)c->x[8] + ((uint32_t)c->x[8] ? P : 1)'))),
        0x1701310: (0x1e220100, frame(PART, '', f'VSET(0, {bits("(float)(int32_t)c->x[8] + N")});')),
        # Creatures. The part of the way x += (target - x) * k goes in a frame, loaded from the parameters: main+0xe51120
        # (ChappyControlComponent) three times, 0xe96f80, 0xf7e3d0, 0x10d5790, 0x1135880, 0x1180fb0, 0x1208300, 0x1258220,
        # 0x126c490 twice, 0x12b9550, 0x12d8230 four times, 0x131df80, 0x14d8e40, 0x14e6200 twice, 0x17dc0c0, 0x1807170 twice
        0xe51b78: frame_ldr(BLEND, 0xbd400321),
        0xe52fac: frame_ldr(BLEND, 0xbd471281),
        0xe52fc8: frame_ldr(BLEND, 0xbd471281),
        0xe9704c: frame_ldr(BLEND, 0xbd45e902),
        0xf7e428: frame_ldr(BLEND, 0xbd5bad02),
        0x10d589c: frame_ldr(BLEND, 0xbd41aa82),
        0x1135958: frame_ldr(BLEND, 0xbd422280),
        0x1181248: frame_ldr(BLEND, 0xbd45faa4),
        0x12085a0: frame_ldr(BLEND, 0xbd41e903),
        0x1258900: frame_ldr(BLEND, 0xbd400101),
        0x126c6dc: frame_ldr(BLEND, 0xbd431ac2),
        0x126c8fc: frame_ldr(BLEND, 0xbd431ac1),
        0x12b971c: frame_ldr(BLEND, 0xbd40fd02),
        0x12d83f4: frame_ldr(BLEND, 0xbd414f22),
        0x12d84a0: frame_ldr(BLEND, 0xbd414b21),
        0x12d8f54: frame_ldr(BLEND, 0xbd414f20),
        0x12d8fb8: frame_ldr(BLEND, 0xbd414f22),
        0x131dfd4: frame_ldr(BLEND, 0xbd45e902),
        0x14d8e8c: frame_ldr(BLEND, 0xbd405a60),
        0x14e62f4: frame_ldr(BLEND, 0xbd45e101),
        0x14e6668: frame_ldr(BLEND, 0xbd45e122),
        0x17dc240: frame_ldr(BLEND, 0xbd501d00),
        0x18074d4: frame_ldr(BLEND, 0xbd44ed23),
        0x18074f4: frame_ldr(BLEND, 0xbd408102),
        # main+0xf29830 and main+0x1350ad0: ldp s1, s2, the target and the part of the way
        0xf299d4: (0x2d590b21, frame(BLEND, '(uint32_t)LD32(c->x[25] + 0xcc)',
                                     'VSET(1, (uint32_t)LD32(c->x[25] + 0xc8)); VSET(2, B);')),
        0x1350ae8: (0x2d400901, frame(BLEND, '(uint32_t)LD32(c->x[8] + 4)',
                                      'VSET(1, (uint32_t)LD32(c->x[8])); VSET(2, B);')),
        # main+0xef1a00, 0x1128a80, 0x11881d0, 0x12b63c0: half of the way in a frame, movi, fmov or in s9
        0xef1cb8: (0x0f0167e4, both(4, BLEND, '0x3f000000u')),
        0xef1ce4: (0x1e2c1004, frame_load(4, BLEND, '0x3f000000u')),
        0x1128ed4: (0x0f0167e4, both(4, BLEND, '0x3f000000u')),
        0x1128edc: (0x1e290842, frame(BLEND, '(uint32_t)VGET(9)', f'VSET(2, {bits(f"{sreg(2)} * N")});')),
        0x1188290: (0x1e2c1002, frame_load(2, BLEND, '0x3f000000u')),
        0x12b648c: (0x1e2c1002, frame_load(2, BLEND, '0x3f000000u')),
        # main+0x111d550: movi v2.2s and fmov s3, half of the velocity is left
        0x111d664: (0x0f0167e2, both(2, KEEP, '0.5f')),
        0x111d66c: (0x1e2c1003, frame_load(3, KEEP, '0.5f')),
        # main+0x18b5040: movk w8, #0x3e19, lsl #16 and ldr s12, 0.15 of the way
        0x18b5120: (0x72a7c328, frame(BLEND, '0x3e19999au', set_reg(0, 8, 'B'))),
        0x18b512c: frame_ldr(BLEND, 0xbd47990c),
        # main+0xf5e530: fadd s2, s0, s1, the part of the way as a sum
        0xf5e5a4: (0x1e212802, frame(BLEND, bits(f'{sreg(0)} + {sreg(1)}'), 'VSET(2, B);')),
        # main+0x101e730 and main+0x101f800, where feet stand: ldr s0 twice and ldp s0, s8, and str d0, [sp] three times, the
        # parts of the way of three blends
        0x101e7e0: frame_ldr(BLEND, 0xbd400680),
        0x101e7f0: frame_ldr(BLEND, 0xbd400a80),
        0x101e7fc: (0x2d41a280, frame(BLEND, '(uint32_t)LD32(c->x[20] + 0xc)',
                                      'VSET(0, B); VSET(8, (uint32_t)LD32(c->x[20] + 0x10));')),
        0x101fcd0: (0xfd0003e0, frame(BLEND, '(uint32_t)VGET(0)', 'ST64(c->sp, (uint64_t)B);')),
        0x101fce4: (0xfd000be0, frame(BLEND, '(uint32_t)VGET(0)', 'ST64(c->sp + 0x10, (uint64_t)B);')),
        0x101fcf8: (0xfd0013e0, frame(BLEND, '(uint32_t)VGET(0)', 'ST64(c->sp + 0x20, (uint64_t)B);')),
        # Turning to something with main+0x10d61b0, a lerp of rotations by s0, from main+0x10d6000, 0x11b84f0 (twice),
        # 0x1515b50, 0x1517290 (ldr s0), 0x1128a80 and 0x1361470 (mov v0.16b, v9.16b)
        0x10d607c: frame_ldr(BLEND, 0xbd41caa0),
        0x11b89a8: frame_ldr(BLEND, 0xbd417e60),
        0x11b8cd4: frame_ldr(BLEND, 0xbd417a60),
        0x1515d0c: frame_ldr(BLEND, 0xbd4c5d00),
        0x151735c: frame_ldr(BLEND, 0xbd43e100),
        0x1128e98: (0x4ea91d20, frame_load(0, BLEND, '(uint32_t)VGET(9)')),
        0x13615ac: (0x4ea91d20, frame_load(0, BLEND, '(uint32_t)VGET(9)')),
        # main+0x1269430 too: ldr s10, the part, and fmov s1, #1.5, the most it turns in a frame
        0x126961c: frame_ldr(BLEND, 0xbd400aca),
        0x1269670: (0x1e2f1001, frame_load(1, THIRTIETHS, '1.5f')),
        # Walking, main+0x10d7e50, 0x13617b0 and 0x11b8fb0: the speed goes a part (0.1 or a parameter) of the way to the new
        # one, at most 2 or 66 in a frame, and the velocity that same part and then another part of it
        0x10d7eb0: (0x1e290800, frame(BLEND, '(uint32_t)VGET(9)', f'VSET(0, {bits(f"{sreg(0)} * N")});')),
        0x10d7ecc: (0x1e201001, frame_load(1, THIRTIETHS, '2.0f')),
        0x10d7f14: (0x72a7b988, frame(BLEND, '0x3dcccccdu', set_reg(0, 8, 'B'))),
        0x10d7f28: (0x1e290800, frame(BLEND, '(uint32_t)VGET(9)', f'VSET(0, {bits(f"{sreg(0)} * N")});')),
        0x10d7f3c: (0xbd4026c4, second_blend('0.1f', as_float('LD32(c->x[22] + 0x24)'), f'VSET(4, {bits("F")});')),
        0x13617e4: frame_ldr(BLEND, 0xbd4c5d01),
        0x1361810: frame_ldr(THIRTIETHS, 0xbd450d01),
        0x1361818: (0x72a7b988, frame(BLEND, '0x3dcccccdu', set_reg(0, 8, 'B'))),
        0x1361848: (0x72a7d548, second_blend('0.1f', '0.333f', set_reg(0, 8, bits('F')))),
        0x11b8ff8: (0x1e200840, frame(BLEND, '(uint32_t)VGET(2)', f'VSET(0, {bits(f"N * {sreg(0)}")});')),
        0x11b902c: (0x1e201001, frame_load(1, THIRTIETHS, '2.0f')),
        0x11b905c: (0x3dc003e2, frame_load(2, BLEND, '(uint32_t)LD32(c->sp)')),
        0x11b9078: (0x72a7d548, second_blend(as_float('LD32(c->sp)'), '0.333f', set_reg(0, 8, bits('F')))),
        0x11b9094: (0xbd48d502, second_blend(as_float('LD32(c->sp)'), '0.333f', f'VSET(2, {bits("F")});')),
        # main+0x13502d0, turning: fmul s9 and s10, the least and the most in a frame, fmul s0, s8, s0, the part of the angle
        # left, and fmul s0, s0, s1, the part of the way to that turn
        0x135032c: (0x1e200829, frame_load(9, THIRTIETHS, f'{sreg(1)} * {sreg(0)}')),
        0x1350330: (0x1e20084a, frame_load(10, THIRTIETHS, f'{sreg(2)} * {sreg(0)}')),
        0x1350338: (0x1e200900, frame(BLEND, '(uint32_t)VGET(0)', f'VSET(0, {bits(f"{sreg(8)} * N")});')),
        0x135038c: (0x1e210800, frame(BLEND, '(uint32_t)VGET(0)', f'VSET(0, {bits(f"N * {sreg(1)}")});')),
        # main+0x13514c0, in the air: fsub s1, s2 (1), s1, how much of the velocity is left
        0x1351730: (0x1e213841, frame_load(1, KEEP, f'{sreg(2)} - {sreg(1)}')),
        # main+0x127a2a0: fadd s0, s1, s0, the chance in each update that a creature shakes the Pikmin on it off
        0x127a394: (0x1e202820, frame(BLEND, bits(f'{sreg(1)} + {sreg(0)}'), 'VSET(0, B);')),
        # Counts of frames, in their states or parameters: main+0xe94220 and 0x1a34d90 (up)
        0xe94420: (0x11000508, count(8)),
        0x1a34e88: (0x11000508, count(8)),
        0x1a34f68: (0x11000508, count(8)),
        # main+0xe6dd00, 0xfcdac0, 0xfcf1c0 (down to 0)
        0xe6defc: (0x51000508, count(8, '-')),
        0xfcdae0: (0x51000529, count(9, '-')),
        0xfcf248: (0x51000508, count(8, '-')),
        # and with a branch when it is over: main+0xe6dd00, 0xe99090, 0x134b310, 0x153eac0, 0x1a34d90
        0xe6df14: (0x71000508, countdown(8)),
        0xe99094: (0x71000529, countdown(9)),
        0x134b378: (0x71000508, countdown(8)),
        0x153eaf4: (0x71000508, countdown(8)),
        0x1a35044: (0x71000508, countdown(8)),
        # main+0xd94000: ldr s1, -1/30 of the speed down, where the creature was a frame ago; main+0xf72ae0: ldr s0, 1/30, where
        # it will be in the next, to end at the nearest place; main+0x1ef0b80: ldr s1, -1/30 onto a timer
        0xd940cc: (0xbd4ee941, f'VSET(1, (uint32_t){step(-1)});'),
        0xf72c70: (0xbd4dbd00, f'VSET(0, (uint32_t){step()});'),
        0x1ef0dd4: (0xbd4ee921, f'VSET(1, (uint32_t){step(-1)});'),
        # main+0xe7bf80: fmov s0, #3.0, and main+0x1327f80: scvtf s3, s3, how many frames ahead the way in the last one goes
        0xe7c29c: (0x1e211000, moved(f'VSET(0, {bits("3 * (R / 30)")});')),
        0x1328194: (0x5e21d863, moved(f'VSET(3, {bits("(float)(int32_t)(uint32_t)VGET(3) * (R / 30)")});')),
        # Turns: the actor manager counts its frames (+0x2c0, in main+0x2184350), and a creature, Pikmin or captain looks for a
        # target only when that count leaves its remainder (+0x5e8) divided by its number of turns (+0x5e4). The turns came
        # round four times as often at 120 fps, so a creature that waits for one attacked up to 0.6 s sooner.
        0x2184878: (0x11000508, '{ uint32_t rt_turn_count_up(uint32_t count); '
                                + set_reg(0, 8, 'rt_turn_count_up((uint32_t)c->x[8])') + ' }'),
        0xe49474: turn_load(0xb942c129), 0xe4948c: turn_is(0x6b08013f),
        0xe9fb8c: turn_load(0xb942c14a), 0xe9fba4: turn_is(0x6b08015f),
        0xf1afec: turn_load(0xb942c14a), 0xf1b004: turn_is(0x6b08015f),
        0xf1b964: turn_load(0xb942c14a), 0xf1b97c: turn_is(0x6b08015f),
        0x12b98dc: turn_load(0xb942c14a), 0x12b98f4: turn_is(0x6b08015f),
        0x152aeec: turn_load(0xb942c16b), 0x152af04: turn_is(0x6b09017f),
        0x153de38: turn_load(0xb942c14a), 0x153de50: turn_is(0x6b09015f),
        0x15fb540: turn_load(0xb942c129), 0x15fb558: turn_is(0x6b08013f),
        0x160819c: turn_load(0xb942c12b), 0x16081b4: turn_is(0x6b08017f),
        0x1bdbd7c: turn_load(0xb942c14a), 0x1bdbd94: turn_is(0x6b08015f),
        # main+0xda79e0 rolls a new number each time the count is a multiple of a parameter.
        0xda7af4: turn_load(0xb942c129),
        0xda7b08: (0x1b0aa569, pulse(set_reg(0, 9, '((uint32_t)c->x[9] - (uint32_t)c->x[11] * (uint32_t)c->x[10]) | (P ^ 1)'))),
        # main+0x2195480 marks something an actor noticed with the count, and main+0x2182520 forgets it 90 later.
        0x2195498: turn_load(0xb942c108),
        0x21826d8: turn_load(0xb942c129),
        # main+0x537da30, FAnimUpdateRateParameters::SetTrailMode. The engine moves a character's animation on in every
        # frame whose number, shifted per character, its update rate (+4) divides: 1 to 4 by distance, and out of view the
        # rate at +0x18, which the game sets to 50. That is 1.7 s at 30 fps and 0.4 s at 120, and AI states wait for the end
        # of an animation or its events. Out of view the number goes up at the pulses only, a frame between two is
        # skipped, and so are the counts of skipped frames (+0x80, +0x84), which bring on an update when they reach the rate.
        # In view the rate stays one of frames: more frames then show finer movement, and the wait is 0.1 s at most.
        0x537daf4: (0x0b0a012c, out_of_view('uint32_t rt_frames_between(void); '
                                           + set_reg(0, 12, '(uint32_t)c->x[9] + (uint32_t)c->x[10]'
                                                            ' - (O ? rt_frames_between() : 0)'))),
        0x537db00: (0x1b0ab12e, out_of_view(set_reg(0, 14, '((uint32_t)c->x[12] - (uint32_t)c->x[9] * (uint32_t)c->x[10])'
                                                           ' | (O & (P ^ 1))'))),
        0x537db1c: (0x1b0bb1ad, out_of_view(set_reg(0, 13, '((uint32_t)c->x[12] - (uint32_t)c->x[13] * (uint32_t)c->x[11])'
                                                           ' | (O & (P ^ 1))'))),
        0x537db38: (0x1100058c, out_of_view(set_reg(0, 12, '(uint32_t)c->x[12] + (O ? P : 1)'))),
        0x537db4c: (0x110005ad, out_of_view(set_reg(0, 13, '(uint32_t)c->x[13] + (O ? P : 1)'))),
        # Camera, main+0x19f9410: what follows its target by a factor of each frame: the distance (+0xa20), the turn (a slerp
        # and +0xa28, one of four factors in s9), the place looked at (+0x840, +0xa08) and the FOV (+0x958). The factors of
        # the place are themselves smoothed (+0x87c, +0x880, +0x884), so they become the frame's where they are used and
        # stay in memory as the game has them.
        0x19f957c: frame_ldr(BLEND, 0xbd4a5660),
        0x19f95b8: frame_ldr(BLEND, 0xbd403b09), 0x19f9a18: (0xbd684e69, frame_load(9, BLEND, '(uint32_t)LD32(c->x[19] + 0x284c)')),
        0x19f9ae4: frame_ldr(BLEND, 0xbd403f09), 0x19f9c1c: frame_ldr(BLEND, 0xbd404309),
        0x19f9764: frame_ldr(BLEND, 0xbd487a61),
        0x19f9794: (0x0f819061, blend_reg(1, f'uint64_t T = (uint64_t)VGET(3); VSET(1, (uint64_t){bits(as_float("T >> 32") + " * N")}'
                                             f' << 32 | {bits(as_float("T") + " * N")});')),
        0x19f9798: (0x1e250800, blend_reg(0, f'VSET(0, {bits(f"N * {sreg(5)}")});')),
        0x19f97d4: frame_ldr(BLEND, 0xbd4c5d22),
        0x19f981c: (0x0f809060, blend_reg(0, f'uint64_t T = (uint64_t)VGET(3); VSET(0, (uint64_t){bits(as_float("T >> 32") + " * N")}'
                                             f' << 32 | {bits(as_float("T") + " * N")});')),
        0x19f9834: (0x1e220821, blend_reg(1, f'VSET(1, {bits(f"N * {sreg(2)}")});')),
        0x19f9868: frame_ldr(BLEND, 0xbd497260),
        # main+0x19fddc0, where the camera goes: ldr s3, 0.2, and movk w8, 0.2 for x and y, of the way to the place it
        # should be at; +0x2894, how far it is lifted over what is in its way, goes down by +0x2878 in every frame.
        0x19ff0ec: frame_ldr(BLEND, 0xbd45e903),
        0x19ff0f4: (0x72a7c988, frame(BLEND, '0x3e4ccccdu', set_reg(0, 8, 'B'))),
        0x19ff3c8: frame_ldr(THIRTIETHS, 0xbd687a62),
        # main+0x1b1e970, called there: ldr s2, 0.1. main+0x19f84b0: the fade of what is near the camera (+0x91c)
        0x1b1ea80: frame_ldr(BLEND, 0xbd4c5d02),
        0x19f8910: frame_ldr(BLEND, 0xbd685260), 0x19f8b20: frame_ldr(BLEND, 0xbd4c5d02),
        # main+0x19f3bf0: fmov s2 and s3, #0.5, and movi v3.2s, 0.5; fmul s0, s0, s2, the height of the ground
        0x19f3c7c: (0x1e2c1002, frame_load(2, BLEND, '0x3f000000u')),
        0x19f3cdc: (0x1e2c1003, frame_load(3, BLEND, '0x3f000000u')),
        0x19f3cf8: (0x0f0167e3, both(3, BLEND, '0x3f000000u')),
        0x19f525c: (0x1e220800, blend_reg(2, f'VSET(0, {bits(f"{sreg(0)} * N")});')),
        # main+0x19ed5a0: ldr s1, a limit for the way of the captain in the last frame (s0), which it takes as his speed and
        # smooths into +0x2dec by one of two factors, ldr s2, [x8]
        0x19f1b5c: (0xbd6df261, moved(f'VSET(0, {bits(f"{sreg(0)} * (R / 30)")}); VSET(1, (uint32_t)LD32(c->x[19] + 0x2df0));')),
        0x19f1cc0: frame_ldr(BLEND, 0xbd400102),
        # main+0x1cce4f0, the camera of the first person view: ldr s3 and ldr s1, [x20, x8]
        0x1cce6f8: (0xbc686a83, frame_load(3, BLEND, '(uint32_t)LD32(c->x[20] + c->x[8])')),
        0x1cce7a4: (0xbc686a81, frame_load(1, BLEND, '(uint32_t)LD32(c->x[20] + c->x[8])')),
        # main+0x1adf8d0, the size and height of the cursor's ring: ldr s0; main+0x1adf9e0: ldr s1, -1/30 onto its timer
        0x1adf95c: frame_ldr(BLEND, 0xbd424c00),
        0x1adfbf0: (0xbd4ee901, f'VSET(1, (uint32_t){step(-1)});'),
        # main+0x1a7bba0, the ground's normal under a character: ldr q4, [sp], 0.1
        0x1a7bd78: (0x3dc003e4, frame_load(4, BLEND, '(uint32_t)LD32(c->sp)')),
        # main+0x1b056d0 and main+0x1b065c0, the life gauge: ldr s9, [x19, x8] and ldr s8, [x0, x8]; main+0x2ef8f00 and
        # main+0x32ada20, values and places the UI and effects move to a target: ldr s2, and ldur d3 after s2, 0.01 or 0.02
        0x1b059c4: (0xbc686a69, frame_load(9, BLEND, '(uint32_t)LD32(c->x[19] + c->x[8])')),
        0x1b065ec: (0xbc686808, frame_load(8, BLEND, '(uint32_t)LD32(c->x[0] + c->x[8])')),
        0x2ef8f04: frame_ldr(BLEND, 0xbd460802),
        0x32adafc: (0xfc4b4263, 'VSET(3, LD64(c->x[19] + 0xb4)); ' + blend_reg(2, 'VSET(2, B);')),
        # Menus: animations whose place is a count of frames * a rate (main+0x259ae40, 0x259b060, two in 0x25a8250,
        # 0x2740c80), and one that goes round by 0.2 in every frame (main+0x260a620, ldr s1)
        0x259ae74: (0x11000508, count(8)), 0x259b098: (0x11000508, count(8)),
        0x25a8410: (0x11000529, count(9)), 0x25a8588: (0x11000508, count(8)),
        0x2740c88: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x260aa2c: frame_ldr(THIRTIETHS, 0xbd45e901),
        # More of them, found by their count being turned into a float: the add of the count by the pulse, and the scvtf
        # with the part of a pulse. These step the count before they use it: main+0x22c82e0 (two and a wait), 0x2745d50
        # and 0x274aa00 (each after a delay in frames), 0x2983af0, 0x2c86010, 0x2ca9ce0, 0x2cf04d0, 0x21a8880 (a number
        # that counts up); 0x2746ef0 draws by the count of 0x2745d50
        0x22c837c: (0x11000508, count(8)), 0x22c8384: (0x1e220100, place(0, 8)),
        0x22c83d0: (0x11000508, count(8)), 0x22c83d8: (0x1e220100, place(0, 8)),
        0x22c842c: (0x11000508, count(8)),
        0x2745d90: (0x11000508, count(8)),
        0x2745da8: (0x11000508, count(8)), 0x2745db0: (0x1e220100, place(0, 8)),
        0x2747048: (0x5e21d800, place(0)),
        0x274aa3c: (0x11000508, count(8)),
        0x274aa5c: (0x11000508, count(8)), 0x274aa60: (0x1e220100, place(0, 8)),
        0x2983b24: (0x11000508, count(8)), 0x2983b2c: (0x1e220100, place(0, 8)),
        0x2c86068: (0x11000508, count(8)), 0x2c86070: (0x1e220100, place(0, 8)),
        0x2ca9d10: (0x11000508, count(8)), 0x2ca9d18: (0x1e220100, place(0, 8)),
        0x2cf04f8: (0x11000508, count(8)), 0x2cf0500: (0x1e220100, place(0, 8)),
        0x21a8e14: (0x11000529, count(9)), 0x21a8e18: (0x1e220120, place(0, 9)),
        0x28b3cc0: (0x1100054a, count(10)), 0x28b3cc8: (0x1e220140, place(0, 10)),
        # These step it after: main+0x221c450, 0x22c8460, 0x2315860 (0x2315c20 its delay, over when the count is the
        # limit), 0x23b7730, 0x2469bc0, 0x246b910, 0x265a6f0, 0x273a9b0, 0x2740650, 0x27df1d0, 0x27e1a40 (only a wait),
        # 0x2e5b2c0
        0x221c4fc: (0x5e21d800, place_before(0)), 0x221c548: (0x11000508, count(8)),
        0x22c8490: (0x5e21d800, place_before(0)), 0x22c8500: (0x11000508, count(8)),
        0x2315970: (0x5e21d808, place_before(0) + ' VSET(8, (uint32_t)VGET(0));'),
        0x23159f8: (0x5e21d800, place_before(0)), 0x23159b8: (0x11000508, count(8)),
        0x2315c64: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x23b775c: (0x5e21d800, place_before(0)), 0x23b77c0: (0x11000508, count(8)),
        0x2469c84: (0x5e21d800, place_before(0)), 0x2469d50: (0x11000508, count(8)),
        0x246ba0c: (0x5e21d800, place_before(0)), 0x246bad0: (0x11000508, count(8)),
        0x265a7ec: (0x5e21d800, place_before(0)), 0x265a8b0: (0x11000508, count(8)),
        0x273a9d0: (0x1e220100, place_before(0, 8)), 0x273a9f0: (0x11000508, count(8)),
        0x2740678: (0x5e21d800, place_before(0)), 0x2740724: (0x11000508, count(8)),
        0x27df260: (0x5e21d800, place_before(0)), 0x27df2b0: (0x11000508, count(8)),
        0x27e27e0: (0x11000508, count(8)),
        0x2e5b450: (0x1e220100, place_before(0, 8)), 0x2e5b470: (0x11000508, count(8)),
        # main+0x240c6f0 in step 0: ldr w8, [x19, #0x698], a count that starts an animation while it is 0: once
        0x240c94c: (0xb9469a68, pulse(set_reg(0, 8, 'P ? LD32(c->x[19] + 0x698) : 1'))),
        # main+0x240c6f0 acts at three counts of its time line (+0x698), which it compares as floats: scvtf s0, w8, a
        # NaN in a frame without the pulse, so it acts once at each. scvtf s1, w8 at 0x240c7fc: the count less a start,
        # how far a movement is; +0x69c is that of another
        0x240c778: (0x1e220100, ONCE_AT), 0x240cb14: (0x1e220100, ONCE_AT), 0x240cd68: (0x1e220100, ONCE_AT),
        0x240c7a0: (0x11000508, count(8)), 0x240c7fc: (0x1e220101, place_before(1, 8)),
        0x240cd98: (0x5e21d821, place_before(1)), 0x240ce64: (0x11000508, count(8)),
        # main+0x298e970, 0x298ed80 and 0x298efe0, counts compared with limits; cmp w8, #1 for what the second does at 1
        0x298ed28: (0x11000508, count(8)), 0x298efa0: (0x11000508, count(8)), 0x298f1d8: (0x11000508, count(8)),
        0x298eda4: (0x7100051f, pulse('subs32(c, P ? (uint32_t)c->x[8] : 0, 1);')),
        # main+0x21f1e80, a list of items that moves by one, and its parts 0x21f8a60, 0x21f8b00 and 0x21f8d80. The last
        # two go from where an item is, not from where it began, so their fmul takes BLEND of how far the count is: s2,
        # and s1 before cmp w9, #1. main+0x25ad580 (w2 the count, s3 before mov w20, w1) and 0x25adde0 for 0x25a8250 the
        # same
        0x21f1ee4: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x21f1f90: (0x5e21d800, place(0)), 0x21f2120: (0x5e21d800, place(0)), 0x21f2244: (0x5e21d800, place(0)),
        0x21f2298: (0x5e21d800, place(0)), 0x21f2390: (0x5e21d800, place(0)), 0x21f23d8: (0x1e220120, place(0, 9)),
        0x21f8a8c: (0x5e21d800, place(0)), 0x21f8b40: (0x5e21d800, place(0)),
        0x21f8b7c: (0x1e220863, blend_reg(2, f'VSET(3, {bits(f"{sreg(3)} * N")});')),
        0x21f8b80: (0x1e220824, blend_reg(2, f'VSET(4, {bits(f"{sreg(1)} * N")});')),
        0x21f8bbc: (0x1e220863, blend_reg(2, f'VSET(3, {bits(f"{sreg(3)} * N")});')),
        0x21f8da8: (0x5e21d801, 'VSET(1, (uint32_t)VGET(0)); ' + place(1)),
        0x21f8dcc: (0x7100053f, blend_reg(1, 'VSET(1, B);') + ' subs32(c, (uint32_t)c->x[9], 1);'),
        0x25a8448: (0x11000529, count(9)), 0x25a8630: (0x11000529, count(9)),
        0x25ad5a8: (0x1e220041, place(1, 2)), 0x25ade04: (0x1e220041, place(1, 2)),
        0x25ad610: (0x2a0103f4, blend_reg(3, 'VSET(3, B);') + ' ' + set_reg(0, 20, '(uint32_t)c->x[1]')),
        # Countdowns in frames: main+0xd4a100, an affordance that gives up on who does not come (three), 0x1a212d0 and
        # 0x2068c30: subs w8, w8, #1 (w11 in the second), over below 0
        0xd4b27c: (0x71000508, countdown(8)), 0xd4b3f8: (0x7100056b, countdown(11)), 0xd4bde0: (0x71000508, countdown(8)),
        0x1a212fc: (0x71000508, countdown_once(8)), 0x2068e1c: (0x71000508, countdown(8)),
        # main+0x2746440 and 0x28b42f0 step the count after they have used it, and set it back to 0 at the end: csinc
        # w8, wzr, w8, ge
        0x2746780: (0x5e21d800, place_before(0)),
        0x2746848: (0x1a88a7e8, pulse(set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[8] + P'))),
        0x28b48ec: (0x5e21d800, place_before(0)),
        0x28b4a28: (0x1a88a7e8, pulse(set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[8] + P'))),
        # main+0x2322d50, 0x26462d0 and 0x2870360, counts that go round: the add, and the csel or csinc that takes the
        # count or 0. The first does something at a count of 0, so its two loads give 1 in a frame without the pulse
        0x2322dbc: (0xb9453269, pulse(set_reg(0, 9, 'P ? LD32(c->x[19] + 0x530) : 1'))),
        0x2322dcc: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x2322dd4: (0x1a88a7e8, set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[9]')),
        0x2322e0c: (0xb9453669, pulse(set_reg(0, 9, 'P ? LD32(c->x[19] + 0x534) : 1'))),
        0x2322e1c: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x2322e24: (0x1a88a7e8, set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[9]')),
        0x2646394: (0x11000508, count(8)), 0x26463ac: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x26463b4: (0x1a88d7e8, set_reg(0, 8, 'COND_LE(c) ? 0 : (uint32_t)c->x[9]')),
        0x28703c8: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x28703d0: (0x1a88a7e8, set_reg(0, 8, 'COND_GE(c) ? 0 : (uint32_t)c->x[9]')), 0x287041c: (0x11000508, count(8)),
        # Movements that step a count and then use it: add w8, w9, #1 and scvtf s0, w8. main+0x241a164 and 0x22d4840 use it first
        0x21eb614: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x2735cec: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x2751928: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x27b4bec: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x23efd0c: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))), 0x21eb624: (0x1e220100, place(0, 8)),
        0x2735cfc: (0x1e220100, place(0, 8)), 0x2751938: (0x1e220100, place(0, 8)),
        0x27b4bfc: (0x1e220100, place(0, 8)), 0x23efd1c: (0x1e220100, place(0, 8)),
        # main+0x22d4840, an item of a list: scvtf s2, w8, then the add
        0x22d48a8: (0x1e220102, place_before(2, 8)), 0x22d48ac: (0x11000508, count(8)),
        0x241a164: (0x1e220121, place_before(1, 9)),
        0x241a178: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        # Waits that count frames up to a limit
        0x21f11e8: (0x11000508, count(8)), 0x24eb3d0: (0x11000508, count(8)), 0x24e9880: (0x11000508, count(8)),
        0x27ca8cc: (0x11000508, count(8)), 0x242d374: (0x11000508, count(8)), 0x2c25650: (0x11000508, count(8)),
        0x2d6636c: (0x11000508, count(8)), 0x23f3a20: (0x11000508, count(8)), 0x1876e04: (0x11000508, count(8)),
        0x28ad0dc: (0x11000508, count(8)), 0x1873548: (0x11000508, count(8)), 0xef20e0: (0x11000508, count(8)),
        0x1a6a950: (0x11000508, count(8)), 0x1a6aa50: (0x11000508, count(8)), 0x1269a40: (0x11000508, count(8)),
        0x1ba3f08: (0x11000508, count(8)), 0x1ba3fe0: (0x11000508, count(8)), 0x2a78428: (0x11000529, count(9)),
        0x111a1a0: (0x11000529, count(9)), 0x16a95f8: (0x11000529, count(9)),
        0x186d988: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x27dcf94: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x27dd078: (0x11000508, count(8)),   # the same count in another state
        # main+0x27d0bc0, the same waits of another screen: +0x520 and +0x528; main+0x15a6df0: +0x13d4, up to +0x13d0
        0x27d0cb4: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))), 0x27d0eec: (0x11000508, count(8)),
        0x15ab164: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0x2e62c54: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x14d5238: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x151e3c4: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x173690c: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x1f62f24: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0x19f53dc: (0x1100054b, pulse(set_reg(0, 11, '(uint32_t)c->x[10] + P'))),
        # main+0x2c228f0, a list that shows one more item in each frame
        0x2c22914: (0x11000508, count(8)), 0x2c2296c: (0x11000529, count(9)),
        # Countdowns in frames, over below 0 or at 0 and below
        0x239bee8: (0x71000508, countdown(8)), 0x259ac24: (0x71000508, countdown(8)),
        0x25b5654: (0x71000508, countdown(8)), 0x2a88754: (0x71000508, countdown(8)),
        0x2a8906c: (0x71000508, countdown(8)), 0x2af3e34: (0x71000508, countdown(8)),
        0x2af49b4: (0x71000508, countdown(8)), 0x2bf0b20: (0x71000508, countdown(8)),
        0x2bf0ffc: (0x71000508, countdown(8)), 0x2bf1618: (0x71000508, countdown(8)),
        0x2bf09a4: (0x71000508, countdown(8)), 0x2bf4860: (0x71000508, countdown(8)),
        0x2bf63b0: (0x71000508, countdown(8)), 0x2c04cf4: (0x71000508, countdown(8)),
        0x2c051a0: (0x71000508, countdown(8)), 0x2c08978: (0x71000508, countdown(8)),
        0x2c1d674: (0x71000508, countdown(8)), 0x2c28294: (0x71000508, countdown(8)),
        0x2becbd4: (0x71000508, countdown(8)), 0x24daaa4: (0x71000508, countdown(8)),
        0x284aab4: (0x71000508, countdown(8)), 0x120ccf4: (0x71000508, countdown_once(8)),
        0x163b680: (0x71000508, countdown(8)), 0x16de4d8: (0x71000508, countdown(8)),
        0x16e7728: (0x71000508, countdown(8)), 0x1a9ca44: (0x71000508, countdown_once(8)),
        0x1a9ca50: (0x71000508, countdown_once(8)), 0x1b2848c: (0x71000508, countdown_once(8)),
        0x1bd98fc: (0x71000508, countdown_once(8)), 0x1e77ad4: (0x71000508, countdown(8)),
        0x1f557ac: (0x71000508, countdown_once(8)), 0x28bbe84: (0x71000508, countdown_once(8)),
        0x2c1ddb8: (0x71000509, countdown(9, 8)), 0x2a88fb4: (0x71000509, countdown(9, 8)),
        0x2af4904: (0x71000509, countdown(9, 8)), 0x122866c: (0x71000509, pulse(set_reg(0, 9, 'subs32(c, (uint32_t)c->x[8], P | !(uint32_t)c->x[8])'))),
        0x1e02aec: (0x71000529, countdown(9)), 0x2960058: (0x710005ad, countdown(13)),
        # More of them, whose store is not after the step but at the other end of its branch, or in another state of the
        # same screen: +0x5c4 of main+0x2c1d580
        0x2c1d648: (0x71000508, countdown(8)), 0x2c1d6b4: (0x71000508, countdown(8)),
        0x2c1d7c0: (0x71000508, countdown(8)), 0x2c1d7fc: (0x71000508, countdown(8)),
        0x2c1d8f0: (0x71000508, countdown(8)), 0x2c1dc64: (0x71000508, countdown(8)),
        0x2c1dce0: (0x71000508, countdown(8)), 0x2c1dcf8: (0x71000508, countdown(8)),
        # +0x598 of main+0x2c04c40 and 0x2c080e0
        0x2c04d6c: (0x71000508, countdown(8)), 0x2c04f44: (0x71000508, countdown(8)),
        0x2c050b0: (0x71000508, countdown(8)), 0x2c05130: (0x71000508, countdown(8)),
        0x2c08120: (0x71000508, countdown(8)),
        # +0x5ac of main+0x2bf46c0, 0x2bf60f0 and 0x2bf6400; +0x560 of 0x2bf08a0; +0x558 of 0x2becb10; +0xe8 of 0x1f55450
        0x2bf46f0: (0x71000508, countdown(8)), 0x2bf4794: (0x71000508, countdown(8)),
        0x2bf6140: (0x71000508, countdown(8)), 0x2bf6440: (0x71000508, countdown(8)),
        0x2bf0dbc: (0x71000508, countdown(8)), 0x2becd50: (0x71000508, countdown(8)),
        0x2becfc4: (0x71000508, countdown(8)), 0x2bed0e0: (0x71000508, countdown(8)),
        0x1f5565c: (0x71000508, countdown(8)),
        # Oatchi, main+0x13e6170: +0x2104, +0x21d8 and +0x3268; +0x794 of main+0x15a6df0; main+0x2195500; main+0x1610860
        0x13e67e0: (0x71000508, countdown(8)), 0x13e71dc: (0x71000508, countdown(8)),
        0x13e7b60: (0x71000508, countdown(8)), 0x15aac68: (0x71000508, countdown(8)),
        0x2195814: (0x71000508, countdown(8)), 0x1610898: (0x71000528, countdown(8, 9)),
        # +0x444, which main+0x239a2e0 and 0x27d0bc0 wait for. The code after goes on in every frame once it is 0
        0x239a3c0: (0x71000509, pulse(set_reg(0, 9, 'subs32(c, (uint32_t)c->x[8], P | !(uint32_t)c->x[8])'))),
        0x27d0d4c: (0x71000509, pulse(set_reg(0, 9, 'subs32(c, (uint32_t)c->x[8], P | !(uint32_t)c->x[8])'))),
        # Countdowns that act when they reach 0
        0x27e2314: (0x71000508, countdown_once(8)), 0x285f5e4: (0x71000508, countdown_once(8)),
        0x285f638: (0x71000508, countdown_once(8)), 0x2a5b5b0: (0x71000508, countdown_once(8)),
        0x2a7d958: (0x71000508, countdown_once(8)), 0x2a864d4: (0x71000508, countdown_once(8)),
        0x2af10b4: (0x71000508, countdown_once(8)), 0x285fbb4: (0x71000508, countdown_once(8)),
        0x2d068a4: (0x71000508, countdown_once(8)), 0x14788a0: (0x71000508, countdown_once(8)),
        0x14788f0: (0x71000508, countdown_once(8)), 0x16b9d08: (0x71000508, countdown_once(8)),
        0x2b93adc: (0x71000508, countdown_once(8)), 0x2c27dd0: (0x71000508, countdown_once(8)),
        # A thrown Pikmin, main+0x174a7a0 (+0x50); main+0x16b8810 (+0xd8); main+0x2077ba0 (+0x50 and +0x54)
        0x174a7fc: (0x71000508, countdown_once(8)), 0x16b88fc: (0x71000508, countdown_once(8)),
        0x2077bcc: (0x71000508, countdown_once(8)), 0x2077bd8: (0x71000508, countdown_once(8)),
        # Not here, as they count uses and not frames: main+0x1bae890, which lets go of a lock (+0x504) that 116 places take,
        # main+0x2067860, whose +0xac goes up and down again around one round of a list, and main+0x1c46310, which takes one
        # off a stock (+0x120) that main+0x1c488a0 fills up again to its limit (+0xd8)
        # sub of a count that is tested before it
        0x247cf70: (0x51000508, count(8, '-')), 0x1e95a60: (0x51000508, count(8, '-')),
        0x1e99300: (0x51000508, count(8, '-')),
        0x12de5e0: (0x51000508, count(8, '-')),
        0x16a77cc: (0x51000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] - P'))),
        0x1cc89b8: (0x5100052a, pulse(set_reg(0, 10, '(uint32_t)c->x[9] - P'))),
        # main+0x1726e60 makes one thing in each frame while its count lasts: subs w8, w8, #1, below 0 in a frame
        # without the pulse
        0x1726f60: (0x71000508, pulse(set_reg(0, 8, 'subs32(c, P ? (uint32_t)c->x[8] : 0, 1)'))),
        # main+0xe4e1e0: add w8, w9, #1, and str w8, [x20, #0x1fe0] before cbnz w8, which acts at a count of 0: once
        0xe4f47c: (0x11000528, pulse(set_reg(0, 8, '(uint32_t)c->x[9] + P'))),
        0xe4f484: (0xb91fe288, pulse('ST32(c->x[20] + 0x1fe0, (uint32_t)c->x[8]); ' + set_reg(0, 8, 'P ? (uint32_t)c->x[8] : 1'))),
        # main+0xe4a3f0, the same count in another state: add w9, w8, #1; and sub w8, w8, #1, a wait that is over at 0
        0xe4c388: (0x11000509, pulse(set_reg(0, 9, '(uint32_t)c->x[8] + P'))),
        0xe4ab90: (0x51000508, count(8, '-')),
        # main+0x2190c90 passes the turn of who may search or cast a ray this frame, +0x2d0, +0x2f8 and +0x320 of the
        # game's context. A creature compares the first and the last with its own number in every frame, so they pass
        # with the pulse, and in a frame without it bit 30 is set, which makes it nobody's turn. A wait for +0x2f8 ends
        # at the first match: only the count of frames before it passes, +0x314
        0x219152c: (0xb942d268, set_reg(0, 8, 'LD32(c->x[19] + 0x2d0) & 0xbfffffff')),
        0x2191534: (0x11000508, count(8)),
        0x2191544: (0xb902d268, pulse('ST32(c->x[19] + 0x2d0, (uint32_t)c->x[8] | (P ? 0 : 0x40000000));')),
        0x21916b0: (0x11000508, count(8)),
        0x21916b8: (0xb9432268, set_reg(0, 8, 'LD32(c->x[19] + 0x320) & 0xbfffffff')),
        0x21916c0: (0x11000508, count(8)),
        0x21916cc: (0xb9032268, pulse('ST32(c->x[19] + 0x320, (uint32_t)c->x[8] | (P ? 0 : 0x40000000));')),
        # main+0x290beb0, a screen's steps: fmov s1, #-1, what a wait in frames goes up by, kept as a whole number
        0x290c130: (0x1e3e1001, pulse('VSET(1, P ? 0xbf800000u : 0);')),
        # main+0x169ce20: fmov s0, #30, the speed that covers a way in one frame
        0x169d17c: (0x1e27d000, frame(THIRTIETHS, '1.0f', f'VSET(0, {bits("30 / N")});')),
        # main+0x1b27c00, one that falls slowly: fmul v9.2s, v9.2s, v1.2s and fmul s0, s8, s0, what each frame leaves of its
        # velocity, across and down
        0x1b27c8c: (0x2e21dd29, '{ uint32_t rt_frame_keep_bits(float k); uint64_t V = VGET(9), K = VGET(1), R = 0; '
                                'for (int i = 0; i < 64; i += 32) { '
                                f'float k = {as_float("rt_frame_keep_bits(" + as_float("K >> i") + ")")}; '
                                f'R |= (uint64_t){bits(as_float("V >> i") + " * k")} << i; }} VSET(9, R); }}'),
        0x1b27c94: (0x1e200900, frame(KEEP, sreg(0), f'VSET(0, {bits(f"{sreg(8)} * N")});')),
        # main+0xe15fd0, an AI task that gives up after a number of frames without getting nearer: add w9, w9, #1
        0xe164e8: (0x11000529, count(9)),
        # main+0x49a6ef0 and main+0x501d2a0, the tick of a level sequence and of its player: ldr d1, FApp::FixedDeltaTime,
        # which the game's cutscenes step by instead of the frame's delta
        0x49a6f0c: (0xfd47b921, SEQUENCE_STEP),
        0x501d2bc: (0xfd47b921, SEQUENCE_STEP),
        # Root motion: fdiv, the way of an animation step as a speed (1 / s8). The step was the last frame's, and s8 is the
        # delta of this one. main+0x1ba3630 is the shared one, the others are states that do the same themselves
        # (main+0x163a1d0, 0x1685570 twice, 0x1695040 twice, 0x16e3380) and a component (main+0x1b131c0).
        0x1ba36b0: root_speed(0x1e281842, 2, 2),
        0x163a22c: root_speed(0x1e281842, 2, 2),
        0x1685820: root_speed(0x1e281842, 2, 2), 0x1685b5c: root_speed(0x1e281842, 2, 2),
        0x16959b8: root_speed(0x1e281842, 2, 2), 0x1695c18: root_speed(0x1e281842, 2, 2),
        0x16e3404: root_speed(0x1e281962, 2, 11),
        0x1b13268: root_speed(0x1e28192e, 14, 9),
        # main+0x5b5c900, the sink of r.SetRes: ldr w20, [sp, #0xc], the width parsed from the cvar ([sp, #8] the
        # height)
        0x5b5c988: (0xb9400ff4, '{ uint32_t rt_game_width(uint32_t w, uint32_t h); '
                                + set_reg(0, 20, 'rt_game_width(LD32(c->sp + 0xc), LD32(c->sp + 8))') + ' }'),
        # main+0x5282f10 (x20 the view info): ldr s0, [x20, #0x2c], the shape of the constrained view rectangle
        0x5282f38: (0xbd402e80, view_load(0, 'rt_view_aspect_bits')),
        # ldr s0, [x20, #0x18], the FOV of the constrained projection
        0x5282f68: (0xbd401a80, view_load(0, 'rt_view_fov_bits')),
        # ldr s10, [x20, #0x2c], its aspect ratio
        0x5282f6c: (0xbd402e8a, view_load(10, 'rt_view_aspect_bits')),
        # main+0x4c7a470 (x0 the slot): ldp s0, s1, [x0, #0x38], the first two offsets of its LayoutData
        0x4c7a484: (0x2d470400, '{ void rt_canvas_slot_widen(uint64_t slot); rt_canvas_slot_widen(c->x[0]); '
                                'VSET(0, (uint32_t)LD32(c->x[0] + 0x38)); VSET(1, (uint32_t)LD32(c->x[0] + 0x3c)); }'),
    },
}


def patched(module, a, word):
    """The Insn to emit at absolute address a of module instead of lifting word, or None."""
    p = PATCHES.get(module.name, {}).get(a - module.base)
    if p is None or p[0] != word:
        return None
    return Insn('op', p[1])


def misfits(name, nso):
    """The offsets of the patches of module name that expect another word than nso holds: they are left out."""
    lo, hi = nso.text[0], nso.text[0] + nso.text[1]
    return [off for off, p in sorted(PATCHES.get(name, {}).items()) if not lo <= off < hi or nso.u32(off) != p[0]]


def chunk_patches(name, base, fns):
    """The patches inside the functions fns [(entry, end), ...] of module name at base, for the chunk's key."""
    out = []
    for off, p in sorted(PATCHES.get(name, {}).items()):
        a = base + off
        if any(e <= a < end for e, end in fns):
            out.append([off, p[0], p[1]])
    return out
