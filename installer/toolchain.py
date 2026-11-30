"""Assemble the player's build toolchain from pinned MSYS2 CLANG64 packages.

A player has none of our development tools. The launcher's release carries this toolchain as its own asset: Python with
the packages the tools import, clang, lld and Ninja, and the headers, import libraries and DLLs the runtime links
(docs/architecture.md, Launcher).

    python installer/toolchain.py --lock               # resolve ROOTS against the CLANG64 repository, write the lock
    python installer/toolchain.py --out DIR            # download the locked packages, check them, unpack into DIR

installer/toolchain.lock lists every package file with its SHA-256 (from the repository database when locking). Each
download is checked against it before it is unpacked. DIR/toolchain.id is the SHA-256 of the lock file and this
script, so the launcher knows whether the toolchain it has is the one a release wants. Licence texts travel in
DIR/share/licenses/.

Standard library only (compression.zstd: Python 3.14+).
"""

import argparse
import hashlib
import io
import os
import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path

try:
    from compression import zstd
except ImportError:  # pragma: no cover
    sys.exit("Python 3.14 or newer is needed (compression.zstd)")

HERE = Path(__file__).resolve().parent
LOCK = HERE / "toolchain.lock"
REPO = "https://repo.msys2.org/mingw/clang64/"
PREFIX = "mingw-w64-clang-x86_64-"
# What the tools need on a player's machine: tools/extract.py (cryptography), recomp/ (lz4, numpy), tools/build_game.py
# (clang, lld, Ninja; the runtime's headers and libraries: Vulkan, SDL3, VMA, libvpx, Opus, zlib, and the libiconv SDL3
# imports). Their dependencies are resolved from the repository database.
ROOTS = ["clang", "lld", "compiler-rt", "libc++", "libunwind", "crt-git", "headers-git", "winpthreads", "ninja",
         "python", "python-numpy", "python-cryptography", "python-lz4", "sdl3", "vulkan-headers", "vulkan-loader",
         "vulkan-memory-allocator", "libvpx", "opus", "zlib", "libiconv"]
# What stays after unpacking: in bin/ the DLLs and these programs; everything else in bin/ and the parts below (LLVM's
# own development files, Python's test suite and Tk, documentation) is removed. share/licenses/ stays: it carries the
# packages' licences.
KEEP_EXE = {"clang.exe", "clang++.exe", "ld.lld.exe", "lld.exe", "ninja.exe", "python.exe", "python3.exe",
            "python3.14.exe"}
DROP = ("include/llvm/", "include/llvm-c/", "include/clang/", "include/clang-c/", "include/lld/", "include/python3.14/",
        "lib/cmake/", "lib/tcl", "lib/tk", "lib/itcl", "lib/python3.14/test/", "lib/python3.14/idlelib/",
        "lib/python3.14/tkinter/", "lib/python3.14/turtledemo/", "lib/pkgconfig/", "bin/libclang.dll",
        "bin/tcl86.dll", "bin/tk86.dll")
# Licence texts some packages do not carry, fetched from upstream at the packaged version and pinned by hash.
EXTRA_LICENSES = {
    "share/licenses/libvpx/LICENSE": ("https://raw.githubusercontent.com/webmproject/libvpx/v1.17.0/LICENSE",
                                      "8267348d5af1262c11d1a08de2f5afc77457755f1ac658627dd9acf71011d615"),
    "share/licenses/libvpx/PATENTS": ("https://raw.githubusercontent.com/webmproject/libvpx/v1.17.0/PATENTS",
                                      "cc3273e0694ea5896145e0677699b53471b03ea43021ddc50e7923fbb9f5023c"),
}
NOTE = """The toolchain of the Pluckomp launcher: MSYS2 CLANG64 packages (https://packages.msys2.org), unpacked
unchanged except that unneeded files were left out (installer/toolchain.py in the Pluckomp repository lists which).
The exact package files and their SHA-256 are in installer/toolchain.lock there; each package's sources are
available from MSYS2 (https://github.com/msys2/MINGW-packages and the source packages on repo.msys2.org).
Each package's licence is in share/licenses/<package>/. fc-libs (the LLVM Flang runtime numpy's OpenBLAS uses) carries
none: it is LLVM, Apache-2.0 WITH LLVM-exception, as in share/licenses/llvm-libs/.
"""
DROP_LIB_PREFIXES = ("libLLVM", "libclang", "liblld", "libMLIR", "libopenblas", "libpolly", "liblldb")


def dropped(rel: str) -> bool:
    if rel.startswith("share/") and not rel.startswith("share/licenses/"):
        return True
    if rel.startswith(DROP):
        return True
    if rel.startswith("bin/") and "/" not in rel[4:]:
        name = rel[4:]
        return not name.endswith(".dll") and name not in KEEP_EXE
    if rel.startswith("lib/") and "/" not in rel[4:] and rel.endswith(".a"):
        return rel[4:].startswith(DROP_LIB_PREFIXES)
    return False


