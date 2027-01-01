"""Build the launcher: Pluckomp.exe with SDL3.dll and libiconv-2.dll beside it, or on Linux Pluckomp with libSDL3.so.0.

    python installer/build_launcher.py [--out DIR] [--version X.Y.Z] [--repo OWNER/NAME]

Compiles installer/src/*.c (plat_win.c or plat_linux.c), runtime/mods_scan.c for the Mods page, and runtime/settings_schema.c for the Settings page's rows
(with SETTINGS_TABLE_ONLY: the table alone, installer/src/schema_stubs.c gives its hooks), with the same clang and libraries as tools/build_game.py:
on Windows the CLANG64 ones (PLUCKOMP_TOOLCHAIN when set, else MSYS2), on Linux those of the player's toolchain
(installer/toolchain_linux.py, PLUCKOMP_TOOLCHAIN) or else the system's, as tools/setup_linux.sh installs them. The Linux launcher looks for libraries in its own folder first (an RPATH of $ORIGIN), where SDL3 and its
licence are copied, and loads libcurl at run time (installer/src/plat_linux.c). The version (default: VERSION) and the
repository whose releases it updates from are built in. Output: build/launcher/bin/ unless --out names another folder.
Standard library only.
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from app_icon import write_res  # noqa: E402
from build_game import CLANG64, ROOTFS, SYSROOT, system_so, tool  # noqa: E402

SRC = ROOT / "installer" / "src"
# The game's settings table, which the launcher's Settings page shows (installer/src/prefs.c).
SCHEMA = ROOT / "runtime" / "settings_schema.c"
# The game's scan of the mods folder, which the Mods page shows (installer/src/mods.c).
MODS = ROOT / "runtime" / "mods_scan.c"
WIN = os.name == "nt"
DLLS = ["SDL3.dll", "libiconv-2.dll"]
# Linux: SDL3 beside the launcher, as tools/build_game.py bundles it with the game, with its licence as
# tools/setup_linux.sh installed it.
SOS = ["libSDL3.so.0"]
SDL_LICENSE = ROOTFS / "usr" / "local" / "share" / "licenses" / "SDL3" / "LICENSE.txt"


def sources() -> list[str]:
    other = "plat_linux.c" if WIN else "plat_win.c"
    return [str(p) for p in sorted(SRC.glob("*.c")) if p.name != other] + [str(SCHEMA), str(MODS)]


def build_linux(a, out: Path) -> None:
    cc = tool("clang")
    exe = out / "Pluckomp"
    # With the toolchain, its sysroot only (whose usr/local/include clang searches); else the system and /usr/local.
    where = [f"--sysroot={SYSROOT}", f"-L{SYSROOT / 'usr' / 'local' / 'lib'}"] if SYSROOT else \
        ["-I/usr/local/include", "-L/usr/local/lib"]
    cmd = [cc, "-std=gnu11", "-O2", "-g0", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
           f'-DPLUCKOMP_VERSION="{a.version}"', f'-DPLUCKOMP_REPO="{a.repo}"', "-DSETTINGS_TABLE_ONLY", *where,
           "-fuse-ld=lld", *sources(), "-o", str(exe),
           "-lSDL3", "-lz", "-ldl", "-lm", "-pthread", "-Wl,-rpath,$ORIGIN", "-Wl,--disable-new-dtags"]
    print(" ".join(cmd), flush=True)
    if subprocess.run(cmd).returncode:
        sys.exit("the launcher did not build")
    for so in SOS:
        src = system_so(so)
        if not src:
            sys.exit(f"{so} not found by ldconfig: run tools/setup_linux.sh (docs/building.md)")
        shutil.copy2(src, out / so)
    if not SDL_LICENSE.is_file():
        sys.exit(f"{SDL_LICENSE} not found: SDL3's licence, installed by tools/setup_linux.sh")
    (out / "licenses").mkdir(exist_ok=True)
    shutil.copy2(SDL_LICENSE, out / "licenses" / "SDL3.txt")
    print(f"built {exe} (version {a.version}, updates from {a.repo})")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", type=Path, default=ROOT / "build" / "launcher" / "bin")
    ap.add_argument("--version", default=(ROOT / "VERSION").read_text().strip())
    ap.add_argument("--repo", default="hydradosantos-code/Pluckomp-no-AVX2")
    ap.add_argument("--console", action="store_true", help="a console program (for debugging) instead of a window one")
    a = ap.parse_args()
    out = a.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if not WIN:
        build_linux(a, out)
        return
    cc = tool("clang")
    res = write_res(ROOT / "build" / "launcher" / "pluckomp.res")
    cmd = [cc, "-std=gnu11", "-O2", "-g0", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
           "-D_WIN32_WINNT=0x0A00", "-DUNICODE", f'-DPLUCKOMP_VERSION="{a.version}"', f'-DPLUCKOMP_REPO="{a.repo}"',
           "-DSETTINGS_TABLE_ONLY",
           "-idirafter", str(CLANG64 / "include"), "-fuse-ld=lld", "-L", str(CLANG64 / "lib"),
           *sources(), str(res), "-o", str(out / "Pluckomp.exe"),
           "-lSDL3", "-l:libz.a", "-lwinhttp", "-ladvapi32", "-lshell32", "-lole32", "-luser32", "-l:libwinpthread.a",
           "-static-libgcc", "-mconsole" if a.console else "-mwindows"]
    print(" ".join(cmd), flush=True)
    if subprocess.run(cmd).returncode:
        sys.exit("the launcher did not build")
    for dll in DLLS:
        shutil.copy2(CLANG64 / "bin" / dll, out / dll)
    print(f"built {out / 'Pluckomp.exe'} (version {a.version}, updates from {a.repo})")


if __name__ == "__main__":
    main()
