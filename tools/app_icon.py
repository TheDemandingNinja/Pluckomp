"""The programs' icon: tools/icon/pluckomp.ico, and the Windows resource that puts it into Pluckomp.exe and pluckomp.exe.

    python tools/app_icon.py        # draw pluckomp.ico again from the two SVGs beside it (needs rsvg-convert)

pluckomp.svg is the icon from 48 px up, pluckomp-small.svg the bolder drawing for the sizes below. The .ico is committed,
so only someone changing the drawings needs rsvg-convert (MSYS2 CLANG64 package librsvg).

installer/build_launcher.py and tools/build_game.py call write_res and give the .res to lld, which links it as it is.
It is written here because the player's toolchain has no resource compiler (installer/toolchain.py KEEP_EXE), and adding
one would change the toolchain's id and make every player download it again. Windows shows the first icon of a program
in Explorer, and SDL gives the same one to its windows. Standard library only.
"""
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ICONS = Path(__file__).resolve().parent / 'icon'
ICO = ICONS / 'pluckomp.ico'
SMALL = (16, 20, 24, 32, 40)
LARGE = (48, 64, 96, 128, 256)
RT_ICON, RT_GROUP_ICON = 3, 14


def draw_ico():
    """Each size as a PNG image, which Windows has read in icons since Vista."""
    rsvg = shutil.which('rsvg-convert') or r'C:\msys64\clang64\bin\rsvg-convert.exe'
    images = [subprocess.run([rsvg, '-w', str(n), '-h', str(n), str(ICONS / svg)], check=True, capture_output=True).stdout
              for sizes, svg in ((SMALL, 'pluckomp-small.svg'), (LARGE, 'pluckomp.svg')) for n in sizes]
    entries, at = b'', 6 + 16 * len(images)
    for n, png in zip(SMALL + LARGE, images):
        entries += struct.pack('<BBBBHHII', n % 256, n % 256, 0, 0, 1, 32, len(png), at)   # 256 is written as 0
        at += len(png)
    ICO.write_bytes(struct.pack('<HHH', 0, 1, len(images)) + entries + b''.join(images))
    print(f'{ICO}: {len(images)} sizes, {at} bytes')


def resource(kind, number, data):
    """One entry of a .res file: RESOURCEHEADER with numeric type and name, then the data padded to 4 bytes."""
    head = struct.pack('<IIHHHHIHHII', len(data), 32, 0xFFFF, kind, 0xFFFF, number, 0, 0x1010 if kind else 0,
                       0x0409 if kind else 0, 0, 0)
    return head + data + bytes(-len(data) % 4)


def write_res(path):
    """Write the icon as a compiled Windows resource file to path, unless it is there already (Ninja goes by its time)."""
    ico = ICO.read_bytes()
    count = struct.unpack_from('<HHH', ico)[2]
    res, group = resource(0, 0, b''), ico[:6]   # a .res file starts with an empty entry
    for i in range(count):
        entry = ico[6 + 16 * i:22 + 16 * i]
        size, at = struct.unpack_from('<II', entry, 8)
        res += resource(RT_ICON, i + 1, ico[at:at + size])
        group += entry[:12] + struct.pack('<H', i + 1)   # GRPICONDIRENTRY: the image's resource number, not its offset
    res += resource(RT_GROUP_ICON, 1, group)
    if not path.is_file() or path.read_bytes() != res:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(res)
    return path


if __name__ == '__main__':
    if len(sys.argv) > 1:
        sys.exit(__doc__)
    draw_ico()
