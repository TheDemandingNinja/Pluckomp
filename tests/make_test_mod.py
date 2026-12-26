"""Build small test mods from the player's own extracted game, to check that the game loads mods (docs/mods.md).

    python tests/make_test_mod.py                      # into build/test-mods/
    python tests/make_test_mod.py --romfs DIR --out DIR

Everything it writes is derived from the game: it belongs under build/ and is never committed. The mods:

    Text A, Text B       a .pak each: the title screen's text table with "Press Any Button" as AAAA... and BBBB...
    Logo white           a .pak/.utoc/.ucas set: textures of the title logo, their pixels all 0xFF
    Logo clear           the same textures, their pixels all 0, which is transparent
    Loose file           romfs/ with one file the game does not have
    Code patch           exefs/ with a .pchtxt, which Pluckomp cannot apply yet
    Broken set           a .utoc and .ucas with no .pak
    Encrypted            a .pak whose footer says its index is encrypted
    Newer engine         a set whose .utoc has a version the game does not know

The writers follow Unreal Engine 4.26's formats: pak version 11 and IoStore table of contents version 2, both stored
uncompressed. Standard library only.
"""

import argparse
import hashlib
import shutil
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PAKS = 'Carrot4/Content/Paks'
MOUNT = '../../../'
LOGO = 'Carrot4/Content/Carrot4/UI/OutGame/Title/TitleLogo/'
TEXTURES = [f'{LOGO}T_ui_TitleLogo_{n}_NoMipmap_D.uasset'
            for n in ('Flower01', 'Pikmin00', 'Pikmin02', 'Pikmin03', 'Pikmin04', 'Pikmin06')]
PIXELS, TAIL = 65536, 24   # these textures end in one mip of 64 KiB, its size and the pixel format list's end
NONE = 0xFFFFFFFF


class Reader:
    def __init__(self, data):
        self.d, self.o = data, 0

    def take(self, fmt):
        v = struct.unpack_from('<' + fmt, self.d, self.o)
        self.o += struct.calcsize('<' + fmt)
        return v if len(v) > 1 else v[0]

    def raw(self, n):
        self.o += n
        return self.d[self.o - n:self.o]

    def fstring(self):
        n = self.take('i')
        return self.raw(-2 * n)[:-2].decode('utf-16le') if n < 0 else self.raw(n)[:-1].decode('latin-1')


def fstring(s):
    b = s.encode('ascii') + b'\0'
    return struct.pack('<i', len(b)) + b


# ---- pak version 11

class Pak:
    """The files of an unencrypted version 11 pak, by path under its mount point."""

    def __init__(self, path):
        self.f = open(path, 'rb')
        self.f.seek(-204, 2)
        magic, version, off, size = struct.unpack('<IIQQ', self.f.read(24))
        if (magic, version) != (0x5A6F12E1, 11):
            raise ValueError(f'{path}: not a version 11 pak')
        r = Reader(self._at(off, size))
        self.mount = r.fstring()
        r.take('IQ')
        if r.take('I'):   # the path hash index, which this reader does not need
            r.raw(36)
        if not r.take('I'):
            raise ValueError(f'{path}: no directory index')
        doff, dsize = r.take('QQ')
        r.raw(20)
        self.encoded = r.raw(r.take('I'))
        self.files, r = {}, Reader(self._at(doff, dsize))
        for _ in range(r.take('I')):
            folder = r.fstring()
            for _ in range(r.take('I')):
                name = r.fstring()
                self.files[(folder + name).lstrip('/')] = r.take('i')

    def _at(self, off, size):
        self.f.seek(off)
        return self.f.read(size)

    def read(self, name):
        r = Reader(self.encoded)
        r.o = self.files[name]
        flags = r.take('I')
        block = (flags & 0x3F) << 11 if flags & 0x3F != 0x3F else r.take('I')
        off = r.take('I' if flags >> 31 & 1 else 'Q')
        full = r.take('I' if flags >> 30 & 1 else 'Q')
        method, count = flags >> 23 & 0x3F, flags >> 6 & 0xFFFF
        if flags >> 22 & 1:
            raise ValueError(f'{name} is encrypted')
        if not method:
            return self._at(off + 53, full)
        size = r.take('I' if flags >> 29 & 1 else 'Q')
        head = 53 + 4 + 16 * count   # the record before the data also lists the blocks
        sizes = [size] if count == 1 else [r.take('I') for _ in range(count)]
        out, at = b'', off + head
        for n in sizes:
            out += zlib.decompress(self._at(at, n))
            at += n
        if len(out) != full or (count > 1 and not block):
            raise ValueError(f'{name}: {len(out)} bytes, expected {full}')
        return out


def path_hash(name, seed):
    h = (0xCBF29CE484222325 + seed) & (1 << 64) - 1
    for b in name.lower().encode('utf-16le'):
        h = (h ^ b) * 0x100000001B3 & (1 << 64) - 1
    return h


