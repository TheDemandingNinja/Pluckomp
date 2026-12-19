<p align="center"><img src="docs/pluckomp-banner-960.gif" alt="Pluckomp" width="960"></p>

# Pluckomp

**Pluckomp** is a work-in-progress static recompilation of *Pikmin 4* (Nintendo Switch, 2023) into a native
x86-64 application for Windows and Linux, with a Vulkan renderer ([docs/architecture.md](docs/architecture.md)).

> [!IMPORTANT]
> **No game files are included.** You need your own legally obtained copy of *Pikmin 4*, dumped from your own
> console. Instructions for obtaining those files will not be provided.
>
> Pluckomp targets *Pikmin 4* version **2.0.0** (title ID `0100B7C00933A800`): the base game plus the v2.0.0
> update. Other versions are not supported.
>
> The game is built from your files on your machine, so the result contains the game. It is for your own use. Do not
> share it.

## Status

Alpha, for testers. The latest tester build is [0.3.1](../../releases/latest) (Windows and Linux): the game boots,
and the title, the intro movie with its music, the opening cutscenes and the first level play with sound, a gamepad or
the keyboard. Saves carry across runs, and the launcher updates the game in place. Much is unfinished;
[docs/roadmap.md](docs/roadmap.md) lists what works and what comes next.

> [!WARNING]
> **Frame rates above 30 fps are experimental and glitchy.** *Pikmin 4* runs at 30 fps on the Switch, and parts
> of the game still assume it: expect wrong movement, animation or timing with the frame limit set higher. Keep it at
> 30 for the most faithful play.

Report problems as issues, following [CONTRIBUTING.md](CONTRIBUTING.md).

## Features

- Native x86-64 code, not emulation: every function of the game is translated to C ahead of time
- Vulkan renderer for the game's NVN graphics, with a shader cache kept across runs and updates
- Game audio (Wwise and UE4's mixer) and movies played on the host
- NSP and XCI input (cartridge or eShop dumps), with the v2.0.0 update applied
- Gamepad (face buttons by position, as on a Switch controller) with rumble, and keyboard
- Saves kept across runs and updates
- Launcher that builds the game from your files, starts it and updates it from GitHub Releases
- The game, its menus and HUD rendered at the window's resolution
- [PC Settings](docs/building.md#input) in the game's own Options and Settings screen, on the title screen and in the
  field's pause menu: window mode and size, ultrawide rendering, picture fit, VSync, dynamic resolution, upscaling,
  texture filtering, key and button mapping and an FPS overlay. Frame limits above the original 30 FPS are
  experimental. **F1** or **Start + Back** opens a small panel to resume, quit or open the same settings on a page
  of the runtime's own.
- Music, dialogue and effects levels, game and movie mixes, master volume, background mute and playback device selection
- Mouse camera control through the right stick, controller selection, remapping, sensitivity and dead zones
- Adjustable 3D render scale, brightness, saturation and frame limit presets. The launcher can restore a safe
  display mode before startup. [Settings guide and tested configurations](docs/settings-review.md)

## Planned features

- Linux builds
- Mods in the formats emulator mods use (RomFS replacements, ExeFS patches)

## Installing

Download `Pluckomp-<version>-windows-x64.zip` from [Releases](../../releases/latest) (Windows 10/11 x64) and unzip it
into an empty folder, the one you want the game in. Point the launcher at your own game files and keys and it builds
the game there, on your machine, with build tools it fetches from the release. The launcher also starts the game. When a new version is out, it updates itself and rebuilds the game from the same files.
Your saves are kept. How to use it: [installer/README.md](installer/README.md).

## Building from source

[docs/building.md](docs/building.md) lists the toolchain and the steps. Everything the build writes stays under
`build/` and `generated/`, which git ignores; run `python tools/check_content.py` before a commit.

## Credits

What was taken from each project, with its license, is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- [Ryujinx](https://github.com/Ryujinx/Ryujinx)
- [hactool](https://github.com/SciresM/hactool)
- [Switchbrew](https://switchbrew.org) and the Switch homebrew community

## License

The project's own code is under the [MIT License](LICENSE); third-party code keeps its own license
([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). The license grants nothing for Nintendo's game.

Pluckomp is an independent, non-commercial fan project, not affiliated with or endorsed by Nintendo.
*Pikmin* and *Nintendo Switch* are trademarks of Nintendo.
