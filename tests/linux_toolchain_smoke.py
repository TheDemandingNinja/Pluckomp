"""Check the player's Linux toolchain (installer/toolchain_linux.py) without game files.

Run with the toolchain's own Python and the environment the launcher gives the build (installer/src/tasks.c run_cmd):

    TC=build/launcher/toolchain-linux
    PATH=$TC/usr/bin:$TC/usr/lib/llvm-20/bin:$PATH \\
    OPENSSL_MODULES=$TC/usr/lib/x86_64-linux-gnu/ossl-modules \\
    PLUCKOMP_TOOLCHAIN=$TC $TC/usr/bin/python3.12 -E -s tests/linux_toolchain_smoke.py

It imports the packages the install's tools use (tools/nx's AES, recomp's lz4 and numpy), then compiles all of
runtime/ with tools/build_game.py --runtime-only, against a made-up module layout (no game code: one module, main, at
the base the real layout also uses). The release workflow runs it on Ubuntu and in an Arch Linux container, the base
of SteamOS. Standard library and the toolchain's packages only.
"""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

LAYOUT_H = """// A made-up module layout for tests/linux_toolchain_smoke.py: no game code is involved.
#pragma once

#define MOD_MAIN_BASE 0x7000000000ull
#define MOD_MAIN_SIZE 0x1000ull

#define MOD_COUNT 1
#define MOD_LIST(X) X(main, MAIN)
"""


def main() -> None:
    if not os.environ.get("PLUCKOMP_TOOLCHAIN"):
        sys.exit("set PLUCKOMP_TOOLCHAIN to the unpacked toolchain (see the docstring)")
    # Without it the test would pass only where the host has Ubuntu's ossl-modules folder (installer/src/tasks.c
    # run_cmd says why the launcher sets it).
    if not os.environ.get("OPENSSL_MODULES"):
        sys.exit("set OPENSSL_MODULES to the toolchain's ossl-modules folder (see the docstring)")
    # The launcher leaves LD_LIBRARY_PATH alone: the toolchain's programs find its libraries through their RPATH
    # (installer/toolchain_linux.py set_rpaths). With them on it the test would pass where the launcher fails.
    if os.environ["PLUCKOMP_TOOLCHAIN"] in os.environ.get("LD_LIBRARY_PATH", ""):
        sys.exit("leave the toolchain off LD_LIBRARY_PATH (see the docstring)")
    import lz4.block
    import numpy
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

    data = bytes(range(256)) * 16
    assert lz4.block.decompress(lz4.block.compress(data)) == data
    assert int(numpy.arange(10, dtype=numpy.uint64).sum()) == 45
    key = bytes(16)
    enc = Cipher(algorithms.AES(key), modes.ECB()).encryptor().update(bytes(16))
    assert Cipher(algorithms.AES(key), modes.ECB()).decryptor().update(enc) == bytes(16)
    print(f"python {sys.version.split()[0]}: numpy {numpy.__version__}, lz4, cryptography: ok", flush=True)

    with tempfile.TemporaryDirectory() as tmp:
        gen = Path(tmp) / "smoke-v1"
        gen.mkdir()
        (gen / "layout.json").write_text('{"modules": []}\n')
        (gen / "layout.h").write_text(LAYOUT_H)
        out = Path(tmp) / "out"
        rc = subprocess.call([sys.executable, "-E", "-s", str(ROOT / "tools" / "build_game.py"), "--runtime-only",
                              "--cpu", "v2", "--gen", str(gen), "--out", str(out)])
        if rc:
            sys.exit(f"tools/build_game.py --runtime-only failed ({rc})")
        flags = (out / "build.ninja").read_text()
        flag_lines = {line.partition(" = ")[0]: line for line in flags.splitlines()}
        if any("-march=x86-64-v2" not in flag_lines.get(name, "") for name in ("genflags", "rtflags", "cxxflags")):
            sys.exit("runtime-only build did not compile every target for x86-64-v2")
        if "-DRT_CPU_LEVEL=2" not in flag_lines.get("rtflags", "") or "-march=x86-64-v3" in flags:
            sys.exit("runtime-only build did not target x86-64-v2")
    print("runtime/ compiled with the toolchain: ok")


if __name__ == "__main__":
    main()
