# Architecture

How the Switch build of *Pikmin 4* is meant to become a native x86-64 program. This is the plan; sections are filled
in as each stage lands.

## Differences from TotK Recomp

TotK Recomp is the model for this project, but the game is built differently:

| | Tears of the Kingdom | Pikmin 4 |
|---|---|---|
| Engine | Nintendo in-house | Unreal Engine 4 |
| Data | SARC / BFRES / BNTX, zstd | `.pak` / IoStore (`.utoc` / `.ucas`) |
| Graphics API | NVN | NVN, through UE4's Switch RHI |
| Audio | Nintendo audio renderer | Wwise on `audren:u`, `audout:u` and `hwopus` (Opus) |

The CPU half (lifting ARM64 to C) and the OS half (Horizon SVCs, IPC, `nn::*` SDK functions, NVN on Vulkan) carry
over in design. The game-specific half (patches, version tables, renderer quirks) is new work.

## Pipeline

### 1. Input (`tools/`)

- Base game and update, NSP or XCI, plus the keys of the user's console, from `config.local.toml`.
- Extract ExeFS (`main`, `sdk`, `subsdk*`) and RomFS into `build/`.
- Verify the dump by SHA-256 of each ExeFS module; record known-good hashes per game version in `tools/data/`. A module
  that is not in the table is checked against its NCA's own hash tree, and only a damaged one is refused.

### 2. CPU: lift ARM64 to C (`recomp/`)

- One C function per guest function, direct calls for `BL`, an address-keyed table per module (`<mod>_table.c`) for
  indirect branches. Guest addresses are host addresses: `recomp/layout.py` places the modules from 0x7000000000.
