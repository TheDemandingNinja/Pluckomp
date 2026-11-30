# Building

## Toolchain (Windows)

- Python 3.12+ in `.venv` (`python -m venv .venv`, then `.venv\Scripts\pip install -r requirements.txt`)
- MSYS2 UCRT64 Clang and Ninja (`C:\msys64\ucrt64\bin`); generated C uses GNU extensions, so MSVC `cl.exe` is out
- MSYS2 CLANG64 packages for the Vulkan back end: `mingw-w64-clang-x86_64-vulkan-devel` (headers, loader import
  library), `-sdl3`, `-vulkan-memory-allocator`, `-shaderc` (`glslc`) and `-spirv-tools` (`spirv-val`); and `-libvpx`
  for the movies (VP9, linked statically from `libvpx.a`), `-opus` for the `hwopus` decoder (linked statically from
  `libopus.a`), and `-zlib` for the `--shot` PNGs (linked statically from `libz.a`).
  `tools/build_game.py` reads their headers and libraries from `C:\msys64\clang64` (after the compiler's own headers)
  and copies `SDL3.dll` and `libiconv-2.dll` next to the executable. A Vulkan 1.3 driver is needed to run.
- .NET 10 SDK and the Visual Studio Build Tools (C++), for the NativeAOT shader translator
- Git

Linux: the same with the distribution's clang, ninja, Python and Vulkan SDK.

## One-time setup

```
git config core.hooksPath .githooks
copy config.example.toml config.local.toml
```

Edit `config.local.toml` to point at your own game dump and keys.

## Steps

1. `python tools/extract.py` - unpack ExeFS and RomFS of the base game and each update into
   `build/extract/<title id>/v<version>/`, and check the ExeFS against `tools/data/exefs_hashes.json`. The RomFS
   (11 GB) is written for the newest version only; an update's RomFS is rebuilt from the base game, so list the base
   game too. `--verify` checks the RomFS against its hash tree first, `--no-romfs` skips it. NSZ / XCZ inputs must be
   decompressed first.

2. `python recomp/gen.py` - lift `main`, `subsdk0` and `sdk` of the newest extracted version to C in
   `generated/<title id>-v<version>/`, one chunk file per few thousand functions plus a function table per module.
   `--exefs` / `--out` pick another version; `--jobs` sets the worker count (default: by free memory, about 1.5 GB
   per worker). Unchanged chunks are reused on the next run (`--no-cache` lifts all).

3. `python tools/build_game.py` - compile the generated C and `runtime/` into
   `build/<title id>-v<version>/pluckomp.exe` with clang and Ninja (MSYS2 UCRT64 when installed, else from PATH, such as
   llvm-mingw). The first build compiles about 2 GB of C and takes a while; later builds recompile what changed.
   `--jobs` sets the parallel compiles of generated code (default: by free memory).

4. `python tools/build_xlate.py` - build the shader translator `build/xlate/pluckomp_xlate.exe` from
   `tools/vendor/ryujinx` with `tools/xlate/patches/` applied to a copy under `build/xlate/`. Takes under a minute.

## Running

`pluckomp.exe` reads the ExeFS and RomFS of the version it was built from (`--exefs DIR`, `--romfs DIR` pick others)
and keeps saves under `build/profile` (`--profile DIR`). It writes its log to stderr and to `logs/pluckomp.log` next to
the executable.

- `pluckomp.exe --selftest` - layout, dispatch table and host functions, without game files
- `pluckomp.exe --probe-loader` - load and relocate the modules, check the bindings
- `pluckomp.exe --boot` - run the game to its first NVN call and exit 0
- `pluckomp.exe --frames N` - run the game to its Nth present and exit 0. A window opens; shaders are translated on
  first use (the translator must be built) and cached in `shader-cache/` next to the executable, pipelines in
  `pipeline-cache.bin` and `pipeline-keys.bin`
- `--null-gfx` - the null graphics back end: no GPU and no window, presents are logged
- `--shot PATH` - with `--frames N`, save the Nth presented picture as a PNG
- `--input-script FILE` - press controller buttons on given presents, for headless runs (see Input)
- `PLUCKOMP_VK_VALIDATION=1` - the Khronos validation layer, when installed; `PLUCKOMP_TRACE=gfx` adds a line per frame
  with its submits, passes, draws recorded of those seen, clears, copies and dispatches; `PLUCKOMP_TRACE=perf` the
  frame timing every 60 presents
- `PLUCKOMP_TRACE=svc,host,ipc,fs,gfx` - log every SVC, host-function call, IPC request, file open, or the first call
  of each NVN proc

## Audio

A windowed run plays the game's sound on the host's default playback device (SDL3; it follows the default when it
changes). `--null-gfx` runs open no device and stay silent; their pacing is the host clock, as before.

- `PLUCKOMP_AUDIO=0` - no sound in a windowed run either: no audio device is opened and the game paces itself on the
  host clock, as headless
- `PLUCKOMP_AUDIO_DUMP=FILE` - write a WAV of the output: in a windowed run the device's final mix as it played
  (32-bit float at the device's rate and channels, silence where the device ran dry included), headless the game's
  mix as appended (PCM16, 48 kHz)
- `PLUCKOMP_TRACE=audio` - every 10 s a line with the samples played, the buffers queued, how far the device is
  behind the game, and the underruns (device requests the game's queue could not fill) and stalls so far

## Input

The game sees one connected Pro Controller (handheld with `PLUCKOMP_OPERATION_MODE=handheld`). Its buttons and sticks
are the first gamepad SDL finds, the keyboard while the window has the focus, and the input script, all at once.

Gamepad buttons go by position, as on a Switch controller: the right face button is A, the bottom one B, the top one
X, the left one Y, whatever is printed on them (an Xbox pad's B is the Switch's A). The shoulders are L and R, the
triggers ZL and ZR, Start and Back are + and -.

| Switch | Keys |
|---|---|
| Left stick | W A S D |
| Right stick | I J K L |
| D-pad | arrow keys |
| A | Enter, Space |
| B | Backspace, Esc |
| X / Y | X / Y |
| L / R | Q / E |
| ZL / ZR | 1 / 3 |
| Left / right stick click | C / V |
| + / - | `=` / `-` (and the keypad's + / -) |

Keys go by their place on a US layout (SDL scancodes), so on AZERTY the left stick is Z Q S D. F11 toggles fullscreen.

An input script (`--input-script FILE`) holds buttons on given presents. One entry per line, `#` starts a comment:

```
# FIRST[-LAST] NAME...: hold the NAMEs from present FIRST through LAST (FIRST alone: that present only)
320-325 A
380-385 A
400-460 LS=0,1        # left stick up; x and y in -1..1
```

NAMEs: `A B X Y L R ZL ZR PLUS MINUS LSTICK RSTICK UP DOWN LEFT RIGHT`, and `LS=x,y` / `RS=x,y`. Each entry is logged
when its first present comes, and the first 64 button changes the game reads are logged as `hid: buttons`. A button
pressed and released between two of the game's polls still shows in the next two.
`tests/input/title_a.txt` leaves the title screen (see the roadmap, Milestone 5); `tests/input/level_skip.txt` also
skips the intro movie and the opening cutscenes and has the first level in control by present 4000.
`tests/input/load_save.txt` continues the story a `level_skip.txt` run saved (see Saves). All three expect what they
were written for: `title_a.txt` and `level_skip.txt` an empty profile, `load_save.txt` one with that save, so give
each check its own `--profile`.

## Saves

Saves live in the profile (`build/profile`, `--profile DIR`): the committed save under `save/<user>/`, the working
copy and the commit in progress under `save-tx/`, the three saves before the current one under `save-backup/`
(docs/coverage.md, Saves). The game saves slot A when the prologue level loads (present 1040 of `level_skip.txt`) and
`config.sav` on the title. Two runs check that a save loads:

```
pluckomp.exe --null-gfx --frames 1300 --profile ..\saves --input-script ..\..\tests\input\level_skip.txt
pluckomp.exe --null-gfx --frames 3600 --profile ..\saves --input-script ..\..\tests\input\load_save.txt
```

The second reaches `Finish` at present 570-571 instead of 617, reads `A/single.sav`, `quest.sav` and `prepo.sav`,
plays no intro movie, and has the player in control in the prologue level at present 3600 (without `--null-gfx`,
`--shot` shows it). Either run may also be windowed and ended by closing the window once the save is logged.

- `PLUCKOMP_TRACE=fs` - every save file opened, and each commit (`fs commit save N: ...`)
- `PLUCKOMP_SAVE_KILL=N:S` - debug: end the process at once, as a kill would, at step S of the Nth save commit of the
  run. Steps: one per file of the commit, then the end of the copy, the commit point (the staging copy renamed), the
  committed save moved away, the new one moved in. Unset in normal runs. The next start drops the commit (S up to the
  end of the copy) or finishes it (the commit point and later); `host save recovery:` in the log says which. The slot
  A save of `level_skip.txt` on an empty profile is commit 6, of four files: `PLUCKOMP_SAVE_KILL=6:1` to `6:8`

## Checks

- `python tools/check_content.py` - the content guard CI runs
- `python tests/check_content_test.py` - unit checks for the guard
- `python tests/extract_test.py` - round trips of the extractor on synthetic NSP / XCI images
- `python tools/build_shaders.py --check` - the runtime's own GLSL shaders match their committed SPIR-V headers
  (`python tools/build_shaders.py` rebuilds them after a shader edit)
- `python tests/xlate_smoke.py` - a hand-assembled fragment shader through the translator's `--serve` loop, SPIR-V
  checked with `spirv-val`

Differential tests of the lifter against Unicorn (a Cortex-A57). They need clang and, except `atomic.py`, an
extracted ExeFS (`--exefs`, default the newest version under `build/extract/`). Every lifter change passes them.

- `python tests/diff/lift.py` - single instructions sampled from the game's own code, from random states
- `python tests/diff/simd.py` - FP / AdvSIMD encodings with edge-case operands
- `python tests/diff/atomic.py` - exclusives and LSE atomics
- `python tests/diff/func.py` - whole generated functions of the game, run until they return
