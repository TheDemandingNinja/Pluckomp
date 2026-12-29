"""Test the mods folder without the game: the scanner the game and the launcher share (runtime/mods_scan.c) and the
launcher's Mods page model (installer/src/mods.c), on made-up mods. Built as prefs_test.py is.

    python tests/launcher/mods_test.py
"""

import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

from prefs_test import ROOT, build

sys.path.insert(0, str(ROOT / "tests"))
from make_test_mod import write_pak, write_store  # noqa: E402

PAKS = "Carrot4/Content/Paks"
TITLE = "0100B7C00933A000"


def chunk(n: int) -> bytes:
    return struct.pack("<QHBB", n, 0, 0, 2)


def store(stem: Path, container: int, chunks: list[int], version: int = 2, partitions: int = 0) -> None:
    header = struct.pack("<QHBB", container, 0, 0, 10)
    write_store(stem, container, {header: b"head", **{chunk(n): b"data" * 9 for n in chunks}}, version, partitions)


def loose(path: Path, text: str = "x") -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def main() -> None:
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as temp:
        folder = Path(temp)
        src = ROOT / "installer" / "src"
        exe, env = build(folder, "mods_test", units=[src / "mods.c", ROOT / "runtime" / "mods_scan.c"])
        count = 0

        def run(d: Path, *args) -> dict:
            r = subprocess.run([exe, d, *map(str, args)], env=env, timeout=60, capture_output=True, encoding="utf-8")
            assert r.returncode == 0, (r.returncode, r.stdout, r.stderr)
            out = {"mods": {}, "names": [], "raw": r.stdout, "err": ""}
            for line in r.stdout.splitlines():
                f = line.split("|")
                if len(f) == 6:
                    out["names"].append(f[1])
                    out["mods"][f[1]] = dict(on=f[0][0] == "+", used=f[0][1] == "1", warn=f[0][2] == "1",
                                             files=int(f[2]), paks=int(f[3]), problem=f[4], note=f[5])
                elif line.startswith("fingerprint "):
                    out["print"] = line.split()[1]
                elif line.startswith("rc "):
                    out["rc"] = int(line[3:])
            return out

        def check(what: str, ok, got) -> None:
            nonlocal count
            count += 1
            assert ok, f"{what}: {got}"

        # ---- each layout a mod comes in, and each reason to refuse one
        d = folder / "layouts"
        r = run(d, "list")
        check("no mods folder", r["names"] == [] and r["print"] == "0" * 16, r["raw"])
        m = d / "mods"
        good = {"A romfs": "romfs", "B contents": f"contents/{TITLE}/romfs", "C atmosphere": f"atmosphere/contents/{TITLE}/romfs",
                "D title": f"{TITLE.lower()}/romfs", "E wrapped": "Some Mod v1.2/romfs", "F update id": "0100B7C00933A800/romfs"}
        for name, at in good.items():
            loose(m / name / at / "Carrot4/Content/a.txt")
            store(m / name / at / PAKS / "~mods/X_P", 100 + len(name), [ord(name[0])])
        store(m / "G bare/deep/er/Bare_9_P", 7, [70])
        write_pak(m / "H pak only/Text_P.pak", {"a/b.txt": b"hi"})
        loose(m / "Ünï côdé + 日本/romfs/x.txt")
        loose(m / "H pak only/readme.txt")
        loose(m / ".adding/half/romfs/x.txt")
        loose(m / "stray file.txt")
        loose(m / "code pchtxt/exefs/p.pchtxt")
        loose(m / "code ips/exefs_patches/p/0011.ips")
        loose(m / "code subsdk/exefs/subsdk9")
        loose(m / "other game/contents/0100F2C0115B6000/romfs/a.txt")
        loose(m / "empty/readme.txt")
        for name in ("no pak", "no ucas", "no utoc", "cut ucas", "cut utoc"):
            store(m / name / "S_P", 9, [1])
        (m / "no pak/S_P.pak").unlink()
        (m / "no ucas/S_P.ucas").unlink()
        (m / "no utoc/S_P.utoc").unlink()
        (m / "cut ucas/S_P.ucas").write_bytes(b"1234")
        t = m / "cut utoc/S_P.utoc"
        t.write_bytes(t.read_bytes()[:150])
        store(m / "I UE 4.27/S_P", 9, [1], version=3, partitions=1)
        store(m / "split ucas/S_P", 9, [1], version=3, partitions=2)
        store(m / "new engine/S_P", 9, [1], version=5)
        write_pak(m / "encrypted/S_P.pak", {"a": b"b"}, encrypted=True)
        loose(m / "not a pak/S_P.pak", "hello")
        store(m / "encrypted utoc/S_P", 9, [1])
        t = m / "encrypted utoc/S_P.utoc"
        b = bytearray(t.read_bytes())
        b[80] = 2
        t.write_bytes(b)
        write_pak(m / "oodle/S_P.pak", {"a": b"b"})
        t = m / "oodle/S_P.pak"
        b = bytearray(t.read_bytes())
        b[-160:-155] = b"Oodle"
        t.write_bytes(b)
        why = {"code pchtxt": "changes the game's code (p.pchtxt)", "code ips": "changes the game's code",
               "code subsdk": "(subsdk9)", "other game": "another game (title 0100F2C0115B6000)", "empty": "no romfs folder",
               "no pak": "S_P.pak is missing", "no ucas": "S_P.ucas is missing", "no utoc": "S_P.utoc is missing",
               "cut ucas": "S_P.ucas is damaged", "cut utoc": "S_P.utoc is", "new engine": "newer Unreal Engine",
               "split ucas": "newer Unreal Engine",
               "encrypted": "encrypted", "encrypted utoc": "encrypted", "not a pak": "not an Unreal pak", "oodle": "Oodle"}
        r = run(d, "list")
        for name in good:
            e = r["mods"][name]
            check(name, e["used"] and e["files"] == 1 and e["paks"] == 1, e)
        check("bare", r["mods"]["G bare"]["used"] and r["mods"]["G bare"]["paks"] == 1, r["raw"])
        check("pak only", r["mods"]["H pak only"]["used"], r["raw"])
        check("an unsplit 4.27 container", r["mods"]["I UE 4.27"]["used"], r["raw"])
        check("unicode name", r["mods"]["Ünï côdé + 日本"]["used"], r["raw"])
        for name, text in why.items():
            e = r["mods"][name]
            check(name, not e["used"] and text in e["problem"], e)
        check("nothing else is listed", len(r["names"]) == len(good) + 4 + len(why), r["names"])
        check("same loose file", r["mods"]["B contents"]["warn"] and "A romfs, higher" in r["mods"]["B contents"]["note"]
              and "Wins over B contents in 1 file." in r["mods"]["A romfs"]["note"], r["raw"])

        # ---- order, switches, mods.txt
        d = folder / "order"
        m, state = d / "mods", d / "profile/mods.txt"
        store(m / "one/A_P", 1, [1, 2, 3])
        store(m / "two/B_P", 2, [2, 3, 4])
        store(m / "three/C_P", 2, [9])
        r = run(d, "list")
        first = r["print"]
        check("sorted by name, all on", r["names"] == ["one", "three", "two"] and all(e["used"] for e in r["mods"].values()), r["raw"])
        check("chunks both change", "Wins over two in 2 files." in r["mods"]["one"]["note"]
              and "one, higher in the list, replaces 2 of its files." in r["mods"]["two"]["note"], r["raw"])
        check("same container id", "same container id as two" in r["mods"]["three"]["note"] and r["mods"]["three"]["warn"], r["raw"])
        check("looking writes nothing", not state.exists(), state)
        r = run(d, "up", "two")
        r = run(d, "up", "two")
        check("moved to the top", r["names"] == ["two", "one", "three"] and "Wins over one" in r["mods"]["two"]["note"], r["raw"])
        check("order kept", run(d, "list")["names"] == ["two", "one", "three"], r["raw"])
        check("the top stays", run(d, "up", "two")["names"] == ["two", "one", "three"], r["raw"])
        check("order is part of the fingerprint", r["print"] != first, r["print"])
        r = run(d, "off", "one")
        check("one off", not r["mods"]["one"]["used"] and not r["mods"]["one"]["on"] and r["mods"]["two"]["used"], r["raw"])
        r = run(d, "off")
        check("all off", not any(e["used"] for e in r["mods"].values()) and r["mods"]["two"]["on"] and r["print"] == "0" * 16, r["raw"])
        store(m / "alpha/N_P", 5, [50])
        r = run(d, "on")
        check("a new mod is on and on top", r["names"] == ["alpha", "two", "one", "three"] and r["mods"]["alpha"]["used"]
              and not r["mods"]["one"]["used"], r["raw"])
        check("mods.txt", state.read_text(encoding="utf-8").splitlines()[-5:] ==
              ["mods = on", "+ alpha", "+ two", "- one", "+ three"], state.read_text(encoding="utf-8"))
        state.write_bytes(b"\xef\xbb\xbfMODS=OFF\r\n- three\r\n+ gone\r\n+ one\r\nnonsense\r\n+ one\r\n- one")
        r = run(d, "list")
        check("written by hand", r["names"] == ["alpha", "two", "three", "one"] and "mods off" in r["raw"]
              and not r["mods"]["three"]["on"] and r["mods"]["one"]["on"], r["raw"])

        # ---- adding
        d = folder / "adding"
        m = d / "mods"
        d.mkdir()
        away = folder / "downloads"
        store(away / "Folder Mod/romfs" / PAKS / "~mods/F_P", 1, [1])
        store(away / "Trio_P", 2, [2])
        for name, files in {"Zip Mod.zip": {"Zip Mod/romfs/a/b.txt": "b", "Zip Mod/romfs/a/": ""}, "evil.zip": {"../../out.txt": "no", "romfs/a.txt": "a"},
                            "junk.zip": {"readme.txt": "?"}, "code.zip": {"exefs/a.ips": "?"}}.items():
            with zipfile.ZipFile(away / name, "w", zipfile.ZIP_DEFLATED) as z:
                for n, text in files.items():
                    z.writestr(n, text)
        for name in ("mod.7z", "mod.rar", "mod.txt", "torn.zip"):
            loose(away / name)
        (away / "nothing").mkdir()
        r = run(d, "add", away / "Folder Mod", away / "Zip Mod.zip", away / "Trio_P.ucas", away / "Trio_P.pak", away / "Trio_P.utoc")
        check("a set dropped file by file is one mod", "queued 3" in r["raw"], r["raw"])
        check("added", r["rc"] == 0 and sorted(r["names"]) == ["Folder Mod", "Trio_P", "Zip Mod"]
              and all(e["used"] for e in r["mods"].values()), r["raw"])
        check("whole set", sorted(p.name for p in (m / "Trio_P").iterdir()) == ["Trio_P.pak", "Trio_P.ucas", "Trio_P.utoc"], r["raw"])
        same = [p.relative_to(away) for p in (away / "Folder Mod").rglob("*") if p.is_file()]
        check("same bytes", len(same) == 3 and all((m / p).read_bytes() == (away / p).read_bytes() for p in same), same)
        for name, exts in {"Caps_P": (".PAK", ".UTOC", ".UCAS"), "Mixed_P": (".pak", ".UTOC", ".Ucas")}.items():
            store(away / name, 3, [3])   # one set on Windows, which ignores case; on Linux only if the launcher does
            for ext in exts:
                (away / (name + ext.lower())).rename(away / (name + ext))
            r = run(d, "add", *(away / (name + ext) for ext in reversed(exts)))
            got = sorted(p.name for p in (m / name).iterdir())
            check(f"extensions in capitals: {name}", "queued 1" in r["raw"] and r["mods"][name]["used"]
                  and got == sorted(name + ext for ext in exts), (r["raw"], got))
            shutil.rmtree(m / name)
        store(away / "Alone_P", 4, [4])
        r = run(d, "add", away / "Alone_P.utoc")
        check("a set dropped by its .utoc alone", r["rc"] == 0 and r["mods"]["Alone_P"]["used"]
              and len(list((m / "Alone_P").iterdir())) == 3, r["raw"])
        shutil.rmtree(m / "Alone_P")
        if sys.platform == "win32":   # where names that differ in case are one name, before the extension too
            store(away / "Case_P", 5, [5])
            (away / "Case_P.utoc").rename(away / "case_p.utoc")
            (away / "Case_P.ucas").rename(away / "CASE_P.UCAS")
            r = run(d, "add", away / "case_p.utoc", away / "CASE_P.UCAS", away / "Case_P.pak")
            got = sorted(p.name for p in (m / "Case_P").iterdir())
            check("a set named in different cases", "queued 1" in r["raw"] and r["mods"]["Case_P"]["used"]
                  and got == ["Case_P.UCAS", "Case_P.pak", "Case_P.utoc"], (r["raw"], got))
            shutil.rmtree(m / "Case_P")
        for name, text in {"Folder Mod": "already has one", "evil.zip": "refusing entry", "junk.zip": "no romfs folder",
                           "code.zip": "changes the game's code", "mod.7z": "Unpack it yourself", "mod.rar": "Unpack it yourself",
                           "mod.txt": "A mod is a .zip", "torn.zip": "not a zip", "nothing": "no romfs folder"}.items():
            r = run(d, "add", away / name)
            check(f"refused: {name}", r["rc"] == 1 and text in r["raw"] and len(r["names"]) == 3, r["raw"])
        r = run(d, "add", m / "Zip Mod")
        check("from the mods folder itself", "already" in r["raw"] and len(r["names"]) == 3, r["raw"])
        loose(d / "romfs/a.txt")
        r = run(d, "add", d)
        check("a folder around the launcher", r["rc"] == 1 and "own folder" in r["raw"], r["raw"])
        check("nothing left behind", sorted(p.name for p in m.iterdir()) == ["Folder Mod", "Trio_P", "Zip Mod"]
              and not (folder / "out.txt").exists() and not (d / "out.txt").exists(), list(m.iterdir()))

        # ---- an added mod is on and on top, whether or not an order was saved before
        d = folder / "on top"
        m = d / "mods"
        for i, name in enumerate(("b", "c")):
            store(m / name / "X_P", 60 + i, [60 + i])
        for i, name in enumerate(("z", "m")):
            store(away / "new" / name / "X_P", 70 + i, [70 + i])
        r = run(d, "add", away / "new/z")
        check("the first one added goes on top", r["names"] == ["z", "b", "c"], r["raw"])
        r = run(d, "add", away / "new/m")
        check("the next one above it", r["names"] == ["m", "z", "b", "c"], r["raw"])
        run(d, "off", "z")
        run(d, "off")
        shutil.rmtree(m / "m")
        r = run(d, "add", away / "new/m")
        check("switches kept", r["names"] == ["m", "z", "b", "c"] and "mods off" in r["raw"] and not r["mods"]["z"]["on"], r["raw"])
        shutil.rmtree(m / "z")
        r = run(d, "add", away / "new/z")
        check("one deleted and added again is new", r["names"] == ["z", "m", "b", "c"] and r["mods"]["z"]["on"], r["raw"])
        r = run(d, "add", away / "mod.7z")
        check("a refused one changes nothing", r["rc"] == 1 and r["names"] == ["z", "m", "b", "c"], r["raw"])
    print(f"mods test passed ({count} checks)")


if __name__ == "__main__":
    main()
