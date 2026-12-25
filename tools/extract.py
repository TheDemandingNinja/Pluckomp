"""Unpack ExeFS and RomFS from the user's own NSP / XCI files into the work folder.

Reads the inputs and the keys path from config.local.toml. For every Application or Patch title found it writes

    <work>/extract/<title id>/v<version>/exefs/    main, main.npdm, rtld, sdk, subsdk*
    <work>/extract/<title id>/v<version>/romfs/    the RomFS tree (base game only; see below)
    <work>/extract/<title id>/v<version>/manifest.json

and checks the SHA-256 of each ExeFS module against tools/data/exefs_hashes.json. That is a table of the builds we know,
not of the only ones allowed: a dump stops here when its own hashes show that it is damaged (check_hashes).

A file's format comes from its content and its version from its content meta, never from its name or from whether it is
listed as the base game or as an update.

The RomFS is extracted for the newest version of each game only, since each copy is the full game data (11 GB for
Pikmin 4). A [build] table in the config (title, version; the launcher writes it) names the update to build instead:
then only that one is extracted, whatever else the files hold, and what else cannot be read in them is only reported. An update's RomFS is a BKTR patch, rebuilt on top of the base game's RomFS, so the base game must be among
the inputs. --verify checks the RomFS against its IVFC hash tree before extracting.

--scan extracts nothing: it reads the list of titles in each input and prints one line per game or update (scan). The
launcher shows the player with it which version a file holds as soon as it is chosen.
"""

import argparse
import hashlib
import json
import shutil
import struct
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
from nx.xci import header_offset, read_xci

ROOT = Path(__file__).resolve().parent.parent
HASHES = ROOT / "tools" / "data" / "exefs_hashes.json"
EXTRACTED_TYPES = ("Application", "Patch")
UNREADABLE = (FormatError, OSError, struct.error, UnicodeDecodeError)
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
    """The files in an NSP or in an XCI's secure partition. The content says which it is, so a file with another
    extension, or none, opens too."""
    if header_offset(storage) is not None:
        files = read_xci(storage)
    elif storage.size >= 0x10 and storage.read(0, 4) in (b"PFS0", b"HFS0"):
        files = read_partition(storage)
    else:
        raise FormatError("this is not a Switch game file (NSP or XCI)")
    return {name.lower(): data for name, data in files.items()}     # content meta names NCAs in lower case hex


def title_keys(files: dict[str, Storage], keys: Keys) -> dict[bytes, bytes]:
    """Encrypted title keys by rights id: those of title.keys, then of the tickets in the file. A ticket that cannot be
    used is passed over; opening an NCA that needs it says so (nx/nca.py)."""
    found = keys.title_keys()
    for name, storage in files.items():
        if name.endswith(".tik"):
            try:
                rights_id, key = read_ticket(storage.read(0, storage.size))
                found[rights_id] = key
            except UNREADABLE as e:
                print(f"  note: {name}: {e}")
    return found


def content_metas(files: dict[str, Storage], keys: Keys, tks: dict[bytes, bytes],
                  problems: list[str]) -> list[ContentMeta]:
    """The content meta of every title in the file. What cannot be read goes to problems, as the other titles beside it
    may be all that is needed."""
    metas = []
    for name, storage in files.items():
        if not name.endswith(".cnmt.nca"):
            continue
        try:
            nca = Nca(storage, keys, tks)
            for info in nca.sections:
                for inner, data in read_partition(nca.data(info)).items():
                    if inner.lower().endswith(".cnmt"):
                        metas.append(read_cnmt(data.read(0, data.size)))
        except UNREADABLE as e:
            problems.append(str(e))
    return metas


def program_nca(files: dict[str, Storage], meta: ContentMeta, keys: Keys, tks: dict[bytes, bytes]) -> Nca:
    ids = meta.contents.get(CONTENT_PROGRAM, [])
    if not ids:
        raise FormatError(f"title {meta.title_id:016X} lists no Program NCA")
    for nca_id in ids:
        if nca_id + ".nca" in files:
            return Nca(files[nca_id + ".nca"], keys, tks)
        if nca_id + ".ncz" in files:
            raise FormatError("compressed NSZ and XCZ files are not supported yet; decompress it to NSP or XCI first")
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
    report: dict = {"exefs": {}, "exefs_intact": False, "romfs": "absent"}
    for info in nca.sections:
        if info.fs_type == FS_PFS0:
            pfs = read_partition(nca.data(info))
            if "main.npdm" not in pfs:
                continue  # the logo section is a PFS0 too
            (out / "exefs").mkdir(parents=True)
            for name, data in sorted(pfs.items()):
                data.copy_to(out / "exefs" / name)
                report["exefs"][name] = sha256_of(data)
            report["exefs_intact"] = nca.verify_sha256(info)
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


# main.npdm holds the release's ACID signature and public key (cartridge, eShop and other dumps of one version differ
# there) and launch settings the runtime checks itself (runtime/boot.c check_npdm). The code modules are what the
# generated C is made from.
METADATA_FILES = {"main.npdm"}
CODE_MODULES = ("main", "sdk", "subsdk0", "rtld")


