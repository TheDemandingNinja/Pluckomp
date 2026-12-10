# Pluckomp launcher

The launcher installs Pluckomp from your own copy of *Pikmin 4*, starts it and keeps it up to date. Everything it
makes stays in the folder it sits in. Design: docs/architecture.md, Launcher. Building it: docs/building.md, Launcher.

## What you need

- Windows 10 or 11, 64-bit, or Linux (Ubuntu 24.04, Linux Mint 22 or newer), with a Vulkan 1.3 graphics driver
- Your own dump of *Pikmin 4*: the base game (NSP or XCI) and the **2.0.0** update (NSP), from a cartridge or the
  eShop. A base game file with the 2.0.0 update merged in works too: leave *Update* empty. Other versions are not
  supported. NSZ / XCZ files must be decompressed first.
- The keys dumped from your own console (`prod.keys`)
- About 20 GB of free disk space in the folder you choose, and at least 4 GB of free memory while it builds (8 GB or
  more makes the build much faster)

On Windows you do not need Python, a compiler or anything else: the launcher fetches its own build tools from this
project's GitHub release. On Linux it builds with your system's tools; see Linux below.

## Install

1. Download `Pluckomp-<version>-windows-x64.zip` from the project's GitHub Releases and unzip it into an empty folder.
2. Run `Pluckomp.exe`.
3. Press **Choose** next to *Base game*, *Update* and *Keys file* and pick your files.
4. Press **Install**. The launcher downloads its build tools (about 190 MB, checked against their SHA-256), unpacks
   the game data from your files, turns the game code into C and compiles it. The first install takes 20 to 30
   minutes on a 10-core machine, longer on smaller ones; the window shows each step and the end of its log.
5. Press **Play**.

If a step fails, the window says which step and why: a missing or damaged keys file, a game version other than 2.0.0,
not enough disk space or memory. The whole log is in `logs/task.log`.

## Linux

Download `Pluckomp-<version>-linux-x64.zip` instead and unzip it into an empty folder. Before the first install,
open a terminal in that folder and run, once:

```
bash versions/<version>/tools/setup_linux.sh
```

It installs clang, Ninja, Python's venv module and the libraries the game is built with, through `sudo apt`
(Ubuntu 24.04, Linux Mint 22 and their derivatives; on another distribution install the same packages). Then start
`./Pluckomp` (or double-click it) and continue with step 3 above. The install's Toolchain step checks those tools and
names any that are missing, then makes a Python environment in `toolchain/python` and installs three Python packages
into it from PyPI (`cryptography`, `lz4`, `numpy`). The game is `game/pluckomp`. NVIDIA DLSS is not offered on Linux
yet; the game upscales with FSR. SteamOS (the Steam Deck) has no compiler, so build on another Linux machine, or in a
distrobox container with Ubuntu 24.04 there.

## Play

**Play** starts `game/pluckomp.exe` (`game/pluckomp` on Linux) with your saves in `profile/`. Closing the launcher does not close the game. If
the game stops with an error, the launcher shows the end of `game/logs/pluckomp.log`; attach that file to a bug report.

Controls are in docs/building.md, Input: a gamepad (buttons by position, as on a Switch controller) or the keyboard
(WASD to move, Enter for A, Backspace for B, F11 for full screen).

## Upscaling

The game upscales its 3D with AMD FSR (built in, nothing to download). On an NVIDIA RTX graphics card it can use
NVIDIA DLSS instead (experimental), which needs NVIDIA's `nvngx_dlss.dll`. Pluckomp does not ship that file: press
**Settings** (top right), then **Download DLSS**. The launcher says what it will fetch (56 MB, version 310.9.16, from
NVIDIA's own GitHub repository) and downloads it only when you confirm; **Read the license** opens NVIDIA's license for
it. It checks the file's SHA-256 and puts it in `game/`. Once the file is there the button is blacked out. Pick the
upscaler in the game's menu (F1, Display).

## Update

**Check updates** asks GitHub for the newest release. When there is one, the button becomes **Update to X**: the
launcher downloads it, checks its SHA-256, rebuilds the game with the new code from the files you chose before and
then replaces itself. Your saves (`profile/`) and the shader cache (`game/shader-cache/`) are kept. If an update is
stopped half way (you close the launcher, the power goes), the version you had keeps working; the next start
finishes an update that had already reached its last step.

## What the launcher sends and keeps

- The only network requests go to the GitHub Releases API of this project and to the release downloads, and, if you
  download DLSS, to NVIDIA's DLSS repository on GitHub for `nvngx_dlss.dll`. On Linux the install also asks PyPI for
  three Python packages, through pip. They carry nothing about you: no
  paths, no file names, no keys.
- `launcher.toml` remembers the paths you chose. The keys file is only ever passed by its path to the extraction tool;
  the launcher never copies or prints what is in it.
- Nothing from your game is ever uploaded or put in a release.

## The folder

| Path | What |
|---|---|
| `Pluckomp.exe` (Linux: `Pluckomp`) | the launcher |
| `launcher.toml` | your file choices, the update source and whether you downloaded DLSS |
| `game/` | the game, its shader cache and its logs |
| `profile/` | your saves |
| `work/` | the unpacked game data, the generated C and the compiled objects (about 15 GB); needed to rebuild |
| `versions/`, `toolchain/` | the launcher's code and build tools (on Linux the Python environment) |
| `logs/` | the launcher's logs |

To uninstall, delete the folder (copy `profile/` first if you want to keep your saves).

## Background

The window's background is `installer/art/background.png` (2000 x 1236), built into `Pluckomp.exe`. A
`background.png` next to `Pluckomp.exe` replaces it; it is stretched over the window, so give it the window's shape
(1100 x 680, or larger at the same ratio for high-DPI screens). Any art for it has to be original: nothing taken from
the game or its packaging goes in the repository.
