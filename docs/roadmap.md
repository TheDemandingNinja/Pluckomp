# Roadmap

## Milestone 0 - Repository (done)

- Layout, license, content guard, CI, issue and pull request templates

## Milestone 1 - Input

- [x] `tools/extract.py`: ExeFS and RomFS out of the user's NSP / XCI with their own keys
- [x] Run against a real dump (base XCI v0 with bundled v1.0.1, update NSP v2.0.0)
- [x] Known-good ExeFS hashes per game version in `tools/data/exefs_hashes.json`
- [x] Update RomFS: apply BKTR patches on top of the base RomFS (v2.0.0 passes its full IVFC hash check)
- [ ] Identify which updates exist and pick the primary target version

## Milestone 2 - Lifter (done)

- [x] TotK Recomp's `recomp/` (which builds on LAS Recomp) in `recomp/`, without its TotK-only patch, plugin,
  spin-wait and hook machinery; noted in `THIRD_PARTY_NOTICES.md`
- [x] Lift every function in `main`, `subsdk0` and `sdk` of v2.0.0
- [x] Differential tests against Unicorn pass on Pikmin 4's own code (`tests/diff/`)
- [x] setjmp / longjmp: a call of setjmp gets a host jump point in its frame, and rt_dispatch lands the longjmp
  there (runtime/cpu.h RtSetjmp; issue 3)
- [ ] Callee-saved registers across C++ exceptions, which Pikmin 4's `main` uses (recomp/regs.py)

## Milestone 3 - Boot

- [x] `tools/build_game.py`: compile the generated C and `runtime/` into `pluckomp.exe`
- [x] Host runtime core from TotK Recomp: loader and dynamic linking, guest memory, kernel, SVCs, in-process IPC,
  nn::fs with the RomFS served from the extracted directory, system service overrides, crash reporter
- [x] `--boot` reaches the first NVN call (`nvnBootstrapLoader`) through all module constructors, nnMain and UE4's
  engine pre-init
- [x] SVC and IPC coverage list for Pikmin 4 ([coverage.md](coverage.md))
- [x] NVN front end from TotK Recomp with a null back end (logs only): `--frames N` runs to the Nth present (600 pass)
- [x] Audio services the SDK reaches on the way (`audren:u`, `audout:u`, `hwopus`), silent; CMIF domains in `ipc.c`
- [x] A host movie decoder: VP9 with libvpx into the game's texture (`runtime/ov_movie.c`, [coverage.md](coverage.md))

## Milestone 4 - Picture

NVN on Vulkan draws the title screen. The Vulkan back end and shader translator of TotK Recomp come over without
their TotK-only parts (DLAA, FSR, frame generation, HDR, motion vectors, contact shadows, colour grading, resolution
patches, frame-ahead sync).

- [x] Shader translator: Ryujinx 1.3.2's Maxwell-to-SPIR-V translator with TotK Recomp's generic patches, built with
  .NET NativeAOT (`tools/build_xlate.py`, smoke test `tests/xlate_smoke.py`)
- [x] Window and swapchain (SDL3), present of the game's window texture
- [x] Vulkan device, memory pools, textures (block-linear deswizzle, ASTC), samplers, sync and fences
- [x] Replay of the recorded NVN command streams: transfers, clears, draws and dispatches, pipelines and the shader
  cache (`runtime/gfx_shader.c`); programs bound per stage, as UE4 binds them
- [x] `--frames N` with the Vulkan back end (600 pass, every draw recorded, no shader failures), `--null-gfx`, and
  `--shot PATH`
- [x] One connected controller without input (`runtime/ov_hid.c`), so the controller applet returns at once
- [x] Boot to the title state: the boot sequence used to wait forever in `WaitPreSyncBCAT` after the startup logo, a
  race in the game's BCAT pre-sync thread that a nifm request resolving at once exposed; a request now stays on hold for
  100 ms (`runtime/ov_services.c`, docs/coverage.md), and every run reaches `OnMenuTitle` / `MenuTitle` at frame 55
