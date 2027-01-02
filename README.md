<p align="center"><img src="docs/pluckomp-banner-960.gif" alt="Pluckomp" width="960"></p>

<h1 align="center">Pluckomp</h1>

<p align="center">
  A static recompilation of the Nintendo Switch version of <i>Pikmin 4</i> into a native PC program for Windows and Linux.
</p>

<p align="center">
  <a href="https://github.com/hydradosantos-code/Pluckomp-no-AVX2/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/hydradosantos-code/Pluckomp-no-AVX2?include_prereleases&label=release"></a>
  <img alt="Platforms" src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20%7C%20Steam%20Deck-blue">
  <img alt="Graphics" src="https://img.shields.io/badge/graphics-Vulkan%201.3-red">
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-green"></a>
</p>

<p align="center">
  <a href="#installation">Installation</a> ·
  <a href="#features">Features</a> ·
  <a href="#documentation">Documentation</a> ·
  <a href="#repository-structure">Structure</a> ·
  <a href="#contributing">Contributing</a> ·
  <a href="#license">License</a>
</p>

---

## About

**Pluckomp** turns the Nintendo Switch version of *Pikmin 4* (2023) into a native x86-64 application. It is not an emulator: every
function of the game's ARM64 code is translated to C ahead of time and compiled on your machine, and the Switch's
operating system, audio and NVN graphics are replaced by a host runtime with a Vulkan renderer. The result runs at
your display's resolution, with PC settings, a gamepad or keyboard, and saves of its own.

