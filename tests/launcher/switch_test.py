"""Test the move from a 2.0.0 game to 2.0.1 (installer/src/tasks.c): the old game's data stays until 2.0.1 is installed
and only it is deleted then, and the saves are copied aside anew at every attempt. Built as prefs_test.py is.

    python tests/launcher/switch_test.py
"""

import shutil
import subprocess
import tempfile
from pathlib import Path

from prefs_test import ROOT, bl, build

TITLE = "0100B7C00933A800"
VERSION = "9.9.9"


def main() -> None:
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as temp:
        folder = Path(temp)
        exe, env = build(folder, "switch_test", [f'-DPLUCKOMP_VERSION="{VERSION}"', '-DPLUCKOMP_REPO="none/none"'],
                         [ROOT / "installer" / "src" / "mods.c", ROOT / "runtime" / "mods_scan.c"])
        d = folder / "install"
        for sub in ("game", "profile/save/user", f"versions/{VERSION}"):
            (d / sub).mkdir(parents=True)
        shutil.copy(ROOT / "installer" / "game.json", d / "versions" / VERSION / "game.json")
        (d / "current.txt").write_text(VERSION + "\n")
        (d / "game" / ("pluckomp.exe" if bl.WIN else "pluckomp")).write_text("game")
        save, copy = d / "profile/save/user/a.sav", d / "profile/backup-2.0.0/save/user/a.sav"
        save.write_text("day 1")
        (d / "profile/account.uid").write_text("uid")
        data = {v: [d / f"work/extract/{TITLE}/{v}/romfs", d / f"work/generated/{TITLE}-{v}", d / f"work/build/{TITLE}-{v}"]
                for v in ("v65536", "v327680", "v393216")}
        for folders in data.values():
            for f in folders:
                f.mkdir(parents=True)
                (f / "file").write_text("data")

        def run(what: str) -> str:
            r = subprocess.run([exe, d, what], env=env, timeout=60, capture_output=True, text=True)
            assert r.returncode == 0, r.stdout + r.stderr
            return r.stdout.strip().splitlines()[-1]

        def there(v: str) -> list[bool]:
            return [(f / "file").is_file() for f in data[v]]

        assert run("start") == "2.0.0 1", "a game without a marker is 2.0.0 and outdated"
        assert all(there("v327680")), "the old game's data stays while it is the installed one"
        assert run("backup") == "2.0.0 1"
        assert copy.read_text() == "day 1" and (d / "profile/backup-2.0.0/account.uid").read_text() == "uid"
        save.write_text("day 2")   # that install failed, and the old game was played on
        run("backup")
        assert copy.read_text() == "day 2", "a later attempt must copy the saves as they are then"

        (d / "game/game-version.txt").write_text("393216\n")
        assert run("start") == "2.0.1 0"
        assert not any(there("v327680")), "the old game's data goes once 2.0.1 is installed"
        assert all(there("v393216") + there("v65536")), "and nothing else does"
        assert save.read_text() == "day 2" and copy.read_text() == "day 2"
    print("switch test passed")


if __name__ == "__main__":
    main()