- [x] The title screen drawn (`--frames 600 --shot`): the background movie decoded on the host with libvpx
  (`runtime/ov_movie.c`); textures whose handle the translator packs from a separate texture and a separate sampler,
  which bound the zero texture before (every UE4 draw: the picture was black from the startup logo on); buffer textures
  through texel buffer views (UE4's vertex data); and a geometry stage for UE4's volume colour-grading LUT
- [x] Colour banding in the title's smooth gradients (sky, fog): not in the picture. The `--shot` PNGs were stored
  uncompressed (8 MB) and image viewers that re-encode large files showed steps; the texels are smooth. Shots are
  deflated with zlib now (`boot.c` rt_write_png)
- [ ] Vulkan validation layer runs; the recorder thread (`vk_rec.c`)

## Milestone 5 - Playable

Input into the connected controller, audio output, saves; first tester build through the launcher.

- [x] Controller input (`runtime/input.c`, `runtime/ov_hid.c`): the first SDL3 gamepad (face buttons by position, as
  on a Switch controller), both sticks, the triggers, and a keyboard map (docs/building.md, Input), merged with an
  input script, into the Pro Controller the game reads with `GetNpadState` twice a frame; the window thread stores
  the state in atomics, the game's threads read them
- [x] `--input-script FILE` (presses on given presents) and a boot sequence log (`runtime/game_state.c`, `game: boot
  sequence <State>`): `--frames 640 --input-script tests/input/title_a.txt` leaves the title (`Finish` at present 617)
  in every run, headless and on Vulkan; the gamepad and keyboard paths were driven through SDL's own events (a virtual
  gamepad and pushed key events) to the same result
- [x] Past the title (docs/coverage.md, Past the title): a function-discovery fix in `recomp/gen.py` (ADRP+ADD across
  an overwrite of the register split a function of main and left a jump-table target unreachable),
  `IHardwareOpusDecoder` command 8, and RomFS reads that thaw frozen guest memory first. The intro movie, the opening
  cutscene and the first level run; 20 000 presents without a stop
- [x] The picture in 3D scenes (hard colour steps and blown-out highlights in the shots): the steps were the viewer's,
  as on the title (docs/coverage.md, Past the title); render targets of the kitchen, the cutscene and the first level
  read back smooth, and eye adaptation sets the exposure UE4's way (0.18 over the measured average luminance). The
  white glow on the characters at present 6000 comes from the bloom of that scene; not compared with the console yet
- [x] The game froze now and then after the intro movie (about one run in four to 6000 presents; three in five when
  the movie was skipped with +): a guest spin loop (`NOP; LDR; CBNZ`, an allocator lock in main+0x4719d0) was lifted to
  plain loads, and clang kept the lock word in a register and spun on it after another thread had released it.
  `recomp/gen.py` puts a compiler barrier on the back edge of every loop without stores, calls or atomics
  (`rt_poll_barrier`, `runtime/cpu.h`), and YIELD / WFE / WFI pause the host core (`rt_spin_hint`)
- [x] `tests/input/level_skip.txt`: + skips the intro movie and, with A, the opening cutscenes; the first level is in
  control by present 4000 instead of 12000
- [x] Keyboard in a windowed run, typed into the window: the title, its menu (d-pad, B to close), the setup dialogs and
  on to `Finish`. A tap shorter than the game's poll interval counts for the next two polls (`input.c`, the latch)
- [x] A physical gamepad in a windowed run: a DualSense on the title and its menus (face buttons by position, d-pad,
  shoulders, triggers, +)
- [x] The title ignores presses until present 300, in every run, headless and on Vulkan: its logo intro runs 246 game
  frames (8.2 s at 30 fps) after `MenuTitle` and the game reads but ignores presses until it ends. The wait counts
  frames, not time (a slowed process waits as many presents), so a console waits as long; not ours to fix
  (docs/coverage.md, Past the title). `title_a.txt` presses from present 310 and reaches `Finish` at present 617
