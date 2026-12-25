"""Unpack ExeFS and RomFS from the user's own NSP / XCI files into the work folder.

Reads the inputs and the keys path from config.local.toml. For every Application or Patch title found it writes

    <work>/extract/<title id>/v<version>/exefs/    main, main.npdm, rtld, sdk, subsdk*
    <work>/extract/<title id>/v<version>/romfs/    the RomFS tree (base game only; see below)
    <work>/extract/<title id>/v<version>/manifest.json

and checks the SHA-256 of each ExeFS module against tools/data/exefs_hashes.json (check_hashes says which
differences stop it).

The RomFS is extracted for the newest version of each game only, since each copy is the full game data (11 GB for
Pikmin 4). An update's RomFS is a BKTR patch, rebuilt on top of the base game's RomFS, so the base game must be among
the inputs. --verify checks the RomFS against its IVFC hash tree before extracting.

--scan extracts nothing: it reads the list of titles in each input and prints one line per game or update (scan). The
launcher shows the player with it which version a file holds as soon as it is chosen.
"""

import argparse
import hashlib
import json
import shutil
import sys
import tomllib
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

from nx import FormatError
from nx.cnmt import CONTENT_PROGRAM, ContentMeta, read_cnmt
from nx.keys import Keys
from nx.nca import ENC_BKTR, FS_PFS0, FS_ROMFS, Nca
from nx.pfs import read_partition
from nx.romfs import iter_files
from nx.storage import FileStorage, Storage
from nx.ticket import read_ticket
from nx.xci import read_xci

ROOT = Path(__file__).resolve().parent.parent
HASHES = ROOT / "tools" / "data" / "exefs_hashes.json"
EXTRACTED_TYPES = ("Application", "Patch")
PATCH_BIT = 0x800  # an update's title id is its game's title id with this bit set


@dataclass
class Title:
    meta: ContentMeta
    files: dict[str, Storage]
    title_keys: dict[bytes, bytes]
    source: str

    @property
    def game_id(self) -> int:
        return self.meta.title_id & ~PATCH_BIT

    def program(self, keys: Keys) -> Nca:
        return program_nca(self.files, self.meta, keys, self.title_keys)


def open_container(storage: FileStorage) -> dict[str, Storage]:
    path = storage.path
    suffix = path.suffix.lower()
    if suffix in (".nsz", ".xcz"):
        raise FormatError(f"{path.name}: compressed {suffix} input is not supported yet; decompress it first")
    if suffix == ".xci":
        partitions = read_xci(storage)
        if "secure" not in partitions:
            raise FormatError(f"{path.name}: XCI has no secure partition")
        return partitions["secure"]
    return read_partition(storage)


def title_keys(files: dict[str, Storage]) -> dict[bytes, bytes]:
    keys = {}
    for name, storage in files.items():
        if name.lower().endswith(".tik"):
            rights_id, key = read_ticket(storage.read(0, storage.size))
            keys[rights_id] = key
    return keys


def content_metas(files: dict[str, Storage], keys: Keys, tks: dict[bytes, bytes]) -> list[ContentMeta]:
    metas = []
    for name, storage in files.items():
        if not name.lower().endswith(".cnmt.nca"):
            continue
        nca = Nca(storage, keys, tks)
        for info in nca.sections:
            for inner, data in read_partition(nca.data(info)).items():
                if inner.lower().endswith(".cnmt"):
                    metas.append(read_cnmt(data.read(0, data.size)))
    return metas


def program_nca(files: dict[str, Storage], meta: ContentMeta, keys: Keys, tks: dict[bytes, bytes]) -> Nca:
    ids = meta.contents.get(CONTENT_PROGRAM, [])
    if not ids:
        raise FormatError(f"title {meta.title_id:016X} lists no Program NCA")
    for nca_id in ids:
        if nca_id + ".nca" in files:
            return Nca(files[nca_id + ".nca"], keys, tks)
        if nca_id + ".ncz" in files:
            raise FormatError(f"{nca_id}.ncz is compressed; decompress the input first")
    raise FormatError(f"Program NCA {ids[0]}.nca is missing from the input")


def sha256_of(storage: Storage) -> str:
    h = hashlib.sha256()
    pos = 0
    while pos < storage.size:
        n = min(8 << 20, storage.size - pos)
        h.update(storage.read(pos, n))
        pos += n
    return h.hexdigest()


def romfs_section(nca: Nca):
    for info in nca.sections:
        if info.fs_type == FS_ROMFS:
            return info
    raise FormatError("the Program NCA has no RomFS section")


