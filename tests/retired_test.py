"""Test tools/retired.py: a launcher from before 2.0.1 runs the new release's tools for 2.0.0 and must get through with
the game it built before.

    python tests/retired_test.py
"""

import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TITLE = "0100B7C00933A800"
EXE = "pluckomp.exe" if os.name == "nt" else "pluckomp"


class RetiredTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)

    def run_tool(self, tool: str, version: int, *, launcher: bool = True) -> subprocess.CompletedProcess:
        env = {k: v for k, v in os.environ.items() if k != "PLUCKOMP_TOOLCHAIN"}
        if launcher:
            env["PLUCKOMP_TOOLCHAIN"] = str(self.work / "toolchain")
        extract, name = self.work / "extract" / TITLE / f"v{version}", f"{TITLE}-v{version}"
        args = {"recomp/gen.py": ["--exefs", extract / "exefs", "--out", self.work / "generated" / name],
                "tools/build_game.py": ["--gen", self.work / "generated" / name, "--out", self.work / "build" / name,
                                        "--exefs", extract / "exefs", "--romfs", extract / "romfs"]}[tool]
        return subprocess.run([sys.executable, ROOT / tool, *args], env=env, capture_output=True, text=True, timeout=60)

    def test_the_game_built_before_stays(self):
        exe = self.work / "build" / f"{TITLE}-v327680" / EXE
        exe.parent.mkdir(parents=True)
        exe.write_bytes(b"the 2.0.0 game")
        for tool in ("recomp/gen.py", "tools/build_game.py"):
            r = self.run_tool(tool, 327680)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(exe.read_bytes(), b"the 2.0.0 game")
        self.assertFalse((self.work / "generated").exists())

    def test_without_it_the_error_says_what_to_do(self):
        r = self.run_tool("tools/build_game.py", 327680)
        self.assertEqual(r.returncode, 1)
        self.assertIn("error: Pluckomp now supports only Pikmin 4 2.0.1", r.stderr)

    def test_other_builds_are_not_held_back(self):
        for version, launcher in ((393216, True), (327680, False)):   # the new version; a developer's 2.0.0
            r = self.run_tool("recomp/gen.py", version, launcher=launcher)
            self.assertNotEqual(r.returncode, 0)   # there is no ExeFS here
            self.assertIn("lifting", r.stderr)


if __name__ == "__main__":
    unittest.main()
