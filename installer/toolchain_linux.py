"""Assemble the Linux player's build toolchain from pinned Ubuntu 24.04 packages, as a zip.

The Linux counterpart of installer/toolchain.py. A Steam Deck has no compiler, headers or Python packages, and SteamOS
keeps its system read-only, so the release carries them: clang 20 and lld, a sysroot with glibc's headers and
libraries, libstdc++, Ninja, Python 3.12 with numpy, cryptography and lz4, the libraries the runtime links (libvpx,
Opus, zlib, the Vulkan loader), the Vulkan headers and the Vulkan Memory Allocator header at the versions the build
pins, and SDL3 (docs/architecture.md, Launcher).

    python installer/toolchain_linux.py --lock                    # resolve ROOTS in the snapshot, write the lock
    python installer/toolchain_linux.py --zip OUT.zip --sdl3 DIR  # download, check, pack the toolchain
    python installer/toolchain_linux.py --extract ZIP DIR         # unpack a toolchain zip (symlinks kept)

Every package file comes from snapshot.ubuntu.com at the snapshot named in installer/toolchain-linux.lock, which lists
each one with its SHA-256 from the archive's own index; each download is checked against it. The Vulkan headers and
VMA come from their upstream tags, pinned by SHA-256 here. SDL3 3.4.20 is not packaged for Ubuntu 24.04: --sdl3 names
an install prefix of it built from its tag (tools/setup_linux.sh builds one into /usr/local).

The zip is the toolchain's root as a sysroot: usr/ from the packages, glibc's own shared libraries moved to lib/ and
lib64/ (where its linker scripts point, inside the sysroot), and usr/local/ with SDL3, the Vulkan headers and VMA,
where tools/build_game.py looks as on a developer's machine. The tools run from it on the host's glibc (2.39 or newer:
Ubuntu 24.04's) and find the toolchain's other libraries through a DT_RPATH that set_rpaths writes into each program,
relative to the program ($ORIGIN). Nothing goes on LD_LIBRARY_PATH: the programs the tools start from the host (Ninja
runs every command through /bin/sh) would load the toolchain's libraries in place of their own, and Arch's bash fails
with Ubuntu's older libreadline. patchelf, pinned in the lock as a tool, writes the RPATHs; it runs on the machine
that packs the toolchain and is not in the zip. Symbolic links are kept as zip entries of their own, and the launcher
makes them again (installer/src/util.c unzip). Package licences stay in usr/share/doc/<package>/copyright.
toolchain.id at the root is the SHA-256 of the lock and this script.

Standard library only: compression.zstd on Python 3.14+, else the zstd command (Ubuntu and Linux Mint have it).
"""

import argparse
import hashlib
import http.client
import io
import lzma
import posixpath
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

try:
    from compression import zstd
except ImportError:  # Python before 3.14: the zstd command decompresses instead (unzstd)
    zstd = None

HERE = Path(__file__).resolve().parent
LOCK = HERE / "toolchain-linux.lock"
SNAPSHOT_URL = "https://snapshot.ubuntu.com/ubuntu/{snapshot}/"
SUITES = ["noble", "noble-updates", "noble-security"]
COMPONENTS = ["main", "universe"]
# What the tools need: tools/extract.py (cryptography), recomp/ (lz4, numpy), tools/build_game.py (clang, lld, Ninja,
# glibc and libstdc++ to build against, the runtime's libraries). Their dependencies are resolved from the index.
ROOTS = ["clang-20", "lld-20", "libclang-common-20-dev", "libc6-dev", "linux-libc-dev", "libgcc-13-dev",
         "libstdc++-13-dev", "ninja-build", "python3.12", "python3-numpy", "python3-cryptography", "python3-lz4",
         "libvpx-dev", "libopus-dev", "zlib1g-dev", "libvulkan-dev"]