def extract_program(nca: Nca, out: Path, romfs: str | None, base: Callable[[], Storage] | None,
                    verify: bool) -> dict:
    """Extract ExeFS, and RomFS unless `romfs` gives the reason it is skipped. `base` opens the base game's RomFS
    section, which an update's RomFS is rebuilt on."""
    report: dict = {"exefs": {}, "romfs": "absent"}
    for info in nca.sections:
        if info.fs_type == FS_PFS0:
            pfs = read_partition(nca.data(info))
            if "main.npdm" not in pfs:
                continue  # the logo section is a PFS0 too
            (out / "exefs").mkdir(parents=True)
            for name, data in sorted(pfs.items()):
                data.copy_to(out / "exefs" / name)
                report["exefs"][name] = sha256_of(data)
        elif info.fs_type == FS_ROMFS:
            if romfs is not None:
                report["romfs"] = f"skipped ({romfs})"
                continue
            section = None
            if info.encryption == ENC_BKTR:
                if base is None:
                    raise FormatError("this update's RomFS needs the base game, which is not among the inputs")
                section = nca.patch_section(info, base())
            if verify:
                print("  verifying RomFS hashes")
                bad = nca.verify_ivfc(info, section, progress)
                print()
                if bad:
                    raise FormatError(f"{bad} RomFS blocks fail their IVFC hash; the dump or the keys are bad")
            report["romfs"] = extract_romfs(nca.data(info, section), out / "romfs")
            report["romfs"]["verified"] = verify
    if not report["exefs"]:
        raise FormatError("the Program NCA has no ExeFS")
    return report


def progress(done: int, total: int) -> None:
    if done == total or done % 20000 < 512:
        print(f"\r    {100 * done // total}%", end="", flush=True)


def extract_romfs(storage: Storage, out: Path) -> dict:
    count = total = 0
    for path, data in iter_files(storage):
        target = out / path
        target.parent.mkdir(parents=True, exist_ok=True)
        data.copy_to(target)
        count += 1
        total += data.size
        if count % 500 == 0:
            print(f"    {count} files, {total / 2**30:.2f} GiB")
    return {"files": count, "bytes": total}


# Files whose difference from the known-good table does not stop the install: main.npdm holds the release's ACID
# signature and public key (cartridge, eShop and other dumps of one version differ there) and launch settings the
# runtime checks itself (runtime/boot.c check_npdm). The code modules are what the generated C is made from.
METADATA_FILES = {"main.npdm"}


def check_hashes(meta: ContentMeta, exefs: dict[str, str], known: dict, built: bool) -> bool:
    """Compare against the known-good table. Returns False when a difference makes the dump unusable.

    A file may list several accepted hashes. Only the code modules of a version that gets built must match: built is
    True for the newest version of each game among the inputs, whose ExeFS recomp/gen.py turns into C. The ExeFS of
    the base game under an update and of older updates is not used (the base game gives only its RomFS, which the
    update's patch is rebuilt on), and main.npdm is metadata (METADATA_FILES); a difference there is reported and
    accepted, so a clean dump from another release or dump tool is not refused for files the build never reads."""
    expected = known.get(f"{meta.title_id:016X}", {}).get(str(meta.version))
    if expected is None:
        print(f"  v{meta.version} is not in {HASHES.name}; its hashes are in the manifest. "
              "Add them if this is a clean dump of a released version.")
        return True
    ok = True
    noted = False
    for name in sorted(set(expected) | set(exefs)):
        accepted = expected.get(name)
        if isinstance(accepted, str):
            accepted = [accepted]
        if exefs.get(name) in (accepted or []):
            continue
        want = " or ".join(accepted) if accepted else "no such file"
        if built and name not in METADATA_FILES:
            print(f"  MISMATCH {name}: expected {want}, got {exefs.get(name)}")
            ok = False
        else:
            why = "it is metadata" if name in METADATA_FILES else f"v{meta.version}'s code is not built"
            print(f"  note: {name} differs from the known-good hash ({want}, got {exefs.get(name)}); "
                  f"accepted, {why}")
            noted = True
    if ok:
        print(f"  ExeFS {'is usable against' if noted else 'matches'} the known-good hashes for v{meta.version}")
    return ok


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", type=Path, default=ROOT / "config.local.toml")
    parser.add_argument("--no-romfs", action="store_true", help="extract ExeFS only")
    parser.add_argument("--force", action="store_true", help="extract again over a finished extraction")
    parser.add_argument("--scan", action="store_true", help="only say which titles and versions the inputs hold")
    parser.add_argument("--verify", action="store_true", help="check the RomFS against its IVFC hashes first")
    args = parser.parse_args()

    if not args.config.is_file():
        print(f"{args.config} not found: copy config.example.toml to config.local.toml and fill it in.")
        return 2
    config = tomllib.loads(args.config.read_text(encoding="utf-8"))
    # Relative paths in the config are relative to the repository root, wherever the tool is run from.
    inputs = [ROOT / config["input"]["base"]] + [ROOT / p for p in config["input"].get("updates", [])]
    work = ROOT / config.get("work", {}).get("dir", "build")
    try:
        keys = Keys.load(ROOT / config["input"]["keys"])
    except (FormatError, OSError) as e:
        print(f"error: the keys file is not usable: {e}")
        return 2
    known = json.loads(HASHES.read_text(encoding="utf-8"))

    opened: list[FileStorage] = []
    try:
        # Open every input first: an update's RomFS is rebuilt from the base game in another file.
        titles, ok = open_titles(inputs, keys, opened, quiet=args.scan)
        if args.scan:
            return 0 if ok else 1

        newest: dict[int, int] = {}
        for t in titles:
            newest[t.game_id] = max(newest.get(t.game_id, -1), t.meta.version)
        for t in titles:
            ok &= extract_title(t, titles, newest[t.game_id], keys, work, known, args)
    finally:
        for storage in opened:
            storage.close()
    return 0 if ok else 1


