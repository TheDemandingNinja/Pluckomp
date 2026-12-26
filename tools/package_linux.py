"""Linux: make a folder to copy to a Steam Deck (or another Linux machine) from a Linux build and its translator.

    python tools/package_linux.py --build ~/pluckomp-linux/<title>-v<version> --out ~/pluckomp-linux/deck/Pluckomp

The folder holds:
- pluckomp and the libraries tools/build_game.py bundles beside it (SDL3, libvpx, Opus; it finds them through its
  RPATH of $ORIGIN), with their licences in licenses/, and this project's LICENSE and THIRD_PARTY_NOTICES.md;
- the shader translator, pluckomp_xlate and pluckomp_xlate.id beside pluckomp, where runtime/gfx_shader.c init_paths
  looks first;
- the build's shader cache (shader-cache/: SPIR-V, use masks and the stored shader inputs in/) and pipeline-keys.bin,
  so the boot prewarm (runtime/vk_pipeline.c vk_pipeline_prewarm) builds on the new machine the pipelines met here,
  translating from the stored inputs any shader whose cache key differs there (other host options, runtime/gfx_shader.c
  gfx_shader_set_host). --no-caches leaves them out. pipeline-cache.bin is never copied: it is the Vulkan driver's own
  blob, which another GPU or driver (the Deck's RADV) rejects by its header and rebuilds;
- pluckomp.sh, which runs pluckomp with the game's ExeFS and RomFS (the paths baked into the binary point into the
  checkout it was built from) and a profile inside the folder, and README.txt.

The folder is built from the user's game: pluckomp holds its recompiled code and the shader cache its shaders and their
translations. It is for the user's own machines, like the build folder. The game's ExeFS and RomFS are not in it; they
are copied separately (pluckomp.sh says where it looks). The folder must lie outside the checkout.

An existing --out folder is replaced only if it holds pluckomp.sh (one this tool made). Standard library only.
"""
import argparse
import os
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LIBS = ['libSDL3.so.0', 'libvpx.so.9', 'libopus.so.0']   # tools/build_game.py BUNDLED_SOS
CACHES = ['shader-cache', 'pipeline-keys.bin']

LAUNCHER = r'''#!/bin/sh
# Starts Pluckomp from this folder: pluckomp.sh [GAME_DIR] [pluckomp options...]
#
# GAME_DIR holds the game's exefs/ and romfs/ folders (build/extract/<title>/<version>/ of the checkout the build came
# from). Without it on the command line, the first line of game-dir.txt next to this script names it (a path relative
# to this folder, or absolute; ~/ is the home folder); without that, ./game next to this script. --exefs DIR and
# --romfs DIR among the options name the two folders one by one instead.
#
# The profile (settings.ini, saves) is ./profile here unless the options name another with --profile. The log goes to
# ./logs/pluckomp.log, the shader and pipeline caches stay in this folder.
here=$(cd "$(dirname "$0")" && pwd)
game=
if [ $# -gt 0 ] && [ "${1#-}" = "$1" ]; then
    game=$1
    shift
elif [ -f "$here/game-dir.txt" ]; then
    game=$(head -n 1 "$here/game-dir.txt" | tr -d '\r')
fi
[ -z "$game" ] && game=game
case $game in
    "~/"*) game=$HOME/${game#"~/"} ;;
    /*) ;;
    *) game=$here/$game ;;
esac
exefs=$game/exefs romfs=$game/romfs
for a in "$@"; do   # explicit --exefs / --romfs win: pluckomp takes the last of each
    case $a in --exefs | --romfs) game= ;; esac
done
if [ -n "$game" ] && { [ ! -d "$exefs" ] || [ ! -d "$romfs" ]; }; then
    echo "pluckomp.sh: no exefs/ and romfs/ in $game" >&2
    echo "Copy the game's exefs/ and romfs/ there, put their folder's path in $here/game-dir.txt, or pass it first." >&2
    exit 1
fi
if [ -n "$game" ]; then
    exec "$here/pluckomp" --exefs "$exefs" --romfs "$romfs" --profile "$here/profile" --mods "$here/mods" "$@"
fi
exec "$here/pluckomp" --profile "$here/profile" --mods "$here/mods" "$@"
'''

