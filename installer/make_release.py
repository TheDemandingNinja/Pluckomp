"""Build a release's assets from our code: the launcher zip, the toolchain zip and release.json.

    python installer/make_release.py --launcher build/launcher/bin --xlate build/xlate --toolchain build/launcher/toolchain
    python3 installer/make_release.py --platform linux --launcher build/launcher/bin --xlate build/xlate \
        --toolchain build/launcher/toolchain-linux.zip
    python installer/make_release.py --merge build/release-windows build/release-linux --out build/release

writes into build/release/ (--out):

    Pluckomp-<version>-windows-x64.zip            Pluckomp.exe, SDL3.dll, libiconv-2.dll, README.txt and
                                                  versions/<version>/ (VERSION, LICENSE, recomp/, runtime/, tools/
                                                  without tools/vendor, xlate/, licenses/ of the launcher's
                                                  DLLs, game.json, toolchain.json)
    pluckomp-toolchain-<id16>-windows-x64.zip     the toolchain (installer/toolchain.py)
    Pluckomp-<version>-linux-x64.zip              (--platform linux) Pluckomp, libSDL3.so.0, README.txt and
                                                  versions/<version>/ as above
    pluckomp-toolchain-<id16>-linux-x64.zip       (--platform linux) the toolchain zip installer/toolchain_linux.py
                                                  made, copied under its id
    release.json                                  version, SHA-256 and size of each asset
    SHA256SUMS

--merge combines the release.json and SHA256SUMS of each platform's folder into --out and copies their assets there,
so one release.json lists every asset and each launcher finds its own zip in it.

The code comes from the files git tracks under --src (default: this checkout), read from disk. Every file that goes
into the launcher zip passes tools/check_content.py's checks, so nothing derived from the game can ship. The zips are
reproducible: sorted entries, fixed timestamps. Standard library only.
"""

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from check_content import problems_for  # noqa: E402

CODE = ["VERSION", "LICENSE", "THIRD_PARTY_NOTICES.md", "recomp", "runtime", "tools"]
LEFT_OUT = ("tools/vendor/", "tools/xlate/")   # the translator's sources: it ships prebuilt in xlate/
LAUNCHER_FILES = {"windows": ["Pluckomp.exe", "SDL3.dll", "libiconv-2.dll"], "linux": ["Pluckomp", "libSDL3.so.0"]}
XLATE_FILES = {"windows": ["pluckomp_xlate.exe", "pluckomp_xlate.id"], "linux": ["pluckomp_xlate", "pluckomp_xlate.id"]}
# The programs, which a Linux zip marks executable for the unzip tool a player uses (Unix mode bits in the entry).
EXECUTABLES = {"Pluckomp", "pluckomp_xlate"}
DATE = (1980, 1, 1, 0, 0, 0)


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def tracked(src: Path) -> list[str]:
    out = subprocess.run(["git", "-C", str(src), "ls-files", "-z", "--", *CODE], check=True,
                         capture_output=True).stdout
    files = [p for p in out.decode("utf-8").split("\0") if p]
    return sorted(p for p in files if not p.startswith(LEFT_OUT) and (src / p).is_file())


def add(z: zipfile.ZipFile, arc: str, data: bytes, unix: bool = False) -> None:
    info = zipfile.ZipInfo(arc, DATE)
    info.compress_type = zipfile.ZIP_DEFLATED
    executable = unix and arc.rsplit("/", 1)[-1] in EXECUTABLES
    info.external_attr = (0o100755 if executable else 0o100644 if unix else 0o644) << 16
    if unix:
        info.create_system = 3   # the mode bits are Unix ones, whatever host builds the zip
    z.writestr(info, data, compresslevel=6)


def toolchain_zip(toolchain: Path, out: Path) -> tuple[str, Path]:
    tc_id = (toolchain / "toolchain.id").read_text().strip()
    path = out / f"pluckomp-toolchain-{tc_id[:16]}-windows-x64.zip"
    if path.is_file():
        print(f"{path.name} is there")
        return tc_id, path
    tmp = path.with_suffix(".zip.tmp")
    files = sorted(p for p in toolchain.rglob("*") if p.is_file())
    with zipfile.ZipFile(tmp, "w", allowZip64=False) as z:
        for i, p in enumerate(files):
            add(z, p.relative_to(toolchain).as_posix(), p.read_bytes())
            if i % 2000 == 0:
                print(f"  toolchain {i}/{len(files)} files", flush=True)
    tmp.replace(path)
    return tc_id, path


def write_manifest(out: Path, version: str, toolchain: str | None, assets: dict[str, dict]) -> None:
    manifest = {"version": version, "toolchain": toolchain, "assets": assets}
    if toolchain is None:
        del manifest["toolchain"]
    # LF on every host, so `sha256sum -c SHA256SUMS` works on the file as downloaded.
    (out / "release.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    (out / "SHA256SUMS").write_text("".join(f"{v['sha256']}  {k}\n" for k, v in sorted(assets.items())),
                                    encoding="utf-8", newline="\n")


def merge(dirs: list[Path], out: Path) -> None:
    """One release.json and SHA256SUMS over the assets of each platform's release folder, copied into out."""
    out.mkdir(parents=True, exist_ok=True)
    version, toolchain, assets = None, None, {}
    for d in dirs:
        m = json.loads((d / "release.json").read_text(encoding="utf-8"))
        if version and m["version"] != version:
            sys.exit(f"{d}: version {m['version']}, the others {version}")
        version = m["version"]
        toolchain = toolchain or m.get("toolchain")
        for name, info in m["assets"].items():
            if sha256(d / name) != info["sha256"]:
                sys.exit(f"{d / name}: SHA-256 does not match its release.json")
            if d.resolve() != out.resolve():
                shutil.copy2(d / name, out / name)
            assets[name] = info
    write_manifest(out, version, toolchain, assets)
    for k, v in sorted(assets.items()):
        print(f"{k}: {v['size'] / 2**20:.1f} MiB, sha256 {v['sha256']}")
    print(f"release {version} -> {out}")