def open_titles(inputs: list[Path], keys: Keys, opened: list[FileStorage], quiet: bool) -> tuple[list[Title], bool]:
    """The games and updates in the input files, and whether every file could be read. The files stay open, in opened.

    quiet is --scan: the lines are then for the launcher (installer/src/tasks.c scan_files), one per title as
    `title <title id> v<version> <type> <file name>`, and `error: <file name>: <why>` for a file that cannot be read."""
    titles, ok = [], True
    for path in inputs:
        if not quiet:
            print(f"{path.name}")
        try:
            storage = FileStorage(path)
            opened.append(storage)
            files = open_container(storage)
            tks = title_keys(files)
            for meta in content_metas(files, keys, tks):
                if quiet:
                    print(f"title {meta.title_id:016X} v{meta.version} {meta.type_name} {path.name}")
                else:
                    print(f"  {meta.type_name} {meta.title_id:016X} v{meta.version}")
                if meta.type_name in EXTRACTED_TYPES:
                    titles.append(Title(meta, files, tks, path.name))
        except (FormatError, OSError) as e:
            print(f"error: {path.name}: {e}" if quiet else f"  error: {e}")
            ok = False
    return titles, ok


def extract_title(t: Title, titles: list[Title], newest: int, keys: Keys, work: Path, known: dict, args) -> bool:
    meta = t.meta
    print(f"{meta.type_name} {meta.title_id:016X} v{meta.version} ({t.source})")
    if args.no_romfs:
        skip = "--no-romfs"
    elif meta.version != newest:
        skip = f"v{newest} is newer"
    else:
        skip = None
    out = work / "extract" / f"{meta.title_id:016X}" / f"v{meta.version}"
    manifest_path = out / "manifest.json"
    if manifest_path.is_file() and not args.force:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        if skip is not None or isinstance(manifest.get("romfs"), dict):
            print(f"  already extracted to {out}")
            return check_hashes(meta, manifest["exefs"], known, meta.version == newest)

    def base() -> Storage:
        games = [g for g in titles if g.meta.type_name == "Application" and g.meta.title_id == t.game_id]
        if not games:
            raise FormatError(f"base game {t.game_id:016X} is not among the inputs")
        nca = games[0].program(keys)
        return nca.open_section(romfs_section(nca))

    try:
        partial = out.with_name(out.name + ".partial")
        shutil.rmtree(partial, ignore_errors=True)
        report = extract_program(t.program(keys), partial, skip,
                                 base if meta.type_name == "Patch" else None, args.verify)
        manifest = {"title_id": f"{meta.title_id:016X}", "version": meta.version,
                    "type": meta.type_name, "source": t.source, **report}
        (partial / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        shutil.rmtree(out, ignore_errors=True)
        partial.rename(out)
    except (FormatError, OSError) as e:
        print(f"  error: {e}")
        return False
    print(f"  extracted to {out}")
    return check_hashes(meta, report["exefs"], known, meta.version == newest)


if __name__ == "__main__":
    sys.exit(main())