> [!IMPORTANT]
> **No game files are included, and none are downloaded.** You need your own legally obtained copy of *Pikmin 4*
> and the keys of your own console. Instructions for obtaining those files will not be provided.
>
> Pluckomp supports only the Nintendo Switch version of *Pikmin 4*, version **2.0.1** (title ID `0100B7C00933A800`): the base game plus the 2.0.1
> update. Coming from 2.0.0? See [Moving to 2.0.1](installer/README.md#moving-from-200-to-201).
>
> The game is built from your files on your machine, so the result contains the game. It is for your own use. Do not
> share it.

## Features

**Native code**
- Every function of the game recompiled to x86-64 ahead of time, no emulation at run time
- Vulkan renderer for the game's NVN graphics, with a shader cache kept across runs and updates
- Game audio (Wwise and UE4's mixer) and the game's movies played on the host

**Graphics and display**
- The game, its menus and HUD rendered at the window's resolution, with ultrawide support and picture fit options
- Window mode and size, VSync, dynamic resolution, texture filtering and adjustable 3D render scale
- Upscaling with AMD FSR, or NVIDIA DLSS on RTX cards (experimental, downloaded on request)
- Brightness, saturation, frame limit presets and an FPS overlay

**Controls and audio**
- Gamepad with rumble (face buttons by position, as on a Switch controller) and keyboard
- Mouse camera control, controller selection, key and button remapping, sensitivity and dead zones
- Music, dialogue and effects levels, game and movie mixes, background mute and playback device selection

**PC experience**
- PC Settings inside the game's own Options screen, on the title screen and in the pause menu
- **F1** or **Start + Back** opens a quick panel to resume, quit or change settings
- Saves kept across runs and updates
- A launcher that builds the game from your files, starts it and updates it in place from GitHub Releases
- Mods that change the game's files, managed in the launcher (new; [what works](docs/mods.md))
- Steam Deck support, including playing from Game Mode as a non-Steam game

> [!NOTE]
> *Pikmin 4* runs at 30 fps on the Switch and counts much of its logic in frames. Pluckomp makes that logic keep its
> speed at higher frame limits, but not all of it has been checked in play. Limits above 30 fps stay experimental:
> some movement, animation or timing may still be wrong.

## Installation

### Requirements

| | |
|---|---|
| **System** | Windows 10 or 11 (64-bit), or Linux / SteamOS with glibc 2.38 or newer |
| **CPU** | x86-64-v2 (SSE4.2 and POPCNT); AVX and AVX2 are not required |
| **Graphics** | A GPU with a Vulkan 1.3 driver |
| **Disk** | About 20 GB free in the install folder |
| **Memory** | 4 GB free while building (8 GB or more builds much faster) |
| **Game** | Your own *Pikmin 4* base game (NSP or XCI) and the **2.0.1** update (NSP or XCI); NSZ / XCZ must be decompressed |
| **Keys** | `prod.keys` dumped from your own console |

No Python, compiler or other tools are needed: the launcher downloads its own build tools from the release.

### Steps

1. **Download** the latest release from
   [GitHub Releases](https://github.com/hydradosantos-code/Pluckomp-no-AVX2/releases/latest):
   - Windows: `Pluckomp-<version>-windows-x64.zip`
   - Linux / Steam Deck: `Pluckomp-<version>-linux-x64.zip`
2. **Unzip** it into an empty folder, where you want the game to live.
3. **Start the launcher**: `Pluckomp.exe` on Windows, `Pluckomp` on Linux.
4. **Choose your files**: open **Game files**, then press **Choose** next to *Base game*, *Update 2.0.1* and *Keys*.
5. **Install**: the launcher unpacks your game, translates its code to C and compiles it. The first install takes
   about 20 to 30 minutes on a 10-core machine.
6. **Play**.

Updates arrive through **Check updates** in the launcher; it rebuilds the game from the same files and keeps your
saves, settings and shader cache.

**More detail:**
[Launcher guide](installer/README.md) ·
[Linux and Steam Deck](installer/README.md#linux-and-steam-deck) ·
[Upscaling and DLSS](installer/README.md#upscaling) ·
[Updating](installer/README.md#update) ·
[What the launcher sends and keeps](installer/README.md#what-the-launcher-sends-and-keeps) ·
[Release notes](docs/releases/)

## Documentation

| Topic | Where |
|---|---|
| Using the launcher | [installer/README.md](installer/README.md) |
| Mods | [docs/mods.md](docs/mods.md) |
| Controls and input | [docs/building.md#input](docs/building.md#input) |
| Settings guide and tested configurations | [docs/settings-review.md](docs/settings-review.md) |
| How the recompilation works | [docs/architecture.md](docs/architecture.md) |
| Building from source | [docs/building.md](docs/building.md) |
| Steam Deck and the Steam Runtime | [docs/building.md#steam-the-steam-runtime-and-the-steam-deck-linux](docs/building.md#steam-the-steam-runtime-and-the-steam-deck-linux) |
| SVC, IPC and NVN coverage | [docs/coverage.md](docs/coverage.md) |
| Roadmap | [docs/roadmap.md](docs/roadmap.md) |
| Release notes | [docs/releases/](docs/releases/) |
| Third-party code and licenses | [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) |

## Repository structure

```
Pluckomp/
├── recomp/       ARM64 to C code generator (the lifter)
├── runtime/      Host runtime: OS services, audio, input, Vulkan renderer, settings UI
├── installer/    The launcher that builds, starts and updates the game
├── tools/        Game file extraction, analysis and build scripts
├── tests/        Automated tests
├── docs/         Architecture, building, coverage, roadmap and release notes
└── .github/      CI (content guard, releases) and issue templates
```

Everything extracted from the game or generated from it stays under the git-ignored `build/` and `generated/`
folders. See [docs/architecture.md](docs/architecture.md) for how the pieces fit together.

## Building from source

The toolchain for Windows and Linux and the build steps are in [docs/building.md](docs/building.md). Copy
`config.example.toml` to `config.local.toml` and point it at your own game files and keys.

## Contributing

Bug reports and pull requests are welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) first: nothing that came out
of the game may enter the repository, and CI enforces this with
[tools/check_content.py](tools/check_content.py). Use the
[issue templates](https://github.com/hydradosantos-code/Pluckomp-no-AVX2/issues/new/choose) and attach logs whole.

## Credits

What was taken from each project, with its license, is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- [Ryujinx](https://github.com/Ryujinx/Ryujinx)
- [hactool](https://github.com/SciresM/hactool)
- [Switchbrew](https://switchbrew.org) and the Switch homebrew community

## License

The project's own code is under the [MIT License](LICENSE); third-party code keeps its own license
([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). The license grants nothing for Nintendo's game.

<sub>Pluckomp is an independent, non-commercial fan project, not affiliated with or endorsed by Nintendo.
<i>Pikmin</i> and <i>Nintendo Switch</i> are trademarks of Nintendo.</sub>
