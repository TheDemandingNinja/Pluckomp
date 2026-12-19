"""Run after tools/build_game.py. Supply its output directory as the sole argument."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[1]
    out = Path(sys.argv[1]).resolve()
    # Reuse the game's compiler flags and link inputs. Only the entry point and the units under test differ.
    manifest = (out / "build.ninja").read_text(encoding="utf-8")
    link = next(line for line in manifest.splitlines() if ": link " in line)
    inputs = link.split(": link ", 1)[1].split()
    others = [p for p in inputs if not p.endswith(("/runtime/main.o", "/runtime/menu.o", "/runtime/input.o",
                                                 "/runtime/audio_sdl.o", "/runtime/gfx_window_sdl.o"))]
    assert len(others) == len(inputs) - 5
    env = {k: v for k, v in os.environ.items() if not k.startswith("PLUCKOMP_")}
    env.update(SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy", SteamDeck="0")
    with tempfile.TemporaryDirectory(dir=root / "build") as temp:
        folder = Path(temp)
        target = (folder / "settings_test.exe").relative_to(root).as_posix()
        ninja = folder / "settings.ninja"
        ninja.write_text(manifest + f"\nbuild {target}.o: cc_rt tests/settings_test.c\n"
                         f"build {target}: link {target}.o {' '.join(others)}\n", encoding="utf-8")
        subprocess.run(["ninja", "-f", ninja, target], cwd=root, check=True)
        env["PATH"] = str(out) + os.pathsep + env["PATH"]
        profile = folder / "profile"
        for _ in range(2):
            subprocess.run([root / target, profile], env=env, cwd=root, check=True, timeout=30)
        ini = (profile / "settings.ini").read_text(encoding="utf-8")
        assert "# preserved\nunknown = data\ndebug_menu = 0\n" in ini
        assert ini.lower().count("fps_limit") == 1 and "# keep this note" in ini
        assert ini.count("# preserve long profiles") == 1500
        (profile / "settings.ini").write_text("lang = invalid\noperation_mode = invalid\n", encoding="utf-8-sig")
        subprocess.run([root / target, profile], env=env, cwd=root, check=True, timeout=30)
        (profile / "settings.ini").write_text("lang = es\n", encoding="utf-8")
        subprocess.run([root / target, profile], env=env, cwd=root, check=True, timeout=30)
    print("Settings tests passed")


if __name__ == "__main__":
    main()