def write_pak(path, files, encrypted=False):
    body, encoded, places = b'', b'', {}
    for name, data in files.items():
        sha = hashlib.sha1(data).digest()
        places[name] = len(encoded)
        encoded += struct.pack('<III', 0xE0000000, len(body), len(data))
        body += struct.pack('<QQQI', 0, len(data), len(data), 0) + sha + struct.pack('<BI', 0, 0) + data
    seed = 0x504C554B
    hashes = struct.pack('<I', len(files))
    hashes += b''.join(struct.pack('<Qi', path_hash(n, seed), p) for n, p in places.items()) + struct.pack('<I', 0)
    folders = {'/': []}
    for name, place in places.items():
        parts = name.split('/')
        for i in range(1, len(parts)):
            folders.setdefault('/'.join(parts[:i]) + '/', [])
        folders['/'.join(parts[:-1]) + '/' if len(parts) > 1 else '/'].append((parts[-1], place))
    tree = struct.pack('<I', len(folders))
    for folder, names in folders.items():
        tree += fstring(folder) + struct.pack('<I', len(names))
        tree += b''.join(fstring(n) + struct.pack('<i', p) for n, p in names)

    def index(hash_off, tree_off):
        return (fstring(MOUNT) + struct.pack('<IQ', len(files), seed)
                + struct.pack('<IQQ', 1, hash_off, len(hashes)) + hashlib.sha1(hashes).digest()
                + struct.pack('<IQQ', 1, tree_off, len(tree)) + hashlib.sha1(tree).digest()
                + struct.pack('<I', len(encoded)) + encoded + struct.pack('<I', 0))

    n = len(index(0, 0))
    primary = index(len(body) + n, len(body) + n + len(hashes))
    footer = bytes(16) + bytes([encrypted]) + struct.pack('<IIQQ', 0x5A6F12E1, 11, len(body), n)
    footer += hashlib.sha1(primary).digest() + bytes(160)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(body + primary + hashes + tree + footer)


# ---- IoStore, table of contents version 2