def check_hashes(meta: ContentMeta, manifest: dict, known: dict, built: bool) -> tuple[bool, list[str]]:
    """Whether the extracted ExeFS can be used, and what to say about it.

    Only the code modules of the version that gets built matter (built). The ExeFS of the base game under an update and
    of older updates is not used: the base game gives only its RomFS, which the update's patch is rebuilt on. A module
    that is not in the known-good table is refused only when the hash tree of the NCA it came from does not match it
    (exefs_intact): then the dump or the keys are bad. With a matching tree the dump is as it was published, and the
    table lacks that release; the patches and hooks tied to a version check the code they change and leave out what does
    not fit."""
    exefs, version = manifest["exefs"], f"v{meta.version}"
    expected = known.get(f"{meta.title_id:016X}", {}).get(str(meta.version))
    table = expected or {}
    differ = []
    for name in sorted(set(table) | set(exefs)):
        accepted = table.get(name, [])
        if exefs.get(name) not in ([accepted] if isinstance(accepted, str) else accepted):
            differ.append(name)
    if not differ:
        return True, [f"ExeFS matches the known-good hashes for {version}"]
    notes = [f"note: {version} is not in {HASHES.name}"] if expected is None else [
        f"note: {name} differs from the known-good hash for {version} (got {exefs.get(name)})" for name in differ]
    if not built:
        return True, notes + [f"accepted: {version}'s code is not built"]
    if not set(differ) - METADATA_FILES:
        return True, notes + [f"accepted: the code of {version} matches, and main.npdm is metadata"]
    missing = [name for name in CODE_MODULES if name not in exefs]
    if missing:
        return False, notes + [f"DAMAGED: {version} has no {', '.join(missing)}"]
    if not manifest.get("exefs_intact"):
        return False, notes + [f"DAMAGED: the code of {version} does not match the hashes in its own file"]
    return True, notes + [f"accepted: the file's own hashes match, so this is an intact dump of a build of {version} we "
                          "have not seen. Please report the hashes above or in the manifest"]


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

    build = config.get("build")
    target = (int(build["title"], 16), build["version"]) if build else None

    opened: list[FileStorage] = []
    try:
        # Open every input first: an update's RomFS is rebuilt from the base game in another file.
        titles, ok = open_titles(inputs, keys, opened, args.scan, target)
        if args.scan:
            return 0 if ok else 1

        wanted = [t for t in titles if (t.meta.title_id, t.meta.version) == target]
        if wanted:
            # More than one file may hold it (a merged base game and the update beside it): one good copy is enough.
            return 0 if any(extract_title(t, titles, target[1], keys, work, known, args) for t in wanted) else 1

        newest: dict[int, int] = {}
        for t in titles:
            newest[t.game_id] = max(newest.get(t.game_id, -1), t.meta.version)
        for t in titles:
            ok &= extract_title(t, titles, newest[t.game_id], keys, work, known, args)
    finally:
        for storage in opened:
            storage.close()
    return 0 if ok else 1


def open_titles(inputs: list[Path], keys: Keys, opened: list[FileStorage], quiet: bool,
                target: tuple[int, int] | None) -> tuple[list[Title], bool]:
    """The games and updates in the input files, and whether every file could be read. The files stay open, in opened.
    With a target (title id, version) only that game's titles count.

    quiet is --scan: the lines are then for the launcher (installer/src/tasks.c scan_files), one per title as
    `title <title id> v<version> <type> <file name>`, and `error: <file name>: <why>` for what cannot be read. The
    header of each title's program is read too, so a missing key or ticket and a compressed file show here already."""
    titles, ok = [], True
    for path in inputs:
        if not quiet:
            print(f"{path.name}")
        problems: list[str] = []
        try:
            storage = FileStorage(path)
            opened.append(storage)
            files = open_container(storage)
            tks = title_keys(files, keys)
            for meta in content_metas(files, keys, tks, problems):
                if target and meta.title_id | PATCH_BIT != target[0]:
                    continue
                if meta.type_name in EXTRACTED_TYPES:
                    title = Title(meta, files, tks, path.name)
                    try:
                        title.program(keys)
                    except UNREADABLE as e:
                        problems.append(f"{meta.type_name} v{meta.version}: {e}")
                        continue
                    titles.append(title)
                if quiet:
                    print(f"title {meta.title_id:016X} v{meta.version} {meta.type_name} {path.name}")
                else:
                    print(f"  {meta.type_name} {meta.title_id:016X} v{meta.version}")
        except UNREADABLE as e:
            problems.append(str(e))
        for why in dict.fromkeys(problems):
            print(f"error: {path.name}: {why}" if quiet else f"  error: {why}")
        ok &= not problems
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
            usable, notes = check_hashes(meta, manifest, known, meta.version == newest)
            if usable:
                print(f"  already extracted to {out}")
                print("".join(f"  {n}\n" for n in notes), end="")
                return True
            # From a bad dump, or from before exefs_intact: the files chosen now may be better ones.
            print("  the extracted files cannot be used; extracting again")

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
    except UNREADABLE as e:
        print(f"  error: {e}")
        return False
    print(f"  extracted to {out}")
    usable, notes = check_hashes(meta, report, known, meta.version == newest)
    print("".join(f"  {n}\n" for n in notes), end="")
    return usable


if __name__ == "__main__":
    sys.exit(main())