# Dependencies the toolchain does without: package management and its scripts, data the tools never read, and GNU
# binutils (clang assembles itself and links with lld).
SKIP = {"debconf", "debconf-2.0", "dpkg", "perl-base", "perl", "tzdata", "media-types", "readline-common", "libc-bin",
        "base-files", "netbase", "init-system-helpers", "sensible-utils", "ucf", "binutils", "binutils-x86-64-linux-gnu",
        "libbinutils", "libctf0", "libctf-nobfd0", "libgprofng0", "libsframe1", "libjansson4", "mime-support",
        "cpp", "cpp-13", "gcc-13", "gcc", "libobjc-13-dev", "libobjc4", "rpcsvc-proto", "libcrypt-dev",
        "manpages", "manpages-dev", "python3-pip", "python3-setuptools", "python3-pkg-resources", "python3-wheel"}
# Packages the machine packing the toolchain runs and the zip leaves out: patchelf writes the programs' RPATHs
# (set_rpaths). Their dependencies are the host's.
TOOLS = ["patchelf"]
# Where the toolchain's programs find its libraries: the RPATH set_rpaths gives each program names these, relative to it.
LIB_DIRS = ("usr/lib/x86_64-linux-gnu", "usr/local/lib", "usr/lib/llvm-20/lib")
# Upstream archives, pinned: the Vulkan headers and VMA at the versions installer/toolchain.lock and
# tools/setup_linux.sh pin (Ubuntu 24.04's Vulkan headers are older).
EXTRAS = {
    "vulkan-headers": ("https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.363.tar.gz", None),
    "vma": ("https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.5.0.tar.gz", None),
}
SDL3_VERSION = "3.4.20"
# Package files moved from usr/ to the root: glibc's runtime libraries and its dynamic loader. The libc.so and libm.so
# linker scripts name them as /lib/x86_64-linux-gnu/... and /lib64/..., which lld finds inside the sysroot, and keeping
# them off usr/lib/x86_64-linux-gnu keeps them out of the programs' RPATHs (LIB_DIRS): the host's glibc runs the tools.
RELOCATE = {"libc6": ("usr/lib/x86_64-linux-gnu/", "usr/lib64/")}
# Parts of the packages the toolchain does without; usr/share/doc keeps each package's copyright (its licence).
DROP = ("usr/share/man/", "usr/share/info/", "usr/share/locale/", "usr/share/lintian/", "usr/share/bug/",
        "usr/share/doc-base/", "usr/share/bash-completion/", "usr/share/zsh/", "usr/share/applications/",
        "usr/share/pixmaps/", "usr/lib/python3.12/test/", "usr/lib/python3.12/idlelib/", "usr/lib/python3.12/tkinter/",
        "usr/lib/python3.12/turtledemo/", "usr/lib/python3.12/lib2to3/tests/", "usr/lib/python3.12/ensurepip/",
        "usr/lib/x86_64-linux-gnu/gconv/", "lib/x86_64-linux-gnu/gconv/", "usr/share/i18n/", "usr/sbin/",
        "usr/lib/systemd/", "etc/ld.so.conf.d/", "etc/init.d/", "usr/libexec/")
NOTE = """The toolchain of the Pluckomp launcher on Linux: Ubuntu 24.04 packages from snapshot.ubuntu.com, unpacked
unchanged except that unneeded files were left out and glibc's shared libraries moved from usr/lib to lib
(installer/toolchain_linux.py in the Pluckomp repository says which). The exact package files and their SHA-256 are in
installer/toolchain-linux.lock there; each package's sources are available from Ubuntu (snapshot.ubuntu.com, pool/
beside each binary package). Each package's licence is in usr/share/doc/<package>/copyright. usr/local/ holds SDL3
{sdl3} (built from its upstream tag; licence in usr/local/share/licenses/SDL3/), the Khronos Vulkan headers and AMD's
Vulkan Memory Allocator header (licences in usr/local/share/licenses/).
"""


# ---- the archive index