README = '''Pluckomp for Linux (built {built}).

Run ./pluckomp.sh. It needs the game's exefs/ and romfs/ folders, which are not in this folder: copy them to ./game/
(./game/exefs, ./game/romfs), or write the path of the folder that holds them into game-dir.txt, or pass it as the
first argument. Settings and saves go to ./profile, mods in ./mods
(one folder each), the log to ./logs/pluckomp.log.

As a non-Steam game in Steam: Games > Add a Non-Steam Game to My Library, Browse, pick pluckomp.sh.

Needs glibc 2.38 or newer (SteamOS 3, or Steam's SteamLinuxRuntime_4), a Vulkan 1.3 driver, and the Vulkan loader
and zlib from the system. On a Steam Deck the game starts borderless at 1280x800 in handheld mode.

The licences of the bundled libraries are in licenses/.
'''


def is_within(p, root):
    try:
        p.resolve().relative_to(root.resolve())
        return True
    except ValueError:
        return False


def main():
    if os.name == 'nt':
        sys.exit('package_linux.py packages a Linux build')
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--build', type=Path, required=True, help='the build folder (tools/build_game.py --out)')
    ap.add_argument('--xlate', type=Path, help='the translator folder (default: xlate/ beside the build folder)')
    ap.add_argument('--out', type=Path, required=True, help='the folder to make, outside the checkout')
    ap.add_argument('--no-caches', action='store_true', help='leave out the shader cache and pipeline-keys.bin')
    args = ap.parse_args()

    build = args.build.expanduser().resolve()
    xlate = (args.xlate.expanduser() if args.xlate else build.parent / 'xlate').resolve()
    out = args.out.expanduser().resolve()
    if is_within(out, ROOT):
        sys.exit(f'{out} is inside the checkout: the folder holds the recompiled game and must stay outside it')
    if is_within(out, build) or is_within(build, out):
        sys.exit(f'{out} and the build folder {build} must not contain each other')
    need = [build / 'pluckomp', *(build / so for so in LIBS), build / 'licenses', xlate / 'pluckomp_xlate',
            xlate / 'pluckomp_xlate.id']
    missing = [str(p) for p in need if not p.exists()]
    if missing:
        sys.exit('missing (build without --no-bundle, and tools/build_xlate.py):\n  ' + '\n  '.join(missing))

    if out.exists():
        if not (out / 'pluckomp.sh').is_file():
            sys.exit(f'{out} exists and was not made by this tool (no pluckomp.sh): pick another --out')
        # keep what the user put there: the game, its path, the profile, mods and logs
        for p in out.iterdir():
            if p.name in ('game', 'game-dir.txt', 'profile', 'mods', 'logs', 'mesa-cache'):
                continue
            shutil.rmtree(p) if p.is_dir() and not p.is_symlink() else p.unlink()
    out.mkdir(parents=True, exist_ok=True)

    for name in ['pluckomp', *LIBS]:
        shutil.copy2(build / name, out / name)
    shutil.copytree(build / 'licenses', out / 'licenses')
    shutil.copy2(ROOT / 'LICENSE', out / 'licenses' / 'Pluckomp.txt')
    shutil.copy2(ROOT / 'THIRD_PARTY_NOTICES.md', out / 'licenses' / 'THIRD_PARTY_NOTICES.md')
    for name in ['pluckomp_xlate', 'pluckomp_xlate.id']:
        shutil.copy2(xlate / name, out / name)
    if not args.no_caches:
        for name in CACHES:
            src = build / name
            if src.is_dir():
                shutil.copytree(src, out / name, ignore=shutil.ignore_patterns('*.tmp'))
            elif src.is_file():
                shutil.copy2(src, out / name)
    (out / 'pluckomp.sh').write_text(LAUNCHER, newline='\n')
    (out / 'pluckomp.sh').chmod(0o755)
    stamp = (build / 'pluckomp').stat().st_mtime
    import time
    (out / 'README.txt').write_text(README.format(built=time.strftime('%Y-%m-%d', time.localtime(stamp))), newline='\n')

    size = sum(p.stat().st_size for p in out.rglob('*') if p.is_file() and p.parts[len(out.parts)] not in
               ('game', 'profile', 'mods', 'logs', 'mesa-cache'))
    print(f'{out}: {size / 2**20:.0f} MiB')


if __name__ == '__main__':
    main()
