"""Test sync_tree (installer/src/util.c), which brings work/src to a new version: a changed file must be dated now even
when the release's copy is dated 1980, as in the zip, or Ninja keeps the old version's object. Built as prefs_test.py is.

    python tests/launcher/sync_test.py
"""

import os
import subprocess
import tempfile
import time
from pathlib import Path

from prefs_test import ROOT, build

OLD = 315550800   # 1980, the date make_release.py gives every file
BUILT = time.time() - 3600


def tree(root: Path, files: dict[str, str], date: float) -> None:
    for name, text in files.items():
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text(text, encoding="utf-8", newline="\n")
        os.utime(root / name, (date, date))


def main() -> None:
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as temp:
        folder = Path(temp)
        exe, env = build(folder, "sync_test")
        src, dst = folder / "src", folder / "dst"
        new = {"same.c": "same", "runtime/changed.c": "two", "runtime/added.c": "new", "empty.c": ""}
        tree(src, new, OLD)
        tree(dst, {"same.c": "same", "runtime/changed.c": "one", "runtime/removed.c": "gone"}, BUILT)

        def sync() -> int:
            return int(subprocess.run([exe, src, dst], env=env, check=True, timeout=60, capture_output=True, text=True).stdout)

        assert sync() == 4, "changed, added, empty and removed"
        got = {p.relative_to(dst).as_posix(): p.read_text(encoding="utf-8") for p in dst.rglob("*") if p.is_file()}
        assert got == new, got
        for name in ("runtime/changed.c", "runtime/added.c", "empty.c"):
            assert (dst / name).stat().st_mtime > BUILT, f"{name} is older than what was built before"
        assert abs((dst / "same.c").stat().st_mtime - BUILT) < 2, "an unchanged file must keep its date"
        assert sync() == 0, "a second sync has nothing to do"
    print("sync test passed")


if __name__ == "__main__":
    main()