def fetch(url: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": "pluckomp-toolchain"})
    with urllib.request.urlopen(req, timeout=300) as r:
        return r.read()


def read_db() -> dict[str, dict]:
    """name -> {filename, version, sha256, depends, provides} from clang64.db."""
    raw = fetch(REPO + "clang64.db")
    try:
        raw = zstd.decompress(raw)
    except zstd.ZstdError:
        pass  # older databases are gzip; tarfile handles that
    pkgs: dict[str, dict] = {}
    with tarfile.open(fileobj=io.BytesIO(raw)) as tar:
        for m in tar:
            if not m.name.endswith("/desc"):
                continue
            fields: dict[str, list[str]] = {}
            key = None
            for line in tar.extractfile(m).read().decode().splitlines():
                if line.startswith("%") and line.endswith("%"):
                    key = line.strip("%")
                    fields[key] = []
                elif line and key:
                    fields[key].append(line)
            name = fields["NAME"][0]
            pkgs[name] = {"filename": fields["FILENAME"][0], "sha256": fields["SHA256SUM"][0],
                          "depends": [bare(d) for d in fields.get("DEPENDS", [])],
                          "provides": [bare(p) for p in fields.get("PROVIDES", [])]}
    return pkgs


def bare(dep: str) -> str:
    for op in (">=", "<=", "=", ">", "<"):
        dep = dep.split(op)[0]
    return dep.strip()


def resolve(pkgs: dict[str, dict]) -> list[str]:
    provided = {p: name for name, info in pkgs.items() for p in info["provides"]}
    want, seen = [PREFIX + r for r in ROOTS], set()
    while want:
        name = want.pop()
        name = name if name in pkgs else provided.get(name, name)
        if name in seen:
            continue
        if name not in pkgs:
            sys.exit(f"{name}: not in the CLANG64 repository")
        seen.add(name)
        want += pkgs[name]["depends"]
    return sorted(seen)


def write_lock() -> None:
    pkgs = read_db()
    names = resolve(pkgs)
    lines = ["# Written by installer/toolchain.py --lock: the MSYS2 CLANG64 package files of the player's toolchain.",
             "# filename sha256"]
    lines += [f"{pkgs[n]['filename']} {pkgs[n]['sha256']}" for n in names]
    LOCK.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{len(names)} packages -> {LOCK}")


def locked() -> list[tuple[str, str]]:
    out = []
    for line in LOCK.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            name, digest = line.split()
            out.append((name, digest))
    return out


def toolchain_id() -> str:
    """The lock and this script (its pruning rules change the tree too)."""
    return hashlib.sha256(LOCK.read_bytes() + Path(__file__).read_bytes()).hexdigest()


def unpack(data: bytes, out: Path) -> int:
    """Unpack the clang64/ tree of a package. Hard links (clang.exe and its aliases are links to one file) become
    copies of the file they link to, which comes earlier in the same archive; dropped() files are removed after."""
    count = 0
    written = []
    with tarfile.open(fileobj=io.BytesIO(zstd.decompress(data))) as tar:
        for m in tar:
            if not m.name.startswith("clang64/") or not (m.isfile() or m.islnk() or m.issym()):
                continue
            rel = m.name[len("clang64/"):]
            target = out / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            if m.islnk():
                shutil.copyfile(out / m.linkname[len("clang64/"):], target)
            elif m.issym():
                shutil.copyfile((target.parent / m.linkname).resolve(), target)
            else:
                with tar.extractfile(m) as src, open(target, "wb") as dst:
                    shutil.copyfileobj(src, dst)
            written.append((rel, target))
    for rel, target in written:
        if dropped(rel):
            target.unlink()
        else:
            count += 1
    return count


def build(out: Path, cache: Path | None) -> None:
    partial = out.with_name(out.name + ".partial")
    shutil.rmtree(partial, ignore_errors=True)
    partial.mkdir(parents=True)
    for name, digest in locked():
        data = None
        if cache and (cache / name).is_file():
            data = (cache / name).read_bytes()
        if data is None or hashlib.sha256(data).hexdigest() != digest:
            print(f"download {name}", flush=True)
            data = fetch(REPO + name)
            if cache:
                cache.mkdir(parents=True, exist_ok=True)
                (cache / name).write_bytes(data)
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit(f"{name}: SHA-256 does not match the lock")
        n = unpack(data, partial)
        print(f"  {n} files", flush=True)
    for rel, (url, digest) in EXTRA_LICENSES.items():
        data = fetch(url)
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit(f"{url}: SHA-256 does not match")
        (partial / rel).parent.mkdir(parents=True, exist_ok=True)
        (partial / rel).write_bytes(data)
    (partial / "share" / "licenses" / "README.txt").write_text(NOTE, encoding="utf-8")
    (partial / "toolchain.id").write_text(toolchain_id() + "\n", encoding="ascii")
    shutil.rmtree(out, ignore_errors=True)
    os.replace(partial, out)
    size = sum(p.stat().st_size for p in out.rglob("*") if p.is_file())
    print(f"toolchain {toolchain_id()[:16]} -> {out} ({size / 2**20:.0f} MiB)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--lock", action="store_true", help="resolve the packages and rewrite toolchain.lock")
    ap.add_argument("--out", type=Path, help="unpack the locked toolchain into this directory")
    ap.add_argument("--cache", type=Path, help="keep downloaded package files here")
    ap.add_argument("--id", action="store_true", help="print the toolchain id of the lock")
    a = ap.parse_args()
    if a.lock:
        write_lock()
    if a.id:
        print(toolchain_id())
    if a.out:
        build(a.out.resolve(), a.cache)


if __name__ == "__main__":
    main()