# Waits between tries, about 16 minutes in all: snapshot.ubuntu.com answers 503 for minutes at a time under load (one
# outage outlasted the 75 s the earlier schedule allowed).
RETRY_WAITS = (5, 10, 20, 40, 60, 90, 120, 120, 120, 120, 120, 120)


def fetch(url: str) -> bytes:
    """GET with retries on network errors, 5xx and 429; other 4xx fail at once."""
    req = urllib.request.Request(url, headers={"User-Agent": "pluckomp-toolchain"})
    for wait in (*RETRY_WAITS, None):
        try:
            with urllib.request.urlopen(req, timeout=300) as r:
                return r.read()
        except (urllib.error.URLError, http.client.HTTPException, TimeoutError, ConnectionError) as e:
            code = getattr(e, "code", 0)
            if wait is None or (400 <= code < 500 and code != 429):
                raise
            print(f"  retrying in {wait} s: {url} ({e})", flush=True)
            time.sleep(wait)
    raise AssertionError("unreachable")


def parse_index(text: str) -> list[dict[str, str]]:
    out, cur, key = [], {}, None
    for line in text.splitlines():
        if not line:
            if cur:
                out.append(cur)
            cur, key = {}, None
        elif line[0] in " \t":
            if key:
                cur[key] += "\n" + line.strip()
        else:
            key, _, value = line.partition(":")
            cur[key] = value.strip()
    if cur:
        out.append(cur)
    return out


def _order(c: str) -> int:
    if c == "~":
        return -1
    if c.isalpha():
        return ord(c)
    return ord(c) + 256


def _cmp_part(a: str, b: str) -> int:
    """Debian's comparison of an upstream version or revision (dpkg lib/dpkg/version.c verrevcmp)."""
    i = j = 0
    while i < len(a) or j < len(b):
        while (i < len(a) and not a[i].isdigit()) or (j < len(b) and not b[j].isdigit()):
            ac = _order(a[i]) if i < len(a) and not a[i].isdigit() else 0
            bc = _order(b[j]) if j < len(b) and not b[j].isdigit() else 0
            if ac != bc:
                return ac - bc
            i += 1
            j += 1
        k = i
        while i < len(a) and a[i].isdigit():
            i += 1
        m = j
        while j < len(b) and b[j].isdigit():
            j += 1
        x, y = int(a[k:i] or 0), int(b[m:j] or 0)
        if x != y:
            return x - y
    return 0


def version_cmp(a: str, b: str) -> int:
    def split(v):
        epoch, _, rest = v.rpartition(":") if ":" in v else ("0", "", v)
        up, _, rev = rest.rpartition("-") if "-" in rest else (rest, "", "")
        return int(epoch or 0), up, rev
    ea, ua, ra = split(a)
    eb, ub, rb = split(b)
    return (ea - eb) or _cmp_part(ua, ub) or _cmp_part(ra, rb)


def read_indexes(snapshot: str) -> dict[str, dict]:
    """name -> the newest amd64 or all entry across SUITES and COMPONENTS."""
    pkgs: dict[str, dict] = {}
    base = SNAPSHOT_URL.format(snapshot=snapshot)
    for suite in SUITES:
        for comp in COMPONENTS:
            url = f"{base}dists/{suite}/{comp}/binary-amd64/Packages.xz"
            print(f"index {suite}/{comp}", flush=True)
            for p in parse_index(lzma.decompress(fetch(url)).decode("utf-8")):
                name = p["Package"]
                if name not in pkgs or version_cmp(p["Version"], pkgs[name]["Version"]) > 0:
                    pkgs[name] = p
    return pkgs


def deps(p: dict) -> list[list[str]]:
    """Depends and Pre-Depends as lists of alternatives, names only (versions and :any dropped)."""
    out = []
    for field in ("Pre-Depends", "Depends"):
        for group in filter(None, (g.strip() for g in p.get(field, "").split(","))):
            alts = [re.split(r"[\s(:\[]", a.strip(), maxsplit=1)[0] for a in group.split("|")]
            out.append([a for a in alts if a])
    return out