- [x] Audio output (docs/coverage.md, Audio): Wwise mixes in software and appends its final mix to `audout:u`, which
  plays it on the host's default output through SDL3 and gives buffers back as the device takes them; `hwopus` decodes
  with libopus (the cutscene voices). Headless runs stay silent and paced by the host clock; `PLUCKOMP_AUDIO=0` turns
  output off, `PLUCKOMP_AUDIO_DUMP` writes a WAV of it. A stuck or vanished device neither blocks the game nor speeds
  it up
- [x] Movie sound (docs/coverage.md, Audio): UE4's own audio mixer plays the intro movie's music through `audren:u`,
  which had the silent mixer; `audio_mixer.c` (TotK Recomp's mixer) now mixes its voices and plays them on a second
  SDL3 stream next to Wwise's, paced by the device. Headless runs stay silent and unchanged
- [x] Saves across runs (docs/coverage.md, Saves): a story saved in one run continues in the next, headless and
  windowed; `load_save.txt` continues the save `level_skip.txt` makes and is in the prologue level by present 3600. A
  process killed in the middle of a save commit loses at most that commit (`PLUCKOMP_SAVE_KILL`, every step checked)
- [x] Launcher (`installer/`, docs/architecture.md, Launcher): installs into its own folder, starts the game, and
  updates it from GitHub Releases, rebuilding from the remembered game files and keeping saves and the shader cache.
  A release carries the prebuilt translator and a pinned MSYS2 CLANG64 toolchain asset, so a player needs no
  development tools. Checked against a local fake release server: a clean folder installs (16 min here) and reaches
  the title; 0.0.1 to 0.0.2 keeps the `level_skip.txt` save (`load_save.txt` continues it) and the shader cache; an
  update killed mid-compile leaves 0.0.2 starting, one killed mid-commit is finished on the next start. The
  background is a placeholder pattern the launcher draws until there is original art; the release workflow
  (`.github/workflows/release.yml`) makes drafts, with `docs/releases/<version>.md` as the body
- [x] Tester build through the launcher: 0.1.0 (`docs/releases/0.1.0.md`), built by the release workflow on GitHub
  from tag `v0.1.0` and published as the latest release. Checked on the draft's own assets: both zips match `SHA256SUMS` and
  `release.json`; the toolchain zip (`2c3f48bb31e410c6`) is byte-identical to one built from a clean clone; every file
  of the launcher zip passes `tools/check_content.py`'s checks and the zip carries `LICENSE`, `THIRD_PARTY_NOTICES.md`
  and the SDL3 and libiconv licences. A clean folder with the toolchain zip in `downloads/` (a draft cannot be
  fetched) installed in 16 to 30 minutes over three installs on a 10-core, 16 GB machine; `title_a.txt` reaches
  `Finish` at 617, `level_skip.txt` commits slot A, `load_save.txt` continues it (`Finish` at 571). Once published,
  a fresh folder fetched the toolchain from the release through the public API and checked it, and the update check
  of an installed 0.1.0 found 0.1.0 as the latest
- [x] Update on GitHub: the installed 0.1.0 updated to the published 0.1.1 (`docs/releases/0.1.1.md`, the launcher's
  background art) and committed it; the 0.1.1 launcher started in its place and cleared the old files, the shader
  cache (703 entries) and the `level_skip.txt` save were kept, and `load_save.txt` continues that save (`Finish` at
  571). The first try failed in `sync_tree`: the window thread's `P()` calls reused the path buffers the sync still
  held (`installer/src/tasks.c` P, per-thread buffers since 0781287). Launchers up to 0.1.1 keep that race when they
  update; a second try got through
- [x] 0.1.2 with the update fixes (`docs/releases/0.1.2.md`: per-thread path buffers, and `sync_tree` stopping on a
  folder it cannot read instead of emptying its copy). The draft's assets matched `SHA256SUMS` and `release.json`, the
  toolchain zip was 0.1.1's, and every file of the launcher zip passed `tools/check_content.py`. The installed 0.1.1
  updated to the published 0.1.2 and committed it (`logs/task.log`: 2 files of `work/src` changed, 5 compile steps);
  the shader cache (703 entries) and the `level_skip.txt` save were kept, and `load_save.txt` on a copy of the
  profile continues it (`Finish` at 571, present 3600 passed). The update session's `logs/launcher.log` was lost: the
  old launcher still had it open when it started the new one, whose rename to `launcher.1.log` failed, so it truncated
  the file. For the same reason the new launcher's cleanup left `Pluckomp.old.exe` and `SDL3.old.dll` in place.
  Since then `relaunch` passes `--after <pid>` and the new launcher waits for the old one to end (checked with two
  launchers: the log rotates and `Pluckomp.old.exe` is removed); a log it still cannot move is appended to. Updates
  run by launchers up to 0.1.2 keep the old behaviour
- [x] 0.1.3 (`docs/releases/0.1.3.md`): the audio renderer's mixer (the intro movie's music), the F1 menu with Resume
  and Quit game, and the launcher waiting for the one that started it. Built by the release workflow from tag
  `v0.1.3` and published as the latest release. The launcher zip matches `SHA256SUMS` and `release.json` and carries
  version 0.1.3's `audio_mixer.c`, `menu.c` and the prebuilt translator; the toolchain zip is 0.1.2's
  (`2c3f48bb31e410c6`, same SHA-256)