class Store:
    def __init__(self, stem):
        self.ucas = open(f'{stem}.ucas', 'rb')
        r = Reader(Path(f'{stem}.utoc').read_bytes())
        if r.raw(16) != b'-==--==--==--==-' or r.d[16] != 2:
            raise ValueError(f'{stem}.utoc: not a version 2 table of contents')
        r.o = 20
        head, n, blocks, block_entry, methods, method_len, self.block, index, _ = r.take('9I')
        self.id = struct.unpack_from('<Q', r.d, 56)[0]
        r.o = head
        self.ids = [r.raw(12) for _ in range(n)]
        self.spans = [(int.from_bytes(b[:5], 'big'), int.from_bytes(b[5:], 'big'))
                      for b in (r.raw(10) for _ in range(n))]
        self.blocks = r.raw(blocks * block_entry)
        self.methods = [''] + [r.raw(method_len).rstrip(b'\0').decode() for _ in range(methods)]
        r = Reader(r.raw(index))
        r.fstring()
        dirs = [r.take('4I') for _ in range(r.take('I'))]
        files = [r.take('3I') for _ in range(r.take('I'))]
        names = [r.fstring() for _ in range(r.take('I'))]
        self.files, stack = {}, [(0, '')]
        while stack:
            d, above = stack.pop()
            name, child, sibling, f = dirs[d]
            here = above + (names[name] + '/' if name != NONE else '')
            if sibling != NONE:
                stack.append((sibling, above))
            if child != NONE:
                stack.append((child, here))
            while f != NONE:
                self.files[here + names[files[f][0]]] = files[f][2]
                f = files[f][1]

    def read(self, i):
        off, size = self.spans[i]
        out = b''
        for b in range(off // self.block, (off + size + self.block - 1) // self.block):
            e = int.from_bytes(self.blocks[b * 12:b * 12 + 12], 'little')   # offset 40 bits, sizes 24 and 24, method 8
            at, packed, full, method = e & (1 << 40) - 1, e >> 40 & 0xFFFFFF, e >> 64 & 0xFFFFFF, e >> 88
            self.ucas.seek(at)
            data = self.ucas.read(packed)
            if self.methods[method]:
                if self.methods[method] != 'Zlib':
                    raise ValueError(f'compression method {self.methods[method]}')
                data = zlib.decompress(data)
            out += data[:full]
        return out[off % self.block:][:size]


def container_header(store, container, chunks):
    """FContainerHeader with the base game's entries of the packages in chunks."""
    base = Reader(store.read(next(i for i, c in enumerate(store.ids) if c[11] == 10)))
    base.take('QI')
    base.raw(base.take('I'))   # names
    base.raw(base.take('I'))   # name hashes
    ids = [base.raw(8) for _ in range(base.take('I'))]
    entries = base.raw(base.take('I'))
    heads, tails = [], b''
    for n, chunk in enumerate(chunks):
        at = ids.index(chunk[:8]) * 32
        bundle, count, off = entries[at:at + 24], *struct.unpack_from('<II', entries, at + 24)
        # The imported packages' ids, at an offset from the array view itself
        imports = entries[at + 24 + off:at + 24 + off + 8 * count]
        heads.append((bundle, count, len(tails)))
        tails += imports
    size = 32 * len(chunks)
    table = b''.join(b + struct.pack('<II', c, size - (32 * n + 24) + t) for n, (b, c, t) in enumerate(heads)) + tails
    return (struct.pack('<QIII', container, len(chunks), 0, 0) + struct.pack('<I', len(chunks))
            + b''.join(c[:8] for c in chunks) + struct.pack('<I', len(table)) + table + struct.pack('<II', 0, 0))


def write_store(stem, container, chunks, version=2, partitions=0):
    """The .utoc and .ucas of {chunk id: data}, one 64 KiB block after the other, and an empty .pak beside them."""
    block = 65536
    ucas, spans, blocks, meta, at = b'', b'', b'', b'', 0
    for data in chunks.values():
        spans += at.to_bytes(5, 'big') + len(data).to_bytes(5, 'big')
        for o in range(0, len(data), block):
            part = data[o:o + block]
            blocks += (len(ucas) | len(part) << 40 | len(part) << 64).to_bytes(12, 'little')
            ucas += part + bytes(-len(part) % 16)
        meta += hashlib.sha1(data).digest() + bytes(12) + b'\0'
        at += (len(data) + block - 1) // block * block
    head = (b'-==--==--==--==-' + bytes([version, 0, 0, 0])
            + struct.pack('<9I', 144, len(chunks), len(blocks) // 12, 12, 0, 32, block, 0, partitions)
            + struct.pack('<Q', container) + bytes(16) + bytes(1))
    stem.parent.mkdir(parents=True, exist_ok=True)
    Path(f'{stem}.utoc').write_bytes(head.ljust(144, b'\0') + b''.join(chunks) + spans + blocks + meta)
    Path(f'{stem}.ucas').write_bytes(ucas)
    write_pak(Path(f'{stem}.pak'), {})


def logo(store, stem, fill, container, version=2):
    chunks = {}
    for name in TEXTURES:
        i = store.files[name]
        data = store.read(i)
        chunks[store.ids[i]] = data[:-PIXELS - TAIL] + bytes([fill]) * PIXELS + data[-TAIL:]
    header = struct.pack('<QHBB', container, 0, 0, 10)
    chunks = {header: container_header(store, container, list(chunks)), **chunks}
    write_store(stem, container, chunks, version)


def newest_romfs():
    found = sorted((ROOT / 'build' / 'extract').glob('*/v*/romfs'), key=lambda p: int(p.parent.name[1:]))
    if not found:
        sys.exit('no extracted RomFS under build/extract (tools/extract.py)')
    return found[-1]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--romfs', type=Path, help='the extracted RomFS (default: the newest under build/extract)')
    p.add_argument('--out', type=Path, default=ROOT / 'build' / 'test-mods')
    p.add_argument('--table', default='Carrot4/Content/Localization/Title/en-US/Title.locres', help='the text table to change')
    p.add_argument('--text', default='Press Any Button', help='the words to change in it')
    p.add_argument('--find', metavar='TEXT', help='only list the en-US text tables that hold TEXT')
    a = p.parse_args()
    base = (a.romfs or newest_romfs()) / PAKS / 'Carrot4-Switch'
    pak = Pak(f'{base}.pak')
    if a.find:
        for name in pak.files:
            if name.endswith('.locres') and '/en' in name:
                data = pak.read(name)
                for code in ('latin-1', 'utf-16le'):
                    at = data.find(a.find.encode(code))
                    if at >= 0:
                        print(name, code, at, ascii(data[at:at + 60]))
        return
    if a.out.exists():
        shutil.rmtree(a.out)

    data = pak.read(a.table)
    for letter in 'AB':
        changed = data.replace(a.text.encode(), letter.encode() * len(a.text))
        if changed == data:
            sys.exit(f'{a.table} does not hold {a.text!r}; look with --find')
        write_pak(a.out / f'Text {letter}' / f'Text{letter}_P.pak', {a.table: changed})

    store = Store(base)
    # The first in the Atmosphere layout, the second as bare files, with a name that asks for a high priority
    logo(store, a.out / 'Logo white/atmosphere/contents/0100B7C00933A000/romfs' / PAKS / '~mods/LogoWhite_P', 0xFF,
         0x1111111111111111)
    logo(store, a.out / 'Logo clear/LogoClear_50_P', 0, 0x2222222222222222)
    logo(store, a.out / 'Newer engine/Newer_P', 0x55, 0x3333333333333333, version=9)
    logo(store, a.out / 'Broken set/Broken_P', 0x55, 0x4444444444444444)
    (a.out / 'Broken set/Broken_P.pak').unlink()
    write_pak(a.out / 'Encrypted/Encrypted_P.pak', {a.table: data}, encrypted=True)
    for name, text in (('Loose file/romfs/Carrot4/Content/pluckomp-test.txt', 'a loose file\n'),
                       ('Code patch/exefs/patch.pchtxt', '@nsobid-00\n@enabled\n00000000 1F2003D5\n')):
        (a.out / name).parent.mkdir(parents=True, exist_ok=True)
        (a.out / name).write_text(text)
    print(f'{len(list(a.out.iterdir()))} test mods in {a.out}')


if __name__ == '__main__':
    main()