def linux_toolchain_zip(made: Path, out: Path) -> tuple[str, Path]:
    """The zip installer/toolchain_linux.py --zip made, under the name of its id."""
    with zipfile.ZipFile(made) as z:
        tc_id = z.read("toolchain.id").decode().strip()
    path = out / f"pluckomp-toolchain-{tc_id[:16]}-linux-x64.zip"
    if made.resolve() != path.resolve():
        shutil.copyfile(made, path)
    return tc_id, path


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--platform", choices=["windows", "linux"], default="linux" if sys.platform == "linux" else "windows")
    ap.add_argument("--launcher", type=Path, help="folder with the built launcher and its libraries")
    ap.add_argument("--xlate", type=Path, default=ROOT / "build" / "xlate", help="folder with the built translator and .id")
    ap.add_argument("--toolchain", type=Path, help="toolchain folder (Windows: installer/toolchain.py --out) or zip "
                                                    "(Linux: installer/toolchain_linux.py --zip)")
    ap.add_argument("--src", type=Path, default=ROOT, help="checkout to take the code from")
    ap.add_argument("--version", help="release version (default: VERSION of --src)")
    ap.add_argument("--out", type=Path, default=ROOT / "build" / "release")
    ap.add_argument("--merge", type=Path, nargs="+", metavar="DIR", help="combine these release folders into --out")
    a = ap.parse_args()
    if a.merge:
        merge(a.merge, a.out.resolve())
        return
    plat = a.platform
    if not a.launcher or not a.toolchain:
        ap.error("--launcher and --toolchain are needed")
    unix = plat == "linux"
    src = a.src.resolve()
    version = a.version or (src / "VERSION").read_text().strip()
    out = a.out.resolve()
    out.mkdir(parents=True, exist_ok=True)

    if plat == "windows":
        tc_id, tc_zip = toolchain_zip(a.toolchain.resolve(), out)
    else:
        tc_id, tc_zip = linux_toolchain_zip(a.toolchain.resolve(), out)
    tc_info = {"id": tc_id, "asset": tc_zip.name, "sha256": sha256(tc_zip), "size": tc_zip.stat().st_size}

    entries: list[tuple[str, bytes, Path | None]] = []   # archive name, bytes, file checked
    for name in LAUNCHER_FILES[plat]:
        entries.append((name, (a.launcher / name).read_bytes(), a.launcher / name))
    entries.append(("README.txt", (ROOT / "installer" / "README.md").read_bytes(), ROOT / "installer" / "README.md"))
    base = f"versions/{version}/"
    for rel in tracked(src):
        data = (src / rel).read_bytes()
        if rel == "VERSION":
            data = (version + "\n").encode()
        entries.append((base + rel, data, src / rel))
    for name in XLATE_FILES[plat]:
        entries.append((base + "xlate/" + name, (a.xlate / name).read_bytes(), a.xlate / name))
    if plat == "windows":
        # Licences of the launcher's DLLs (SDL3: zlib; libiconv: LGPL-2.1, loaded as a separate DLL), from the toolchain.
        lic = a.toolchain.resolve() / "share" / "licenses"
        for pkg in ("SDL3", "libiconv"):
            for f in sorted((lic / pkg).rglob("*")):
                if f.is_file():
                    entries.append((base + "licenses/" + f.relative_to(lic).as_posix(), f.read_bytes(), f))
    else:
        # The licence of the launcher's libSDL3.so.0 (zlib), which installer/build_launcher.py copies beside it.
        f = a.launcher / "licenses" / "SDL3.txt"
        entries.append((base + "licenses/SDL3/LICENSE.txt", f.read_bytes(), f))
    # The launcher's font (Baloo 2, built into the launcher) travels with its SIL Open Font License.
    ofl = ROOT / "installer" / "fonts" / "OFL.txt"
    entries.append((base + "licenses/Baloo2/OFL.txt", ofl.read_bytes(), ofl))
    entries.append((base + "game.json", (ROOT / "installer" / "game.json").read_bytes(), ROOT / "installer" / "game.json"))
    entries.append((base + "toolchain.json", (json.dumps(tc_info, indent=2) + "\n").encode(), None))

    bad = []
    for arc, _, path in entries:
        found = problems_for(path) if path is not None else problems_for(Path(arc))
        # The repository's size limit does not apply: the built programs are larger.
        bad += [f"{arc}: {p}" for p in found if "KiB limit" not in p]
    if bad:
        sys.exit("refusing to build the release:\n  " + "\n  ".join(bad))

    zip_path = out / f"Pluckomp-{version}-{plat}-x64.zip"
    tmp = zip_path.with_suffix(".zip.tmp")
    with zipfile.ZipFile(tmp, "w", allowZip64=False) as z:
        for arc, data, _ in sorted(entries, key=lambda e: e[0]):
            add(z, arc, data, unix)
    tmp.replace(zip_path)

    assets = {p.name: {"sha256": sha256(p), "size": p.stat().st_size} for p in (zip_path, tc_zip)}
    write_manifest(out, version, tc_id, assets)
    for k, v in assets.items():
        print(f"{k}: {v['size'] / 2**20:.1f} MiB, sha256 {v['sha256']}")
    print(f"release {version} -> {out}")


if __name__ == "__main__":
    main()