- Function starts come from `.eh_frame_hdr`, init arrays, symbols, relocations, `BL` targets and materialised code
  addresses, then out-of-function branch targets until a fixpoint (about 432 000 functions in v2.0.1's `main`).
- Jump tables behind `br` are resolved statically into `switch` statements; flags, X registers and the most used V
  registers live in C locals.
- FP / AdvSIMD lowers to portable C (`runtime/simd.h`), bit-exact to the A57 including FPCR rounding and NaNs.
- Every emitted file carries `GENERATED_MARKER` so the content guard keeps it out of git.
- Differential tests against Unicorn (`tests/diff/`, test-only, never linked into the game).
- Unlike TotK, Pikmin 4's `main` imports `setjmp` / `longjmp` and the C++ exception runtime; generated code trusts
  AAPCS64 callee-saved registers across calls (`recomp/regs.py`), which the runtime must uphold for those paths. A
  call of setjmp arms a host jump point in the calling function's frame and reloads every register after it; a
  longjmp to its return address, where no function starts, lands there through `rt_dispatch` (`runtime/cpu.h`
  `RtSetjmp`). C++ exceptions are not handled yet.

### 3. Host (`runtime/`)

- The core of TotK Recomp's host runtime, without its TotK-only parts: the loader maps the NSOs at the layout bases,
  links them and binds host overrides by symbol (`loader.c`, `hostfn.c`); guest memory, threads on virtual cores,
  synchronisation and SVCs (`memory.c`, `kernel.c`, `svc.c`); in-process IPC with `sm:` (`ipc.c`); OS calls behind
  `runtime/platform/`.
- The OS boundary is the SDK's `nn::*` functions: `fs_host.c`, `romfs.c`, `ov_system.c`, `ov_services.c`,
  `ov_hid.c` and `ov_movie.c` answer them on the host, and the Horizon services behind them are never opened. Audio is
  the exception: Wwise drives `nn::audio` and `nn::codec`, whose SDK clients are thin protocol layers, so their
  services run in process (`audren.c` with the mixer `audio_mixer.c`, `audout.c`, `hwopus.c` over libopus; CMIF
  domains in `ipc.c`). Wwise mixes in software and appends its final mix to `audout:u`, which plays it through SDL3
  (`audio_sdl.c`) and gives buffers back as the device takes them; UE4's own mixer plays the movie sound through the
  renderer, whose mix goes to a second stream on the same device. What is reached and how it is answered: [coverage.md](coverage.md).
- File system serves the extracted RomFS directory in place, so the engine's pak loader reads the user's own files.
- Mods ([mods.md](mods.md)) lie over that directory. `mods_scan.c` finds what is in the mods folder and what the game
  cannot use; the launcher compiles the same file, so its page and the game agree. `mods.c` then makes one table of
  the active mods' files before the guest starts, and `romfs.c` asks it first for every open, type query and folder
  listing. Container sets are not unpacked: each shows up as `Content/Paks/~mods/mod_<n>_P`, with n rising from the
  bottom of the player's list to the top, and the engine's own pak loader mounts them. It gives the highest `_<n>_P`
  the last word, which was checked in the game for `.pak` files and for `.utoc` containers. `fs_host.c` copies the save
  to `save-mods/` before a run whose active mods differ from the last one's.
- `boot.c` runs the game's `nn::init::Start` with rtld's three callbacks, the second of which runs every module's
  constructors, and ends the checkpoint modes: `--boot` at the first NVN call, `--frames N` at the Nth present.
- Window, input and audio output through SDL3.

### 4. Graphics (`runtime/`)

- NVN front end from TotK Recomp (`nvn_api_core.c`, `nvn_api_obj.c`, `nvn_api_cmd.c`, `nvn_ext.c`, `nvn_procs.c`):
  `nvnBootstrapLoader` and `nvnDeviceGetProcAddress` hand out synthetic host addresses for every proc; objects live in
  the game's own NVN object memory; command buffers record into host op streams that a back end replays at submit.
- Back ends implement `GfxBackend` (`gfx.h`); `gfx_backend()` picks Vulkan, or the null one with `--null-gfx`.
- Null back end (`gfx_null.c`): no GPU, every submit completes at once with its CPU-visible side effects (event
  signals, counter reports, buffer copies and fills, uniform updates, fence syncs), and each present is logged with its
  frame number, size and format.
- Vulkan back end, TotK Recomp's without its TotK-only parts (`vk_*.c`; Vulkan 1.3, VMA for memory):
  - Memory (`vk_memory.c`): CPU-visible pools are guest memory imported as Vulkan buffers
    (`VK_EXT_external_memory_host`); on a discrete GPU pools used as buffers get a device-local mirror kept in sync
    from the write watch; physical pools are device memory, virtual pools a page table over them.
  - Textures (`vk_texture.c`): images keyed by storage address and descriptor, uploaded on first use and again when
    their pages were written; block-linear storage is deswizzled by a compute shader (`shaders/bl_deswizzle.comp`), ASTC
    decoded by another (`shaders/astc_decode.comp`) where the GPU does not sample it. GPU-written targets go back to
    their storage when the CPU reads it or waits for their fence.
  - Replay (`vk_exec.c`, `vk_exec_draw.c`, `vk_exec_xfer.c`): each submission's op streams are recorded into Vulkan
    command buffers with dynamic rendering; draws resolve their shaders through the translator and their pipelines
    through `vk_pipeline.c` (graphics pipeline libraries where the driver fast-links them; pipelines of earlier runs are
    rebuilt at boot from `pipeline-keys.bin`). Uniform ranges are snapshotted at submit (`vk_usnap.c`). A program is
    bound per stage (`vk_exec_draw.c` bind_program): Pikmin 4's UE4 binds its vertex and fragment programs apart.
    What UE4 uses beyond TotK: texture handles the translator packs from a separate texture and a separate sampler
    (`vk_exec_draw.c` sep_handle), buffer textures read and written through texel buffer views (texel_view; its
    capsule shadows store tile counts through one), and a geometry stage (its volume colour-grading LUT), built as a
    full pipeline without the pipeline-library path. A storage image a shader stores into is GPU-owned like a render
    target (`vk_texture.c` vk_texture_storage_bound_locked), so its mirrored storage is never uploaded over it.
  - Submission and fences (`vk_sync.c`): one timeline semaphore; its values are the NVN fence values. The recorder
    thread of TotK Recomp is not ported: `vk_rec.h` makes every Vulkan call on the replaying thread.
  - Window and present (`gfx_window_sdl.c`, `gfx_present.c`): an SDL3 window on its own thread, a swapchain the game's
    window texture is blitted into (letterboxed), presented at the pacer's time by a present thread (`vk_backend.c`).
- Shader cache (`gfx_shader.c`): the translator runs as child processes on first use of each (program, answers) pair;
  SPIR-V and reflection are kept under `shader-cache/` next to the executable, keyed by `pluckomp_xlate.id`.
- Shaders: Ryujinx 1.3.2's translator (`tools/vendor/ryujinx`, unmodified) with TotK Recomp's generic patches
  (`tools/xlate/patches/`; its shadow-filter and motion-vector patches are left out), built with .NET NativeAOT as
  `pluckomp_xlate.exe` and run as a separate process that answers one job per line (`tools/xlate/Program.cs`). It
  writes SPIR-V for Vulkan and a `res.json` with the bindings. `pluckomp_xlate.id` hashes its inputs to key a shader
  cache.

### 5. Launcher (`installer/`)

One program the player keeps. It installs, starts and updates the game, all in the folder the launcher sits in.

- Install: the player points it at their own game files and keys. It runs extraction, generation and the C build on
  their machine and writes the game next to itself. It remembers those paths (never the key values) in
  `launcher.toml` in the same folder. Nothing game-derived ever ships in a release.
- Play: starts the game executable from that folder, with the profile in that folder.
- Upscalers: FSR 1 and FSR 3.1 are built from source with the game. DLSS needs NVIDIA's `nvngx_dlss.dll`, which NVIDIA
  licenses for distribution only inside an application under its terms, so no release carries it: the launcher's Settings page
  downloads it, after the player confirms, from NVIDIA's repository, pinned and hash-checked, into `game/`.
- Update: checks the repository's GitHub Releases for a newer version, downloads it, checks its hash, replaces its own
  files and rebuilds the game from the remembered paths. Saves (`profile/`) are kept. `shader-cache/` is kept too,
  because a new translator changes `pluckomp_xlate.id` and that already sets the stale entries aside.
- Settings: the game's PC settings, by tab, from the same table the in-game page uses, written to the profile's
  `settings.ini` for the next start.
- Mods: adds them to `mods/`, orders and switches them (`profile/mods.txt`), and passes the folder to the game with
  `--mods`. A game that an older Pluckomp built does not know that option, so it is started without it.
- Look: a sunlit garden seen from the ground, painted by the launcher at start (`installer/src/art.c`), under a
  sidebar and pages of dark green glass, in a rounded font (Baloo 2). It has to be original art; nothing taken from
  the game or its packaging goes in the repository.

#### What a player's machine needs

Building the game takes, on our machines: Python 3.12+ with `cryptography` (extract), `lz4` and `numpy` (generator);
clang, lld and Ninja, with the headers and libraries the runtime links (Vulkan headers and loader, SDL3, VMA, libvpx,
Opus, zlib, and libiconv for SDL3); the .NET 10 SDK and the MSVC build tools for the NativeAOT translator; about
1.5 GB of free memory per generator worker and 400 MB per compile job (both tools pick their job count by free memory,
so 4 GB available is a working minimum and 16 GB a comfortable one); and disk: 11 GB of RomFS, 2 GB of generated C,
1.2 GB of objects and the game, 0.7 GB of toolchain, so 20 GB free before the first install. A player has none of the
tools, so a release carries them:

- The translator prebuilt (`pluckomp_xlate.exe` and its `.id`, by `tools/build_xlate.py` in the release workflow). It
  is made from our code and the vendored Ryujinx (MIT) only, and its build needs the .NET SDK and MSVC, a
  multi-gigabyte install we cannot ask of a player. The `build_xlate` step of an install is therefore "put the
  release's translator next to the game".
- A toolchain asset: a pinned set of MSYS2 CLANG64 packages (`installer/toolchain.lock`, assembled by
  `installer/toolchain.py`): Python 3.14 with `cryptography`, `lz4` and `numpy`, clang, lld, Ninja, the mingw-w64
  headers and CRT, libc++, and the runtime's libraries. One package source gives one ABI for compiler, libraries and
  Python, every file is pinned by the repository's SHA-256, and the licences travel in `share/licenses/`. About
  700 MB unpacked. It is a separate asset named by its id (the hash of the lock and the script), because it changes
  far less often than our code: an update downloads it only when the id changes.
- Not the generated C or the game build: they are derived from the game and are made on the player's machine.

#### Language and toolkit

The launcher is C11 on SDL3, built with the same clang as the runtime (`installer/build_launcher.py`). SDL3 is already
a dependency and gives the window, a renderer, native file dialogs, threads and child processes with piped output. It
draws its text in Baloo 2, built into the executable and rasterised with stb_truetype (`installer/src/draw.c`), and
paints its art from shapes at start, so no image or font file ships beside it. Downloads use WinHTTP (the system's TLS, nothing
to ship), archives are read with zlib (already linked into the runtime), hashes are our own SHA-256. A launcher in
Python or C# would need its own interpreter or runtime before the toolchain exists, and it is the launcher that
fetches the toolchain and replaces itself; C on SDL3 is one small executable with two DLLs. The platform calls are in
`installer/src/plat_win.c` and `installer/src/plat_linux.c`. The Linux launcher (`Pluckomp`, with `libSDL3.so.0`)
downloads through the system's libcurl, and its toolchain asset is a sysroot of pinned Ubuntu 24.04 packages
(`installer/toolchain_linux.py`, `installer/toolchain-linux.lock`): clang, lld, Ninja, glibc's and libstdc++'s
development files, Python 3.12 with its packages, and the runtime's libraries, run from the launcher's folder on the
host's glibc. A Steam Deck has no compiler and a read-only system, so this is what lets it install there
(docs/building.md, Launcher, Linux).

#### Release and folder layout

A release carries these assets:

- `Pluckomp-<version>-windows-x64.zip`: the launcher (`Pluckomp.exe`, `SDL3.dll`, `libiconv-2.dll`) and
  `versions/<version>/`: `VERSION`, `recomp/`, `runtime/`, `tools/` (without `tools/vendor`), the prebuilt
  translator in `xlate/`, `game.json` (the supported game version in `target`; its top-level fields stay 2.0.0 for
  the launchers up to 0.4.1, see building.md) and `toolchain.json` (the toolchain asset's name, id and SHA-256). Made by `installer/make_release.py` from the files git tracks plus the two built programs, and
  checked with `tools/check_content.py`. This is the file a player downloads and unzips.
- `pluckomp-toolchain-<id>-windows-x64.zip`: the toolchain.
- `Pluckomp-<version>-linux-x64.zip` and `pluckomp-toolchain-<id>-linux-x64.zip`: the Linux launcher (`Pluckomp`,
  `libSDL3.so.0`) and `versions/<version>/` as above, with the Linux translator, and the Linux toolchain.
- `release.json`: the version and the SHA-256 and size of each asset, of both platforms. The launcher checks every download against it
  (the launcher zip) or against `toolchain.json` (the toolchain) before it unpacks anything.

The launcher's folder:

| Path | What |
|---|---|
| `Pluckomp.exe`, `SDL3.dll`, `libiconv-2.dll` | the launcher |
| `launcher.toml` | settings: the game files and keys file paths, the update source |
| `current.txt` | the version in use |
| `versions/<version>/` | a release's code as shipped; the current and the previous one are kept |
| `toolchain/<id 16>/` | the toolchain, by the first 16 characters of its id |
| `work/src/` | the code the game is built from, synced from `versions/<version>/` |
| `work/extract/`, `work/generated/`, `work/build/` | extracted, generated and compiled game files |
| `game/` | `pluckomp.exe`, its DLLs and the translator; beside them `shader-cache/`, the pipeline caches and `logs/` |
| `profile/` | saves |
| `mods/` | the player's mods, one folder each; installs, updates and Reset leave it alone |
| `logs/` | `launcher.log` and the log of the last install or update |

The toolchain's deepest file is Windows' MAX_PATH limit for the folder: Python and Clang open files with no long path
support unless the player has turned it on. The install refuses a folder path over 100 characters (`INSTALL_DIR_MAX`
in installer/src/launcher.h), and unzip refuses an archive whose deepest file would pass 259.

`work/src/` exists so that the paths Ninja and the generator see stay the same from one version to the next: the sync
rewrites only files whose content changed, so an update recompiles what it changed and no more (an update that only
changes the version relinks in seconds). A release with a new toolchain id recompiles everything, as a new compiler
should.

An install or update builds in `work/` and touches `game/` only at the end. It copies the new files into
`game/.stage/` (and a new launcher into `.stage/`), writes `update.journal` (the moves and the new version) by
renaming a finished temporary file, which is the commit point, and then makes the moves. A running executable or a
loaded DLL cannot be overwritten on Windows but can be renamed, so each existing target is first renamed to
`<name>.old<ext>` (`Pluckomp.exe` becomes `Pluckomp.old.exe`). On start the launcher finishes a journal it finds and
deletes the `.old` files. An install or update stopped before the commit point leaves `game/`, `current.txt` and the
launcher as they were, so the previous version starts; one stopped after it is finished on the next start.