def resolve(pkgs: dict[str, dict]) -> list[str]:
    providers: dict[str, list[str]] = {}
    for name, p in pkgs.items():
        for prov in filter(None, (x.strip() for x in p.get("Provides", "").split(","))):
            providers.setdefault(re.split(r"[\s(]", prov, maxsplit=1)[0], []).append(name)
    chosen: set[str] = set()

    def pick(alts: list[str]) -> str | None:
        for a in alts:   # an alternative already chosen, or one that is a real package, or one that provides it
            if a in chosen or a in SKIP:
                return a
        for a in alts:
            if a in pkgs:
                return a
        for a in alts:
            for prov in sorted(providers.get(a, [])):
                return prov
        return None

    want = [[r] for r in ROOTS]
    while want:
        name = pick(want.pop())
        if name is None:
            continue
        if name in chosen or name in SKIP:
            continue
        if name not in pkgs:
            sys.exit(f"{name}: not in the snapshot")
        chosen.add(name)
        want += deps(pkgs[name])
    return sorted(chosen)


def write_lock(snapshot: str) -> None:
    pkgs = read_indexes(snapshot)
    names = resolve(pkgs)
    lines = ["# Written by installer/toolchain_linux.py --lock: the Ubuntu 24.04 package files of the player's Linux",
             "# toolchain, from the snapshot below. package filename sha256 size",
             f"snapshot {snapshot}"]
    lines += [f"{n} {pkgs[n]['Filename']} {pkgs[n]['SHA256']} {pkgs[n]['Size']}" for n in names]
    lines += [f"tool {n} {pkgs[n]['Filename']} {pkgs[n]['SHA256']} {pkgs[n]['Size']}" for n in TOOLS]
    for name, (url, _) in EXTRAS.items():
        data = fetch(url)
        lines.append(f"extra {name} {url} {hashlib.sha256(data).hexdigest()} {len(data)}")
    LOCK.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    total = sum(int(pkgs[n]["Size"]) for n in names)
    print(f"{len(names)} packages ({total / 2**20:.0f} MiB) -> {LOCK}")


def locked() -> tuple[str, list[tuple[str, str, str, int]], dict[str, tuple[str, str, int]],
                      dict[str, tuple[str, str, int]]]:
    snapshot, debs, extras, tools = "", [], {}, {}
    for line in LOCK.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if parts[0] == "snapshot":
            snapshot = parts[1]
        elif parts[0] == "extra":
            extras[parts[1]] = (parts[2], parts[3], int(parts[4]))
        elif parts[0] == "tool":
            tools[parts[1]] = (parts[2], parts[3], int(parts[4]))
        else:
            debs.append((parts[0], parts[1], parts[2], int(parts[3])))
    return snapshot, debs, extras, tools


def toolchain_id() -> str:
    """The lock and this script (its pruning, relocation and SDL3 version change the tree too)."""
    return hashlib.sha256(LOCK.read_bytes() + Path(__file__).read_bytes()).hexdigest()


# ---- the tree

class Tree:
    """The toolchain's files, path -> (mode, bytes) or (symlink, target), in memory until the zip is written."""

    def __init__(self) -> None:
        self.files: dict[str, tuple[int, bytes]] = {}
        self.links: dict[str, str] = {}

    def add_file(self, path: str, data: bytes, mode: int) -> None:
        self.links.pop(path, None)
        self.files[path] = (0o755 if mode & 0o111 else 0o644, data)

    def add_link(self, path: str, target: str) -> None:
        self.files.pop(path, None)
        self.links[path] = target


def dropped(rel: str) -> bool:
    if rel.startswith("usr/share/doc/"):
        return not rel.endswith("/copyright")
    if "/__pycache__/" in rel or rel.endswith(".pyc"):
        return True
    if rel.startswith("usr/lib/python3/dist-packages/numpy/") and "/tests/" in rel:
        return True
    return rel.startswith(DROP)


