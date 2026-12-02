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
"""
from lifter import Insn, set_reg


def step(scale=1):
    """C for the frame's step times scale, as float bits."""
    return f'rt_frame_step_bits({float(scale)!r}f)'


# {module: {offset: (expected word, C)}}
PATCHES = {
    'main': {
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