- [ ] Update an installed 0.1.2 to the published 0.1.3: the save and the shader cache kept, the intro movie's music
  heard, and the leftover `Pluckomp.old.exe` and `SDL3.old.dll` removed on the start after
- [x] 0.1.4 (`docs/releases/0.1.4.md`): Settings in the F1 menu (frame limit up to 144, display or unlimited,
  console mode, run in background, FPS overlay) and the launcher's build steps without console windows. Built by the
  release workflow from tag `v0.1.4` and published as the latest release. The launcher zip matches `SHA256SUMS` and
  `release.json` and carries version 0.1.4's `frame_rate.c` and `menu.c`; the toolchain zip is 0.1.3's
  (`2c3f48bb31e410c6`, same SHA-256)
- [ ] Update an installed 0.1.3 to the published 0.1.4: the save and the shader cache kept, the settings written to
  `profile/settings.ini` and read on the next start, and no console windows on the update after it
- [x] 0.1.5 (`docs/releases/0.1.5.md`): the F1 menu's Display tab (window mode, resolution, frame limit, FPS overlay)
  with an Apply button, F11 saving the window mode, cutscenes at their speed above 30 fps and eShop dumps of the base
  game accepted. Built by the release workflow from tag `v0.1.5` and published as the latest release. The launcher zip
  matches `SHA256SUMS` and `release.json` and carries version 0.1.5's `frame_rate.c`, `menu.c` and
  `exefs_hashes.json`; the toolchain zip is 0.1.4's (`2c3f48bb31e410c6`, same SHA-256)
- [ ] Update an installed 0.1.4 to the published 0.1.5: the save, the shader cache and `profile/settings.ini` kept, and
  the Frame limit and FPS overlay values now shown on the Display tab
- [x] 0.1.6 (`docs/releases/0.1.6.md`): shadows under creatures and steady lighting between runs (storage texel buffers
  replayed, shader-stored images GPU-owned), exposure and capsule shadows with the compute shared-memory size passed to
  the translator, stencil planes sampled as unsigned integers, odd-sized tutorial videos, evenly paced movies and a
  launcher error box sized to its message. Built by the release workflow from tag `v0.1.6` and published as the latest
  release. The launcher zip matches `SHA256SUMS` and `release.json` and carries version 0.1.6's `ov_movie.c`,
  `vk_exec_draw.c` and a translator whose id matches a local build with patch 0018; the toolchain zip is 0.1.5's
  (`2c3f48bb31e410c6`, same SHA-256)
- [ ] Update an installed 0.1.5 to the published 0.1.6: the save, the settings and the shader cache kept, and the
  shaders translated again on the first start
