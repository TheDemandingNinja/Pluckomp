"""Find the game addresses our code names again in another version of the game's main.

    python tools/port_addresses.py OLD_EXEFS NEW_EXEFS [--write]

recomp/patches.py patches instructions of main by offset, and the runtime hooks functions and reads globals of main by
offset (FILES). An update of the game moves nearly all of them. A small update leaves most functions as they were apart
from the addresses in them, so each place is searched in the new main with those masked out:

- code: the words around the place, with the immediates of branches, adr, adrp, and of the add, ldr and str that may
  hold the low half of an address left out. The window grows until it is found once.
- data: through the code that refers to it (adrp with add, ldr or str), found again as code; all of it has to agree.

What the masks leave out is then compared for the functions the code names and for each patch: an immediate may only
differ when it belongs to an adrp. A field that moved inside a structure shows up here, and is not ported.

Prints old -> new for each address and exits with 1 when one is missing, ambiguous or changed. --write changes the
addresses in FILES, and in recomp/patches.py the instruction words the patches expect; numbers that patches repeat in
their C or in comments stay, and are listed for a person to change. Nothing of the game is written anywhere.
"""

import argparse
import collections
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'recomp'))

import numpy as np  # noqa: E402

import patches  # noqa: E402
from nso import Nso  # noqa: E402

PATCH_FILE = 'recomp/patches.py'
FILES = [PATCH_FILE, 'runtime/debug_warp.c', 'runtime/frame_rate.c', 'runtime/game_settings.c', 'runtime/game_state.c',
         'runtime/loader.c', 'runtime/measure.c', 'runtime/ov_services.c', 'runtime/settings_page.c',
         'docs/building.md', 'docs/coverage.md', 'tools/compare_trace.py']
MAIN_BASE = 0x7000000000   # recomp/layout.py: main is the first module
LOWEST = 0x80000           # smaller numbers after a #define are sizes and field offsets
# main+0x..., a #define's value, an absolute address in main, and in patches.py the other addresses of a list
NAMED = re.compile(r'(?<=main\+)0x[0-9a-f]+|(?<=#define )(?P<name>\w+)(?P<gap>\s+)(?P<def>0x[0-9a-f]+)(?=u\b)'
                   r'|\b0x70[0-9a-f]{8}(?=ull\b)')
LISTED = re.compile(r'(?<![#+\w])0x[0-9a-f]{6,7}\b')
KEY = re.compile(r'(?<![\w#+(])(0x[0-9a-f]{5,7})(?=: )')