def relocated(pkg: str, rel: str) -> str:
    for prefix in RELOCATE.get(pkg, ()):
        if rel.startswith(prefix):
            return rel[len("usr/"):]
    return rel


def ar_members(data: bytes) -> dict[str, bytes]:
    if not data.startswith(b"!<arch>\n"):
        raise ValueError("not a .deb (ar) archive")
    out, pos = {}, 8
    while pos + 60 <= len(data):
        hdr = data[pos:pos + 60]
        name = hdr[:16].decode().strip().rstrip("/")
        size = int(hdr[48:58].decode().strip())
        out[name] = data[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
    return out


def unzstd(data: bytes) -> bytes:
    if zstd:
        return zstd.decompress(data)
    if not shutil.which("zstd"):
        sys.exit("Python 3.14 or newer, or the zstd command, is needed to unpack the packages")
    return subprocess.run(["zstd", "-dc"], input=data, capture_output=True, check=True).stdout


def open_tar(name: str, data: bytes) -> tarfile.TarFile:
    if name.endswith(".zst"):
        data = unzstd(data)
    elif name.endswith(".xz"):
        data = lzma.decompress(data)
    elif name.endswith(".gz"):
        import gzip
        data = gzip.decompress(data)
    return tarfile.open(fileobj=io.BytesIO(data))


def unpack_deb(pkg: str, data: bytes, tree: Tree, moved: dict[str, str]) -> int:
    members = ar_members(data)
    name = next(n for n in members if n.startswith("data.tar"))
    count = 0
    with open_tar(name, members[name]) as tar:
        for m in tar:
            rel = posixpath.normpath(m.name.removeprefix("./"))
            if rel in ("", ".") or rel.startswith("..") or m.isdir():
                continue
            new = relocated(pkg, rel)
            if new != rel:
                moved[rel] = new
            if dropped(new):
                continue
            if m.issym():
                tree.add_link(new, m.linkname)
                moved["@" + new] = rel   # where it was, for resolving a relative target (fix_links)
            elif m.islnk():
                tree.add_link(new, "/" + m.linkname.removeprefix("./"))   # a hard link: a link to the first copy
                moved["@" + new] = rel
            elif m.isfile():
                tree.add_file(new, tar.extractfile(m).read(), m.mode)
            count += 1
    return count


def fix_links(tree: Tree, moved: dict[str, str]) -> None:
    """Every link points, relative to itself, to where its target is in the tree: absolute targets become relative
    ones (the tree is a sysroot), and targets that RELOCATE moved are followed to their new place."""
    for path, target in list(tree.links.items()):
        orig = moved.get("@" + path, path)
        if target.startswith("/"):
            dest = posixpath.normpath(target.lstrip("/"))
        else:
            dest = posixpath.normpath(posixpath.join(posixpath.dirname(orig), target))
        dest = moved.get(dest, dest)
        if dest.startswith(".."):
            sys.exit(f"{path} -> {target} leaves the toolchain")
        tree.links[path] = posixpath.relpath(dest, posixpath.dirname(path) or ".")


def add_tar_files(tree: Tree, data: bytes, pick: dict[str, str]) -> None:
    """Files of an upstream tag's archive: pick maps a path inside its top folder (a file or a folder ending in /)
    to where it goes in the tree."""
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for m in tar:
            if not m.isfile():
                continue
            inner = m.name.split("/", 1)[1] if "/" in m.name else ""
            for src, dst in pick.items():
                if inner == src or (src.endswith("/") and inner.startswith(src)):
                    tree.add_file(dst + inner[len(src):] if src.endswith("/") else dst,
                                  tar.extractfile(m).read(), 0o644)


def add_sdl3(tree: Tree, prefix: Path) -> None:
    """SDL3's headers, shared library and licence from an install prefix (cmake --install of its tag)."""
    inc = prefix / "include" / "SDL3"
    lib = prefix / "lib"
    lic = prefix / "share" / "licenses" / "SDL3" / "LICENSE.txt"
    if not (inc / "SDL.h").is_file() or not lic.is_file():
        sys.exit(f"{prefix}: no SDL3 install (include/SDL3/SDL.h and share/licenses/SDL3/LICENSE.txt)")
    for f in sorted(inc.rglob("*")):
        if f.is_file():
            tree.add_file("usr/local/include/SDL3/" + f.relative_to(inc).as_posix(), f.read_bytes(), 0o644)
    sos = sorted(lib.glob("libSDL3.so*"))
    if not sos:
        sys.exit(f"{lib}: no libSDL3.so")
    for so in sos:
        rel = "usr/local/lib/" + so.name
        if so.is_symlink():
            tree.add_link(rel, Path(so.readlink()).name)
        else:
            tree.add_file(rel, so.read_bytes(), 0o755)
    tree.add_file("usr/local/share/licenses/SDL3/LICENSE.txt", lic.read_bytes(), 0o644)


def alternatives(tree: Tree) -> None:
    """Debian links libblas.so.3 and liblapack.so.3 through update-alternatives when it installs them, so the packages
    hold them only in a folder of their own; numpy needs them under their sonames."""
    for so in ("libblas.so.3", "liblapack.so.3"):
        name = so.split(".")[0][3:]
        for cand in (f"usr/lib/x86_64-linux-gnu/{name}/{so}", f"usr/lib/x86_64-linux-gnu/openblas-pthread/{so}"):
            if cand in tree.files or cand in tree.links:
                tree.add_link(f"usr/lib/x86_64-linux-gnu/{so}", posixpath.relpath(cand, "usr/lib/x86_64-linux-gnu"))
                break
        else:
            sys.exit(f"no {so} among the packages")


def elf_dynamic(data: bytes) -> tuple[bool, bool] | None:
    """For a dynamically linked x86-64 ELF program or shared library: (it is a program, it has a DT_RPATH or
    DT_RUNPATH). None for anything else (objects, archives, static programs, scripts)."""
    if data[:6] != b"\x7fELF\x02\x01" or len(data) < 64 or int.from_bytes(data[16:18], "little") not in (2, 3):
        return None
    phoff = int.from_bytes(data[32:40], "little")
    phentsize = int.from_bytes(data[54:56], "little")
    program, dyn = False, None
    for i in range(int.from_bytes(data[56:58], "little")):
        ph = data[phoff + i * phentsize:phoff + (i + 1) * phentsize]
        p_type = int.from_bytes(ph[0:4], "little")
        if p_type == 3:      # PT_INTERP: a program the dynamic loader starts
            program = True
        elif p_type == 2:    # PT_DYNAMIC
            dyn = (int.from_bytes(ph[8:16], "little"), int.from_bytes(ph[32:40], "little"))
    if dyn is None:
        return None
    has_path = False
    for off in range(dyn[0], dyn[0] + dyn[1] - 15, 16):
        tag = int.from_bytes(data[off:off + 8], "little")
        if tag == 0:         # DT_NULL
            break
        has_path |= tag in (15, 29)   # DT_RPATH, DT_RUNPATH
    return program, has_path


def set_rpaths(tree: Tree, patchelf: Path) -> None:
    """Every program in usr/ gets a DT_RPATH naming LIB_DIRS relative to itself ($ORIGIN), ahead of any path it had.
    The dynamic loader takes $ORIGIN of a program from /proc/self/exe, with links resolved, so a program run through a
    link (usr/bin/clang) still finds them. A DT_RPATH, unlike a DT_RUNPATH, is searched for every library the program
    loads that has no DT_RUNPATH of its own, numpy's dlopen()ed modules included, and before LD_LIBRARY_PATH, so the
    host's or the Steam Runtime's libraries never replace the toolchain's. Libraries that carry a DT_RUNPATH (LLVM's)
    get it as a DT_RPATH instead, which keeps their own entries and lets the program's be searched after them."""
    done = 0
    with tempfile.TemporaryDirectory() as tmp:
        f = Path(tmp) / "elf"
        for path, (mode, data) in sorted(tree.files.items()):
            info = elf_dynamic(data) if path.startswith("usr/") else None
            if not info or not (info[0] or info[1]):
                continue
            program, has_path = info
            f.write_bytes(data)
            old = []
            if has_path:
                out = subprocess.run([str(patchelf), "--print-rpath", str(f)], capture_output=True, text=True,
                                     check=True).stdout.strip()
                old = [p for p in out.split(":") if p]
            new = []
            if program:
                here = posixpath.dirname(path)
                new = ["$ORIGIN/" + posixpath.relpath(d, here) for d in LIB_DIRS]
            new += [p for p in old if p not in new]
            subprocess.run([str(patchelf), "--force-rpath", "--set-rpath", ":".join(new), str(f)], check=True)
            tree.files[path] = (mode, f.read_bytes())
            done += 1
    print(f"rpaths: {done} programs and libraries", flush=True)


def unpack_tool(name: str, data: bytes, dest: Path) -> Path:
    """usr/bin/<name> of a TOOLS package, as a program in dest."""
    members = ar_members(data)
    member = next(n for n in members if n.startswith("data.tar"))
    with open_tar(member, members[member]) as tar:
        for m in tar:
            if m.isfile() and posixpath.normpath(m.name.removeprefix("./")) == f"usr/bin/{name}":
                out = dest / name
                out.write_bytes(tar.extractfile(m).read())
                out.chmod(0o755)
                return out
    sys.exit(f"{name}: no usr/bin/{name} in its package")


DATE = (1980, 1, 1, 0, 0, 0)


def write_zip(tree: Tree, out: Path) -> None:
    tmp = out.with_suffix(".zip.tmp")
    entries = sorted([(p, False) for p in tree.files] + [(p, True) for p in tree.links])
    with zipfile.ZipFile(tmp, "w", allowZip64=False) as z:
        for path, is_link in entries:
            info = zipfile.ZipInfo(path, DATE)
            info.create_system = 3
            if is_link:
                info.external_attr = (stat.S_IFLNK | 0o777) << 16
                info.compress_type = zipfile.ZIP_STORED
                z.writestr(info, tree.links[path])
            else:
                mode, data = tree.files[path]
                info.external_attr = (stat.S_IFREG | mode) << 16
                info.compress_type = zipfile.ZIP_DEFLATED
                z.writestr(info, data, compresslevel=6)
    tmp.replace(out)


def build(out: Path, cache: Path | None, sdl3: Path | None) -> None:
    snapshot, debs, extras, tools = locked()
    if "patchelf" not in tools:
        sys.exit(f"{LOCK}: no tool patchelf line (run --lock)")
    base = SNAPSHOT_URL.format(snapshot=snapshot)
    tree, moved = Tree(), {}

    def get(name: str, url: str, digest: str) -> bytes:
        data = None
        if cache and (cache / name).is_file():
            data = (cache / name).read_bytes()
        if data is None or hashlib.sha256(data).hexdigest() != digest:
            print(f"download {url}", flush=True)
            data = fetch(url)
            if cache:
                cache.mkdir(parents=True, exist_ok=True)
                (cache / name).write_bytes(data)
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit(f"{name}: SHA-256 does not match the lock")
        return data

    for pkg, filename, digest, _ in debs:
        n = unpack_deb(pkg, get(Path(filename).name, base + filename, digest), tree, moved)
        print(f"  {pkg}: {n} files", flush=True)
    fix_links(tree, moved)
    alternatives(tree)
    vh_url, vh_sha, _ = extras["vulkan-headers"]
    add_tar_files(tree, get("vulkan-headers.tar.gz", vh_url, vh_sha),
                  {"include/": "usr/local/include/", "LICENSE.md": "usr/local/share/licenses/Vulkan-Headers/LICENSE.md"})
    vma_url, vma_sha, _ = extras["vma"]
    add_tar_files(tree, get("vma.tar.gz", vma_url, vma_sha),
                  {"include/vk_mem_alloc.h": "usr/local/include/vk_mem_alloc.h",
                   "LICENSE.txt": "usr/local/share/licenses/VulkanMemoryAllocator/LICENSE.txt"})
    if sdl3:
        add_sdl3(tree, sdl3)
    else:
        print("warning: no --sdl3: the toolchain has no SDL3 and cannot build the game (a test build only)")
    with tempfile.TemporaryDirectory() as tmp:
        pe_file, pe_sha, _ = tools["patchelf"]
        set_rpaths(tree, unpack_tool("patchelf", get(Path(pe_file).name, base + pe_file, pe_sha), Path(tmp)))
    tree.add_file("README.txt", NOTE.format(sdl3=SDL3_VERSION).encode(), 0o644)
    tree.add_file("toolchain.id", (toolchain_id() + "\n").encode(), 0o644)
    out.parent.mkdir(parents=True, exist_ok=True)
    write_zip(tree, out)
    size = sum(len(d) for _, d in tree.files.values())
    print(f"toolchain {toolchain_id()[:16]} -> {out} ({len(tree.files)} files, {len(tree.links)} links, "
          f"{size / 2**20:.0f} MiB unpacked, {out.stat().st_size / 2**20:.0f} MiB zipped)")


def extract(zip_path: Path, dest: Path) -> None:
    """Unpack a toolchain zip as the launcher does; where symbolic links cannot be made (Windows without the right),
    a link becomes a copy of its target, which is enough to compile against the tree."""
    links = []
    with zipfile.ZipFile(zip_path) as z:
        for info in z.infolist():
            mode = info.external_attr >> 16
            target = dest / info.filename
            target.parent.mkdir(parents=True, exist_ok=True)
            if stat.S_ISLNK(mode):
                links.append((target, z.read(info).decode()))
                continue
            target.write_bytes(z.read(info))
            target.chmod(stat.S_IMODE(mode) or 0o644)
    for _ in range(8):   # links to links: resolve in a few rounds
        left = []
        for link, to in links:
            if link.exists() or link.is_symlink():
                continue
            try:
                link.symlink_to(to)
            except OSError:
                src = (link.parent / to).resolve()
                if src.is_dir():
                    shutil.copytree(src, link)
                elif src.is_file():
                    shutil.copyfile(src, link)
                else:
                    left.append((link, to))
        links = left
    for link, to in links:
        print(f"warning: {link} -> {to}: no target")
    print(f"extracted {zip_path} -> {dest}")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--lock", metavar="SNAPSHOT", help="resolve the packages in this snapshot (YYYYMMDDTHHMMSSZ) and "
                                                       "rewrite the lock")
    ap.add_argument("--zip", type=Path, help="pack the locked toolchain into this zip")
    ap.add_argument("--cache", type=Path, help="keep downloaded files here")
    ap.add_argument("--sdl3", type=Path, help=f"install prefix of SDL3 {SDL3_VERSION} (include/, lib/, share/)")
    ap.add_argument("--extract", nargs=2, type=Path, metavar=("ZIP", "DIR"), help="unpack a toolchain zip")
    ap.add_argument("--id", action="store_true", help="print the toolchain id of the lock")
    a = ap.parse_args()
    if a.lock:
        write_lock(a.lock)
    if a.id:
        print(toolchain_id())
    if a.zip:
        build(a.zip.resolve(), a.cache, a.sdl3)
    if a.extract:
        extract(*a.extract)


if __name__ == "__main__":
    main()
