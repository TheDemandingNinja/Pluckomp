"""Build the launcher: Pluckomp.exe with SDL3.dll and libiconv-2.dll beside it.

    python installer/build_launcher.py [--out DIR] [--version X.Y.Z] [--repo OWNER/NAME]

Compiles installer/src/*.c with the same clang and CLANG64 libraries as tools/build_game.py (PLUCKOMP_TOOLCHAIN
when set, else MSYS2). The version (default: VERSION) and the repository whose releases it updates from are built in.
Output: build/launcher/bin/ unless --out names another folder. Standard library only.
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from build_game import CLANG64, tool  # noqa: E402

SRC = ROOT / "installer" / "src"
DLLS = ["SDL3.dll", "libiconv-2.dll"]


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", type=Path, default=ROOT / "build" / "launcher" / "bin")
    ap.add_argument("--version", default=(ROOT / "VERSION").read_text().strip())
    ap.add_argument("--repo", default="TheDemandingNinja/Pluckomp")
    ap.add_argument("--console", action="store_true", help="a console program (for debugging) instead of a window one")
    a = ap.parse_args()
    if os.name != "nt":
        sys.exit("the launcher is Windows only for now (docs/architecture.md, Launcher)")
    out = a.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    cc = tool("clang")
    cmd = [cc, "-std=gnu11", "-O2", "-g0", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
           "-D_WIN32_WINNT=0x0A00", "-DUNICODE", f'-DPLUCKOMP_VERSION="{a.version}"', f'-DPLUCKOMP_REPO="{a.repo}"',
           "-idirafter", str(CLANG64 / "include"), "-fuse-ld=lld", "-L", str(CLANG64 / "lib"),
           *[str(p) for p in sorted(SRC.glob("*.c"))], "-o", str(out / "Pluckomp.exe"),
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
