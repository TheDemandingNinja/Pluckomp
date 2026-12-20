"""Build and run tests/launcher/prefs_test.c: the launcher's Settings page model (installer/src/prefs.c) on a temporary
profile, with the compiler and libraries installer/build_launcher.py uses (PLUCKOMP_TOOLCHAIN as there).

    python tests/launcher/prefs_test.py
"""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "installer"))
import build_launcher as bl  # noqa: E402

PROFILE = "# my comment\nfps_limit = 117\nvolume = 40   # quieter\nkey_a = 12\n"


def main() -> None:
    src = ROOT / "installer" / "src"
    units = [src / "prefs.c", src / "util.c", src / "schema_stubs.c", src / ("plat_win.c" if bl.WIN else "plat_linux.c"),
             bl.SCHEMA, ROOT / "tests" / "launcher" / "prefs_test.c"]
    env = {k: v for k, v in os.environ.items() if not k.startswith("PLUCKOMP_")}
    env.update(SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy", SteamDeck="0")
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as temp:
        folder = Path(temp)
        exe = folder / ("prefs_test.exe" if bl.WIN else "prefs_test")
        cmd = [bl.tool("clang"), "-std=gnu11", "-O1", "-Wall", "-Wno-unused-function", "-DSETTINGS_TABLE_ONLY",
               f"-I{src}", *map(str, units), "-o", str(exe), "-fuse-ld=lld"]
        if bl.WIN:
            cmd += ["-idirafter", str(bl.CLANG64 / "include"), "-L", str(bl.CLANG64 / "lib"), "-lSDL3", "-l:libz.a",
                    "-lwinhttp", "-ladvapi32", "-lshell32", "-lole32", "-luser32", "-mconsole"]
            env["PATH"] = str(bl.CLANG64 / "bin") + os.pathsep + env["PATH"]
        else:
            cmd += ([f"--sysroot={bl.SYSROOT}", f"-L{bl.SYSROOT / 'usr' / 'local' / 'lib'}"] if bl.SYSROOT else
                    ["-I/usr/local/include", "-L/usr/local/lib"]) + ["-lSDL3", "-lz", "-ldl", "-lm", "-pthread"]
        subprocess.run(cmd, check=True)
        (folder / "profile").mkdir()
        (folder / "profile" / "settings.ini").write_text(PROFILE, encoding="utf-8", newline="\n")
        subprocess.run([exe, folder], env=env, check=True, timeout=60)


if __name__ == "__main__":
    main()