def words(nso):
    return np.frombuffer(bytes(nso.image[:nso.text[1] // 4 * 4]), dtype='<u4')


def masked(w):
    """w without the parts of the instructions that can hold an address."""
    m = w.copy()
    for mask, value, keep in ((0x1F000000, 0x10000000, 0x9F00001F),     # adr, adrp
                              (0x7C000000, 0x14000000, 0xFC000000),     # b, bl
                              (0x7F800000, 0x11000000, 0xFFC003FF),     # add, sub immediate
                              (0x3B000000, 0x39000000, 0xFFC003FF),     # ldr, str unsigned offset
                              (0x3B000000, 0x18000000, 0xFF00001F)):    # ldr literal
        s = (w & mask) == value
        m[s] = w[s] & np.uint32(keep)
    return m


def page(w, i):
    """The page the adrp at word i makes."""
    x = int(w[i])
    imm = ((x >> 5) & 0x7FFFF) << 2 | (x >> 29) & 3
    return ((i * 4) & ~0xFFF) + ((imm - (1 << 21) if imm >> 20 else imm) << 12)


def low(x):
    """The byte offset of an add, ldr or str with an unsigned immediate, else None."""
    if (x & 0xFFC00000) == 0x91000000:
        return (x >> 10) & 0xFFF
    if (x & 0x3B000000) == 0x39000000:
        size = (x >> 30) | (4 if (x >> 26) & 1 and (x >> 23) & 1 else 0)
        return ((x >> 10) & 0xFFF) << size
    return None


class Port:
    def __init__(self, old, new):
        self.old, self.new = old, new
        self.wo, self.wn = words(old), words(new)
        self.bo, self.bn = masked(self.wo).tobytes(), masked(self.wn).tobytes()
        self.cache = {}

    def once(self, a, b):
        """The offset in the new text of the old text's bytes a to b when they are there once, None when more often,
        -1 when they are not there."""
        p, at, found = self.bo[max(a, 0):b], -1, None
        while (at := self.bn.find(p, at + 1)) >= 0:
            if at % 4:
                continue
            if found is not None:
                return None
            found = at
        return -1 if found is None else found

    def code(self, off):
        if off in self.cache:
            return self.cache[off]
        # around it, then one side of it only, for a place next to code that changed
        spans = [(off - 4 * k, off + 4 * k + 4) for k in (12, 32, 80, 200)]
        spans += [(off, off + 96), (off - 96, off + 4), (off, off + 240), (off - 240, off + 4)]
        at = None
        for a, b in spans:
            a = max(a, 0)
            r = self.once(a, b)
            if r is not None and r >= 0:
                at = r + off - a
                break
        self.cache[off] = at
        return at

    def references(self, targets):
        """{target: [(word of the adrp, word of the add, ldr or str), ...]} in the old text."""
        w, out = self.wo, collections.defaultdict(list)
        at = np.nonzero((w & 0x9F000000) == 0x90000000)[0].astype(np.int64)
        x = w[at].astype(np.int64)
        imm = ((x >> 5) & 0x7FFFF) << 2 | (x >> 29) & 3
        imm = np.where(imm >> 20, imm - (1 << 21), imm)
        pages = ((at * 4) & ~0xFFF) + (imm << 12)
        near = np.isin(pages, np.array(sorted({t & ~0xFFF for t in targets})))
        for i, p in zip(at[near].tolist(), pages[near].tolist()):
            rd = int(w[i]) & 31
            for j in range(i + 1, min(i + 12, len(w))):
                y = int(w[j])
                if low(y) is None or (y >> 5) & 31 != rd:
                    continue
                if p + low(y) in targets and len(out[p + low(y)]) < 25:
                    out[p + low(y)].append((i, j))
                break
        return out

    def data(self, targets):
        """{target: new address, None when nothing refers to it or its references disagree}"""
        refs, out = self.references(set(targets)), {}
        for t in targets:
            got = set()
            for i, j in refs[t]:
                at = self.code(i * 4)
                if at is not None:
                    n = at // 4
                    got.add(page(self.wn, n) + low(int(self.wn[n + j - i])))
            out[t] = got.pop() if len(got) == 1 else None
        return out

    def changed(self, a, b, count):
        """The words of old a and new b, count long, that differ by more than an address: [(old offset, old, new)]."""
        out, based = [], {}
        for k in range(count):
            i, j = a // 4 + k, b // 4 + k
            x, y = int(self.wo[i]), int(self.wn[j])
            rn, rd = (x >> 5) & 31, x & 31
            if x != y:
                address = (x & 0x1F000000) == 0x10000000 or (x & 0x7C000000) == 0x14000000
                if not (address or low(x) is not None and rn in based):
                    out.append((i * 4, x, y))
            if (x & 0x9F000000) == 0x90000000:
                based[rd] = k
            elif low(x) is not None and (x & 0xFFC00000) == 0x91000000 and rn not in based:
                based.pop(rd, None)
        return out


def function_length(w, start, limit=4000):
    """Words from start to the end of its function: a ret, br or b that no earlier branch goes past."""
    far = start
    for i in range(start, min(start + limit, len(w))):
        x = int(w[i])
        rel = None
        if (x & 0xFF000010) == 0x54000000 or (x & 0x7E000000) == 0x34000000:
            rel = ((x >> 5) & 0x7FFFF) - ((x >> 5 & 0x40000) << 1)
        elif (x & 0x7E000000) == 0x36000000:
            rel = ((x >> 5) & 0x3FFF) - ((x >> 5 & 0x2000) << 1)
        if rel is not None:
            far = max(far, i + rel)
        if i >= far and ((x & 0xFFFFFC1F) in (0xD65F0000, 0xD61F0000) or (x & 0xFC000000) == 0x14000000):
            return i - start + 1
    return limit


def named(path, text):
    """[(start, end, offset in main, name or None)] of the addresses in a file; a patch's key has the name 'patch'."""
    out = []
    for m in NAMED.finditer(text):
        if m['def']:
            v = int(m['def'], 16)
            if v >= LOWEST:
                out.append((*m.span('def'), v, m['name']))
        else:
            v = int(m[0], 16)
            out.append((*m.span(), v - MAIN_BASE if v >= MAIN_BASE else v, 'absolute' if v >= MAIN_BASE else None))
    if path == PATCH_FILE:
        have = {a for a, *_ in out}
        table = patches.PATCHES['main']
        for m in KEY.finditer(text):
            if int(m[1], 16) in table and m.start() not in have:
                out.append((*m.span(1), int(m[1], 16), 'patch'))
                have.add(m.start())
        pos = 0
        for line in text.splitlines(keepends=True):
            comment = line.find('#') if line.lstrip().startswith('#') else 0 if pos < text.index('"""', 3) else -1
            if comment >= 0:
                out += [(*(pos + x for x in m.span()), int(m[0], 16), None) for m in LISTED.finditer(line, comment)
                        if pos + m.start() not in have]
            pos += len(line)
    return sorted(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('old', type=Path, help='ExeFS directory of the version the code is for')
    ap.add_argument('new', type=Path, help='ExeFS directory of the version to move to')
    ap.add_argument('--write', action='store_true', help='change the addresses in the files')
    args = ap.parse_args()
    old, new = Nso(str(args.old / 'main')), Nso(str(args.new / 'main'))
    port = Port(old, new)
    table = patches.PATCHES['main']
    wrong = [a for a, p in table.items() if old.u32(a) != p[0]]
    if wrong:
        sys.exit(f'{len(wrong)} patches do not expect what {args.old} holds, first main+{wrong[0]:#x}: is it the '
                 'version the code is for?')

    texts = {f: (ROOT / f).read_text(encoding='utf-8') for f in FILES}
    places = {f: named(f, t) for f, t in texts.items()}
    offsets = {v for p in places.values() for _, _, v, _ in p}
    missing_keys = set(table) - {v for _, _, v, n in places[PATCH_FILE] if n == 'patch'}
    code = {v: port.code(v) for v in sorted(offsets) if v < old.text[1] and v % 4 == 0}
    moved = {**code, **port.data(sorted(offsets - set(code)))}

    bad = [f'{PATCH_FILE}: the key {k:#x} was not found in the source' for k in sorted(missing_keys)]
    names = collections.defaultdict(set)
    for f, p in places.items():
        for _, _, v, n in p:
            names[v].add(f'{Path(f).name}{" " + n if n else ""}')
    for v in sorted(moved):
        where = ', '.join(sorted(names[v]))
        if moved[v] is None:
            bad.append(f'main+{v:#x} ({where}): not found, or found more than once')
            continue
        print(f'main+{v:#x} -> main+{moved[v]:#x}  {where}')
        if v in code and v not in table:   # a patch is one instruction in a function, compared below
            for a, x, y in port.changed(v, moved[v], function_length(port.wo, v // 4)):
                bad.append(f'main+{v:#x} ({where}): main+{a:#x} was {x:#010x} and is {y:#010x}')
    reworded = {a: new.u32(moved[a]) for a, p in table.items() if moved[a] is not None and new.u32(moved[a]) != p[0]}
    for a, y in sorted(reworded.items()):
        # An adrp of the register somewhere before says the immediate is the low half of an address.
        x, rn = table[a][0], table[a][0] >> 5 & 31
        if low(x) is None or not any((int(port.wo[a // 4 - k]) & 0x9F00001F) == 0x90000000 | rn for k in range(1, 40)):
            bad.append(f'main+{a:#x} (patch): the word was {x:#010x} and is {y:#010x}')
    count = sum(m is not None for m in moved.values())
    print(f'{count} of {len(moved)} addresses found; {len(table)} patches, {len(reworded)} with another word')
    for line in bad:
        print(f'CHECK {line}')
    for a, y in sorted(reworded.items()):
        x = table[a][0]
        print(f'by hand: main+{moved[a]:#x} takes offset {low(y):#x}, was {low(x):#x}, in its C and comment: {table[a][1][:90]}')

    if args.write:
        for f, text in texts.items():
            out, pos = [], 0
            p = places[f]
            for i, (a, b, v, n) in enumerate(p):
                if moved[v] is None:
                    continue
                out += [text[pos:a], f'{moved[v] + (MAIN_BASE if n == "absolute" else 0):#x}']
                pos = b
                if n == 'patch' and v in reworded:
                    end = next((q[0] for q in p[i + 1:] if q[3] == 'patch'), len(text))
                    word = f'{table[v][0]:#x}'
                    at = text.find(word, b, end)
                    if at < 0:
                        sys.exit(f'{f}: {word} of the patch at {v:#x} is not in its entry')
                    out += [text[b:at], f'{reworded[v]:#x}']
                    pos = at + len(word)
            (ROOT / f).write_text(''.join(out) + text[pos:], encoding='utf-8', newline='\n')
            print(f'wrote {f}')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