- [x] 0.1.7 (`docs/releases/0.1.7.md`): the game resolution, 3D render scale and dynamic resolution in the F1 menu's
  Display tab, and setjmp calls with a second return (the crash of issue 3). Built by the release workflow from tag
  `v0.1.7` and published as the latest release. The launcher zip matches `SHA256SUMS` and `release.json` and carries
  version 0.1.7's `gfx_res.c`; the toolchain zip is 0.1.6's (`2c3f48bb31e410c6`, same SHA-256)
- [ ] Update an installed 0.1.6 to the published 0.1.7: the save, the settings and the shader cache kept, and the new
  Display tab rows read from `profile/settings.ini`
- [x] 0.1.8 (`docs/releases/0.1.8.md`): the software keyboard panel and the host profanity filter (the naming crash of
  issue 8), Pikmin movement above 30 fps (issue 9), sRGB copies without a second encode (issue 10), the one Resolution
  row, the looping title movie, the generator's single OpenBLAS thread (issue 7), the shorter toolchain folder (issue
  5) and the hidden Debug tab. Built by the release workflow from tag `v0.1.8` and published as the latest release.
  The launcher zip matches `SHA256SUMS` and `release.json` and carries version 0.1.8's `osk.c`, `swkbd.c`,
  `debug_warp.c`, `vk_exec_xfer.c`, `patches.py` and `gen.py`; the toolchain zip is 0.1.7's (`2c3f48bb31e410c6`,
  same SHA-256)
- [ ] Update an installed 0.1.7 to the published 0.1.8: the save, the settings and the shader cache kept, every chunk
  lifted again, the toolchain folder renamed to its 16-character id instead of unpacked, and the window size kept in
  the Resolution row
- [x] 0.1.9 (`docs/releases/0.1.9.md`): the game's frame, menus and HUD at the window's resolution, the Display tab's
  row descriptions and the Window size row, the VSync and Aspect ratio rows, and frame rates above 30 fps marked
  experimental. Built by the release workflow from tag `v0.1.9` and published as the latest release. The launcher zip
  matches `SHA256SUMS` and `release.json` and carries version 0.1.9's `gfx_res.c`, `menu.c`, `vk_exec_xfer.c` and
  `vk_texture.c`; the toolchain zip is 0.1.8's (`2c3f48bb31e410c6`, same SHA-256)
- [ ] Update an installed 0.1.8 to the published 0.1.9: the save, the settings and the shader cache kept, and the
  window size kept in the Window size row
- [x] 0.2.0 (`docs/releases/0.2.0.md`), the first alpha: FSR 1 upscaling of the 3D scene with the Upscaler and FSR
  sharpness rows, experimental FSR 3.1 and DLSS, the launcher's Settings panel with Download DLSS, and clean dumps
  that differ only in unused files and merged base game files accepted. Built by the release workflow from tag
  `v0.2.0` and published as the latest release. The launcher zip matches `SHA256SUMS` and `release.json` and carries
  version 0.2.0's `vk_fsr.c`, `vk_fsr3.cpp`, `vk_dlss.c` and `vk_scene.c`; the toolchain zip is 0.1.9's
  (`2c3f48bb31e410c6`, same SHA-256)
- [x] Update an installed 0.1.9 to the published 0.2.0: in a folder installed from the published 0.1.9 zip with the
  100% save, the 0.1.9 launcher's window found 0.2.0 and offered Update to 0.2.0, ran the update (`--do update`, the
  task the button starts; the code generator unchanged, so only the runtime rebuilt), committed it and, after its
  notice was closed, started the new launcher, which showed v0.2.0 and its Settings button and removed the old
  files. The profile (every save file by SHA-256), `settings.ini` and the shader cache (1063 files, the pipeline
  cache by SHA-256) were kept. `load_save.txt` to present 3600 then reached the base on 0.2.0 as on 0.1.9 with 0
  validation errors and 0 shader failures; the old `render_scale = 80` was ignored and FSR 1 upscaled 1600x900 to
  1920x1080
