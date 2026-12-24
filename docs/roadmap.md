# Roadmap

## Where it stands

Version 2.0.0 of *Pikmin 4* is recompiled whole and plays from the title screen through the story on Windows and
Linux: Vulkan rendering at the window's resolution with FSR 1, experimental FSR 3.1 and DLSS, the game's audio and
movies, saves, gamepad and keyboard input with remapping, PC Settings inside the game's own Options, and a launcher
that builds the game from the player's files and updates it from GitHub Releases. The latest release is 0.4.1; what
each release brought is in [releases/](releases/).

Below is what comes next, by area. Open items with an issue name it.

## Correctness

- C++ exceptions. Pikmin 4's `main` uses them, and generated code trusts the callee-saved registers across calls
  (`recomp/regs.py`), which a C++ unwind does not uphold yet.
- Frame limits above 30 fps. The game counts much of its logic in frames, which ran too fast. Cutscenes, the frame
  counters that all actors share, what the Pikmin, the captain and Oatchi do on foot, riding, rushing, jumping and
  throwing, and the creatures' states, timers and movement are fixed, and so are the camera, the cursor, the life
  gauges and animations that move their character. Swimming, fighting, most menu animations and the creatures that the
  recorded caves do not have, most bosses among them, are only fixed by reading the code. A full play-through, with a
  look at menus, particles, rumble and sound, is left before frame limits above 30 stop being experimental.
- A clean run under the Vulkan validation layer, from boot through a level.
- Update 2.0.1 as the target version. Only v2.0.0 is supported now. Moving to 2.0.1 means its ExeFS hashes in
  `tools/data/exefs_hashes.json`, the extractor and launcher accepting it (`installer/game.json`), the game patches
  in `recomp/patches.py` and every address the runtime hard-codes for v2.0.0 found again in its `main` (the PC
  Settings button's menu offsets in `runtime/game_settings.c`, the debug menu in `runtime/debug_warp.c`, the setjmp
  probe), then the same play-through checks as 2.0.0.

## Graphics

- Motion vectors for moving objects. FSR 3.1 and DLSS get the camera's motion only, so creatures and Pikmin leave
  short trails; per-object vectors would let both leave the experimental label.
- The recorder thread of TotK Recomp (`vk_rec.c`), so Vulkan recording leaves the replaying thread.
- Compare the picture with the console: bloom and exposure in bright scenes have only been checked against UE4's
  formulas.

## Linux and Steam Deck

- Run a release on a real Steam Deck: handheld defaults, Game Mode, present cadence at 40, 60 and 90 Hz, and the
  Deck's controls through Steam Input ([building.md](building.md#checks-that-need-a-deck)).
- Confirm AMD's Mesa driver (RADV) through a level on real hardware (issues 21 and 24). With the fix in 0.3.1 a player
  on SteamOS got past the startup logo to the title screen; nobody has reported on play after it yet.
- DLSS on Linux: the launcher has no pinned `libnvidia-ngx-dlss.so` to fetch.
- Steam Linux Runtime 3 (sniper) would need builds made in its SDK container; SteamLinuxRuntime_4 and SteamOS work.

## Input and settings

- A confirm and back layout for Xbox-style pads, A to confirm and B to go back by label rather than by position
  (issue 23).
- Physical gamepads on both PC Settings pages; so far only keyboard, mouse and virtual pads have driven them.
- Page text in more of the game's languages; it has English and Spanish now.

## Audio

- Listen to long runs on real devices. Every check so far measured the output; none had a person listening.
- Voices covers dialogue only; calls and vocal sounds routed with actions follow Effects.

## Launcher and releases

- Check each update path from the previous release on a real install: saves, settings and shader cache kept, and the
  old files removed on the start after.

## Ideas, not planned

- A randomizer (issue 14).
- A native mouse pointer in the game's menus, or a gyro camera; both would only steer the same emulated stick today.
