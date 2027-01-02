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

## Toolchain (Linux)

On Ubuntu 24.04 or Linux Mint 22, `bash tools/setup_linux.sh` installs everything through apt and sudo: clang 20 (as
`clang` in `/usr/local/bin`), lld, Ninja, glslc, spirv-tools, the Vulkan loader, libvpx, Opus, zlib, and the .NET 10
SDK with NativeAOT. It also builds the versions the Windows toolchain pins from their upstream tags into `/usr/local`:
SDL3 3.4.20, the Vulkan headers 1.4.363 and the Vulkan Memory Allocator 3.5.0 header. Other distributions need the same
packages. Then `python3 -m venv .venv-linux` and `.venv-linux/bin/pip install -r requirements.txt`; `.venv` is left to
Windows, so one checkout can serve both systems.

A checkout shared with Windows should build into a folder of its own, for example
`python tools/build_game.py --out ~/pluckomp-linux/<title>-v<version>`, so the two builds do not overwrite each other's
Ninja state and objects. `build/extract` and `generated/` can be shared. Build the shader translator beside it with
`python tools/build_xlate.py --out ~/pluckomp-linux/xlate`: on Linux the runtime looks for `xlate/pluckomp_xlate` in the
folders above the executable as well as `build/xlate/` (runtime/gfx_shader.c init_paths). Pass `--profile` with a
folder of its own too, so Linux runs keep their saves apart from the Windows ones in `build/profile`.

## One-time setup

```
git config core.hooksPath .githooks
copy config.example.toml config.local.toml
```

Edit `config.local.toml` to point at your own game dump and keys.

## Steps

1. `python tools/extract.py` - unpack ExeFS and RomFS of the base game and each update into
   `build/extract/<title id>/v<version>/`, and check the ExeFS against `tools/data/exefs_hashes.json`. That table lists
   the builds we know, not the only ones allowed: code that differs from it is refused only when it does not match the
   hash tree of its own NCA either, which means a damaged dump or wrong keys. A different `main.npdm` (each release
   signs its own) or base game ExeFS under an update is reported and accepted. The content of a file says whether it is
   an NSP or an XCI, not its name, and an XCI may be trimmed or hold the update too. Title keys come from the tickets
   in the files, or from a `title.keys` beside the keys file. A `[build]` table in the config (`title`, `version`)
   names the update to extract when the files hold several; the launcher writes one. The RomFS
   (11 GB) is written for the newest version only; an update's RomFS is rebuilt from the base game, so list the base
   game too. `--verify` checks the RomFS against its hash tree first, `--no-romfs` skips it. NSZ / XCZ inputs must be
   decompressed first.

2. `python recomp/gen.py` - lift `main`, `subsdk0` and `sdk` of the newest extracted version to C in
   `generated/<title id>-v<version>/`, one chunk file per few thousand functions plus a function table per module.
   `--exefs` / `--out` pick another version; `--jobs` sets the worker count (default: by free memory, about 1 GB
   per worker). Unchanged chunks are reused on the next run (`--no-cache` lifts all).

3. `python tools/build_game.py` - compile the generated C and `runtime/` into
   `build/<title id>-v<version>/pluckomp.exe` with clang and Ninja (MSYS2 UCRT64 when installed, else from PATH, such as
   llvm-mingw). The default `--cpu v2` target needs SSE4.2 and POPCNT but not AVX or AVX2; `--cpu v3` requires the
   x86-64-v3 feature set (AVX2, FMA and BMI2). The first build compiles about 2 GB of C and takes a while; later builds
   recompile what changed.
   `--jobs` sets the parallel compiles of generated code (default: by free memory).

4. `python tools/build_xlate.py` - build the shader translator `build/xlate/pluckomp_xlate.exe` from
   `tools/vendor/ryujinx` with `tools/xlate/patches/` applied to a copy under `build/xlate/`. Takes under a minute.

The supported version is 2.0.1 (v393216). `gen.py` says how many of its patches fit `main` and warns when some do not.

### Moving to another game version

1. Extract it and add its ExeFS hashes to `tools/data/exefs_hashes.json`.
2. `python tools/port_addresses.py OLD_EXEFS NEW_EXEFS` finds every address of the old `main` that the patches, hooks
   and docs name again in the new one. It reports what is missing, ambiguous or changed inside, and the numbers that a
   person has to change. `--write` applies the rest; run it once, on sources that are still for the old version.
3. Change the version names in the runtime (`ov_display_version`, the "not the v... main" messages) and `target` in
   `installer/game.json`, with the size of the new RomFS.
4. Build, then check the hooks in a run's log: vtable slots and field offsets are not something the search proves.

## Running

`pluckomp.exe` reads the ExeFS and RomFS of the version it was built from (`--exefs DIR`, `--romfs DIR` pick others)
and keeps saves under `build/profile` (`--profile DIR`). It writes its log to stderr and to `logs/pluckomp.log` next to
the executable.

- `pluckomp.exe --selftest` - layout, dispatch table and host functions, without game files
- `pluckomp.exe --probe-loader` - load and relocate the modules, check the bindings, and run v2.0.1's setjmp site at
  `main+0x8ca6d8` (issue 3) through a longjmp and back
- `pluckomp.exe --boot` - run the game to its first NVN call and exit 0
- `pluckomp.exe --frames N` - run the game to its Nth present and exit 0. A window opens; shaders are translated on
  first use (the translator must be built) and cached in `shader-cache/` next to the executable, pipelines in
  `pipeline-cache.bin` and `pipeline-keys.bin`
- `--null-gfx` - the null graphics back end: no GPU and no window, presents are logged
- `--shot PATH` - with `--frames N`, save the Nth presented picture as a PNG
- `PLUCKOMP_SHOTS=FIRST-LAST[/STEP]` - save every STEP-th present from FIRST through LAST as `shot-<present>.png` in
  `PLUCKOMP_SHOTS_DIR` (default the working directory), to follow a change over frames; each shot waits for the GPU,
  so the run slows while it lasts
- `--mods DIR` - load the mods in DIR, as the profile's `mods.txt` orders and switches them ([mods.md](mods.md));
  `--no-mods` turns them all off for the run (see Mods)
- `--input-script FILE` - press controller buttons on given presents, for headless runs (see Input)
- `PLUCKOMP_VK_VALIDATION=1` - the Khronos validation layer, when installed; `PLUCKOMP_TRACE=gfx` adds a line per frame
  with its submits, passes, draws recorded of those seen, clears, copies and dispatches; `PLUCKOMP_TRACE=perf` the
  frame timing every 60 presents
- `PLUCKOMP_TRACE=perf` also logs, where the driver has `VK_KHR_present_wait`, when the display showed each present:
  every 60 presents a `shown:` line with the interval and how many frames stayed up for 0 (dropped), 1, 2, 3, 4 or
  more refreshes, and `changes`, the frames that stayed up for a different count than the one before (judder);
  `shown: run:` at exit has the run's mean, 1% low and max. The times follow the display only when the game's window
  is not composited: borderless or fullscreen under X11 (windowed, they follow the compositor's copy, about 33.3 ms
  apart whatever the refresh rate)
- `PLUCKOMP_TRACE=gfx` also logs every present mode the window's surface offers
- `PLUCKOMP_SWKBD_ANSWER=<text>|<cancel>|<initial>` - answer the game's software keyboard (naming the player)
  without opening the keyboard panel
- `PLUCKOMP_OSK_TEST=N` - at present N, open the keyboard panel with a sample request (as for the player's name) and
  log the answer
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
are the selected SDL gamepad (by default the first available, while the window has the focus, or in the background when both background settings are enabled), the
keyboard while the window has the focus, and the input script, all at once.

Gamepad buttons go by position, as on a Switch controller: the right face button is A, the bottom one B, the top one
X, the left one Y, whatever is printed on them (an Xbox pad's B is the Switch's A). The shoulders are L and R, the
triggers ZL and ZR, Start and Back are + and -.

The controller's two vibration motors are the gamepad's rumble: the game's low band (160 Hz) drives the gamepad's low
frequency motor and its high band (320 Hz) the high frequency one, the stronger of the left and right motors in each.
`PLUCKOMP_RUMBLE` (the Controls group's Rumble row) scales it in percent: `0` (Off), `50` (Low), `100` (Normal, the
default), `150` (Strong); by hand 0 to 200. The gamepad stays still while another window has the focus, unless
Gamepad in background is on. A gamepad SDL cannot rumble is logged once (`input: gamepad ... cannot rumble`).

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

These are the defaults: the PC Settings page's Map controls (below) changes them. Keys go by their place on a US
layout (SDL scancodes), so on AZERTY the left stick is Z Q S D. F11 switches between a window and fullscreen (the
fullscreen kind last used, borderless at first) and saves the choice as the window mode.

The mouse pointer is hidden from a press on the gamepad, or a stick or trigger moved past halfway, until the mouse
moves, clicks or scrolls (`runtime/gfx_window_sdl.c` pointer_event). The keyboard leaves it as it is.

F1 opens and closes a small panel over the game picture with Resume, PC Settings and Quit game. On a gamepad Start and Back (+ and -) pressed together do the same, and so does the Guide button where the system
leaves it to the game (Steam Deck keeps it). The game sees the first of Start and Back before the second comes. While
the panel is open the game gets no input and keeps running behind it. Up / Down (W / S, the d-pad, the left stick)
move, Enter or the game's A picks, Escape or the game's B closes it, and the mouse works too: hovering an item selects
it, a left click picks it. Quit game ends the game as closing the window does. PC Settings opens the same settings
on a page the runtime draws itself (`runtime/menu.c`), with a tab per group instead of sections: L / R (Q / E, Page
Up / Page Down) switch tabs, Up / Down move, Left / Right change a value, A steps it or picks an action, X (Delete)
clears a Map controls cell, and B (Escape, or F1) goes back to the panel, asking first about changes not applied. It
works like the game's page below, with the same Apply, prompts and Map controls. The mouse works it too: hovering
selects a row, a left click steps its value forward (on `<` or `>`, that way) or picks an action, a right click steps
it back, a click on a tab opens it and on a shoulder hint switches tab, the wheel scrolls a tab longer than the
page, and Apply, the prompts' buttons and the bar's
Back and Confirm take clicks; in Map controls a click on a cell waits for its new input (another click cancels) and a
right click clears it. A right click anywhere else goes back. While the game's
PC Settings page is open, the panel's PC Settings is greyed out, as both would edit the same changes.

The settings are on the **PC Settings** page, behind a PC Settings button the runtime adds to the game's own Options
(`runtime/game_settings.c`, v2.0.1 only): second in the title screen's Options list (- or + on the title opens it), and
below the grid of the Options the pause menu opens in the field. On another version the log says
`game_settings: not the v2.0.1 main; no PC Settings button in the game's menus` and the settings are edited in
`settings.ini` or with the environment variables below. Closing the page returns to the game's Options.

The page is the game's own Settings screen with the runtime's rows in it (`runtime/settings_page.c`): a tab per group,
Display, Graphics, Audio, Controls and Pluckomp, shown one at a time. The tabs are named side by side across the top
between the L and R icons, the open one in the game's highlight colour, and each ends in its Restore defaults row and
Apply. L / R (Q / E with the default keys) switch tab, going round from the last to the first, and open the next one at
its first row; changes wait on every tab. Up / Down move, and a long tab scrolls a row at a time under the tab bar,
which stays at the top; Left / Right change a value, A picks an action row, Y or X applies and B leaves. The page reads
the game's buttons as bound (Map controls below), so with the default keys the arrows, Enter, Y and Escape or Backspace
work it. It takes no mouse. A window of its own to the right of the list, made from the game's help box, names the row
with the cursor and explains it, and says why it is greyed, that the environment sets it or that it waits for a restart;
it covers no row, as the list moves left to make room for it. The bar at the bottom keeps the game's button icons with the page's
labels, and an L / R Tab guide. The text follows the game's language: Spanish for `es` and `es-419`, English otherwise.
The game's own Settings page, opened from its own button, is left as it was, and nothing on the PC Settings page writes
the game's save or changes the game's own settings.

A changed value is marked with `*` beside its label and does nothing yet: Apply (the row shows how many changes wait)
saves every changed value, in any group, and puts it in effect. Leaving the page with changes asks, in the game's own
dialog, **Apply**, **Keep editing** or **Discard**; B there keeps editing. The choices go to `settings.ini` in the
profile (`name = value` lines, the `PLUCKOMP_` prefix optional), which is read at start; an environment variable of the
same name wins, and its row is greyed with a note. The "Applies" column says when an applied value takes effect. A
"next start" value applied while the game runs shows `(restart)` beside it, its help says to quit and start the
game again, and the F1 panel shows Restart to apply until the value is set back to the one the game started with. A
row that has no effect with the other values (FSR sharpness with the bilinear upscaler, Window size in borderless mode)
is greyed out, and its help says why.

**Restore defaults**, the row before Apply on each group, stages the platform defaults for that group. Map controls has its
own **Reset all bindings**. Apply saves all groups together in one atomic write that keeps unrelated lines and
comments. If it fails, a dialog gives the reason with **Apply again** and **OK**, and the changes stay pending. F11
still toggles the window temporarily if the profile is read-only or the environment sets window mode.

When a window mode or resolution changes, Apply asks within 15 seconds, in the game's dialog with the seconds left,
whether to keep the new display. **Keep** saves the whole batch; **Revert** (or B) and the timeout restore the previous
display, and the edits stay staged for adjustment or discard. F11 is an immediate shortcut outside this prompt.

The launcher's **Settings** page has the same groups as tabs (Display, Graphics, Audio, Controls, and the Pluckomp
group as General), built from the same table (`runtime/settings_schema.c`, compiled into the launcher with
`SETTINGS_TABLE_ONLY`; `installer/src/prefs.c`), with the same values, defaults (`runtime/cfg_defaults.h`), greyed
rows and help. Left and right, the arrows or a click on the value change it; on Frame limit, typing a number from 30
to 240 sets a custom limit. A changed value is marked in yellow until **Apply** writes every change to `settings.ini`
in one edit that keeps comments and unrelated lines; it takes effect the next time the game starts. Leaving the page
with changes asks **Apply**, **Discard** or **Keep editing**. Map controls and the Debug tab stay in the game. The
**Launcher** tab has the **Safe display** switch. On writes windowed 1280x720, 30 FPS, VSync on, 16:9, Fit, bilinear
upscaling, static 100% scene scale and neutral colors, and keeps the values it replaced in
`profile/safe-display.ini`; off puts back each one whose setting still has its safe value, so a setting changed in the
meantime keeps its new value, and deletes that file (installer/src/main.c set_safe_display). It also has **Reset all settings**, which asks first, then removes every
setting from `settings.ini` (the PC Settings page's, the launcher's and the bindings) and keeps comments; the saves are
not touched. The page is read-only while the game or a task runs. Environment variables still take priority, and
their rows are greyed. `python tests/launcher/prefs_test.py` drives the page's model on a temporary profile.

The Pluckomp group (the last page):

| Row | Setting | Values | Applies |
| --- | --- | --- | --- |
| Console mode | `PLUCKOMP_OPERATION_MODE` | `docked`, `handheld` | next start |
| Text language | `PLUCKOMP_LANG` | `auto` (default: the language of `PLUCKOMP_LOCALE`, a BCP 47 tag, else of the user locale), or a language the game has text for: `en-US`, `en-GB`, `ja`, `fr`, `fr-CA`, `de`, `es`, `es-419`, `it`, `nl`, `pt-BR`, `ko`, `zh-Hans`, `zh-Hant`. Pikmin 4's NACP lists every Switch language but Portuguese and Russian, and told `ru` the game draws no text (issue 19): Portuguese becomes `pt-BR` and Russian, or any other language, `en-US`. The log's `oe:` line names the language chosen | next start |
| Run in background | `PLUCKOMP_ASSUME_FOCUS` | `1` continues running (default), `0` pauses guest threads including loading until focus returns | next focus change |
| Gamepad in background | `PLUCKOMP_BACKGROUND_INPUT` | `0` (default), `1`: the gamepad keeps controlling the game while another window has the focus (with Run in background on); the keyboard stays the game window's | on Apply |
| FPS overlay | `PLUCKOMP_FPS_OVERLAY` | `0` (default), `1`: the game's presents per second and mean frame time over half a second, in the window's top left corner | on Apply |

The Display group:

| Row | Setting | Values | Applies |
| --- | --- | --- | --- |
| Window mode | `PLUCKOMP_WINDOW_MODE` | `windowed` (default; a window of fixed size), `borderless` (a window over the whole monitor), `fullscreen` (exclusive, in the display mode closest to the resolution at the desktop's refresh rate); unset, `PLUCKOMP_FULLSCREEN=1` means borderless | on Apply |
| Window size | `PLUCKOMP_WINDOW_SIZE` | `1280x720`, `1280x800`, `1366x768`, `1600x900`, `1920x1080` (default), `1920x1200`, `2560x1440`, `2560x1600`, `3200x1800`, `3840x2160`, and for ultrawide monitors `2560x1080`, `3440x1440`, `5120x1440`; by hand any `<w>x<h>` from 640x360 to 7680x4320. The window's drawable area, or the fullscreen display mode; borderless uses the monitor's own. The game renders its frame, menus and HUD at it: the game resolution scale is the window's height over the console's (1080 docked, 720 handheld), held to 0.5 to 4 | on Apply |
| Game aspect | `PLUCKOMP_GAME_ASPECT` | `16:9` (default, the console's), `21:9` (2560x1080 docked, 1704x720 handheld), `32:9`, `window` (the window's shape, held to 16:9 to 32:9). The game renders at that shape with the console's height: its HUD goes to the screen's edges and the 3D view shows more to the sides with the same vertical view (see below) | next start |
| Picture fit | `PLUCKOMP_ASPECT` | `fit` (default: the picture keeps its shape, black bars in a window of another shape), `stretch` (fills the window) | on Apply |
| Frame limit | `PLUCKOMP_FPS_LIMIT` | 30 (default), 40, 45, 60, 75, 90, 120, 144, 165, 200, 240, `display` (the monitor's rate, up to 240), `unlimited` (no pacing). Any other whole number from 30 to 240, typed into `settings.ini` or the launcher, works too and shows as Custom (N FPS); Left / Right from it step to the nearest preset; a number is held to 240 at most. A limit the refresh rate is not a multiple of judders: each frame stays up for a whole number of refreshes, so 30 on a 40 Hz display shows frames for 1, 1 and 2 refreshes, 40 on 60 Hz for 1 and 2, 30 on 75 Hz for 2 and 3 | on Apply |
| VSync | `PLUCKOMP_VK_PRESENT` | `mailbox` (default, shown as Fast: no tearing, no waiting, frames the monitor cannot show are dropped), `fifo` (On: each present waits for the monitor), `immediate` (Off: may tear). A mode the driver does not offer falls back to `fifo`, and the row shows the mode in use after the one chosen. On Linux, Fast on a driver without mailbox (NVIDIA under X11) uses FIFO_LATEST_READY when the driver has `VK_EXT_present_mode_fifo_latest_ready`, which also shows each frame whole at a refresh and drops the ones the display cannot show; the row reads Fast (latest ready). Gamescope (the Steam Deck's Game Mode) offers mailbox, `fifo_latest_ready` and `fifo` but not `immediate`, so Off gets On there; it composites every frame, so nothing tears under it | on Apply (a new swapchain) |

The Graphics group:

| Row | Setting | Values | Applies |
| --- | --- | --- | --- |
| Upscaler | `PLUCKOMP_UPSCALER` | `fsr` (default: AMD FidelityFX Super Resolution 1, edge-adaptive upscaling and sharpening), `fsr3` (experimental: AMD FidelityFX Super Resolution 3.1, temporal upscaling and anti-aliasing; see below), `dlss` (experimental: NVIDIA DLSS on the same inputs; an RTX GPU and `nvngx_dlss.dll` beside the executable, else FSR 1 stands in; see below), `game` (the game's own bilinear upscale). The game renders its 3D at 5/6 of the window on each side (1600x900 of 1920x1080), so it is upscaled in every 3D scene; the game's own dynamic resolution and the one above vary that a little or lower it. The page greys FSR sharpness out with the bilinear upscaler and DLSS. If the temporal upscaler fails, the row reports FSR 1 and sharpening becomes available | on Apply (next frame) |
| FSR sharpness | `PLUCKOMP_FSR_SHARPNESS` | `0` (no sharpening pass), `20`, `40`, `60`, `80` (default), `100`; by hand 0 to 100. FSR 1's RCAS pass, or FSR 3.1's own | on Apply (next frame) |
| 3D render scale | PLUCKOMP_SCENE_SCALE | 50 to 120% of the normal scene dimensions. 100% by default. Dynamic resolution uses it as its ceiling. The HUD stays at output resolution | on Apply |
| Dynamic resolution | `PLUCKOMP_DYNAMIC_RES` | `0` (default), `1`: the 3D resolution goes down, to half of the game's own at most, while the GPU is busy for more than 92% of the frame limit's frame time, and back up below 70%, in 5% steps at most once a second | on Apply |
| Anisotropic filtering | PLUCKOMP_ANISO | game (default), 2, 4, 8, 16. Raises filtering on eligible tiled textures up to the GPU limit | next start |
| Brightness | PLUCKOMP_BRIGHTNESS | 50 to 150%, default 100% | on Apply |
| Saturation | PLUCKOMP_SATURATION | 0 (grayscale) to 150%, default 100% | on Apply |

Color adjustments use the 8-bit RGBA or BGRA swapchain after the game image and before the overlays.
Neutral settings skip this pass. The raw game texture captured by --shot excludes these adjustments.
Use the menu test hook or an input script's `SHOT=` for captures of the final display.

The Audio group controls the shared SDL playback device. Disabling the device with PLUCKOMP_AUDIO=0 disables
these controls. All three volume levels start at 100% and step by 5% down to zero.

| Row | Setting | Scope | Applies |
| --- | --- | --- | --- |
| Master volume | PLUCKOMP_VOLUME | All streams on the game's logical device | on Apply |
| Mute in background | PLUCKOMP_BACKGROUND_MUTE | 0 (default) or 1. Restores master gain on focus return | on Apply |
| Game mix | PLUCKOMP_GAME_VOLUME | Combined Wwise output including music, effects and voices | on Apply |
| Music | PLUCKOMP_MUSIC_VOLUME | Wwise music, 0-100% (default 100) | on Apply |
| Voices | PLUCKOMP_VOICE_VOLUME | Wwise dialogue, 0-100% (default 100). Creature calls and action sounds follow Effects | on Apply |
| Effects | PLUCKOMP_EFFECTS_VOLUME | Other Wwise sources including UI and ambience, 0-100% (default 100) | on Apply |
| Movie mix | PLUCKOMP_MOVIE_VOLUME | UE audio renderer, including movie soundtracks. Sounds mixed by Wwise over a movie still use Game mix | on Apply |
| Output device | PLUCKOMP_OUTPUT_DEVICE | 0 follows the system default. 1 to 8 select a playback slot. Missing slots fall back to the default. Device order can change | next start |

In Controls, left and right stick dead zones (PLUCKOMP_LEFT_DEADZONE and PLUCKOMP_RIGHT_DEADZONE) start at 10%.
Choose 0 to 40% in 5% steps. Each stick uses a circular dead zone and rescales the remaining range to full travel.
Invert right stick X and Y (PLUCKOMP_INVERT_RIGHT_X and PLUCKOMP_INVERT_RIGHT_Y) start off. They reverse the
respective gamepad and keyboard axes, including in the game's own menus. The PC Settings page and input scripts are unaffected.

Controller selection (PLUCKOMP_CONTROLLER) uses the SDL connection order. Auto (0) keeps the active pad.
A numbered slot (1 to 8) takes over when available. Only the selected pad operates the PC Settings page and the F1 panel.
Changing the slot takes effect on Apply. The list can reorder after a disconnect.

Mouse camera (PLUCKOMP_MOUSE_CAMERA=1) uses relative movement while holding the right mouse button.
Release it to restore the pointer. Focus loss and opening a host overlay also release capture.
It starts off and emulates the right stick, including its turn-rate limit and its effects in game menus.
It does not provide native pointer input. Gyro aiming is not offered, since it could only steer the same
emulated stick.

PLUCKOMP_STICK_SENSITIVITY and PLUCKOMP_MOUSE_SENSITIVITY independently scale the physical right stick and the
mouse. Both start at 100%. The page offers 25% to 400%. Scripted stick input
takes precedence. The physical stick setting leaves keyboard directions at full travel.

The Controls group starts with Map controls, whose A (Enter) shows its rows in place of the page's (B returns to the
Map controls row, keeping their changes until Apply or leaving PC Settings; L / R do nothing there), then Controller, Rumble
(`PLUCKOMP_RUMBLE`, see Input; on Apply), the dead zones, the inversions and the sensitivities above. Map controls has
a row per Switch button and stick direction, then Reset all bindings and Apply. Its title names the column it shows,
the keyboard's or the gamepad's, and Left / Right switch between them. A (Enter) on a row waits for a key (keyboard
column) or a gamepad button or trigger (gamepad column): the one pressed becomes that row's only input in the column,
and leaves any other row that had it. Escape or an input of the other kind cancels; F1, F11, Escape and Guide cannot
be bound. X clears the row's inputs in the column. Reset all bindings sets every row back to the defaults above. As on
the rest of the page, a changed row is marked with `*` until Apply. The face buttons show the connected gamepad's own
labels where SDL knows them (an Xbox pad's bottom button shows as A). In the gamepad column the stick directions are
greyed: the sticks themselves stay the gamepad's sticks. A new binding of A, B, X, Y or the d-pad also moves the
page's own controls with it.

The bindings go to `settings.ini` as `key_<name>` and `pad_<name>` (`PLUCKOMP_KEY_<NAME>`, `PLUCKOMP_PAD_<NAME>`;
only those that differ from the default), names A B X Y L R ZL ZR PLUS MINUS LSTICK RSTICK UP DOWN LEFT RIGHT and,
keys only, LS_UP LS_DOWN LS_LEFT LS_RIGHT RS_UP RS_DOWN RS_LEFT RS_RIGHT. The value is `none` or up to two inputs
separated by commas: SDL key names (`Return`, `Left Shift`, `Keypad +`; `Comma` and `Hash` for `,` and `#`), and for
the gamepad `south`, `east`, `west`, `north`, `back`, `start`, `leftstick`, `rightstick`, `leftshoulder`,
`rightshoulder`, `dpup`, `dpdown`, `dpleft`, `dpright`, `lefttrigger`, `righttrigger`, `misc1`, `leftpaddle1`,
`rightpaddle1`, `leftpaddle2`, `rightpaddle2`, `touchpad`. A value that does not parse is logged and the default
stays. They take effect on Apply.

By default the 3D is rendered at the game's own share of the window: 1600x900 of 1920x1080, so 3200x1800 in a 3840x2160 window.
`PLUCKOMP_RENDER_SCALE` (a percentage of that, 25 to 400) overrides PLUCKOMP_SCENE_SCALE for tests, only when set in the environment. A legacy RENDER_SCALE line in settings.ini stays ignored.

A wider game aspect (issue 12) needs two patches of the game (`recomp/patches.py`). Unreal sets the game's resolution
through the cvar `r.SetRes`, `1920x1080w` docked; its sink takes the width from `runtime/gfx_res.c` rt_game_width,
which widens a 16:9 resolution to the game aspect at the same height, so the engine resizes its viewport, window
images and screen-sized targets to it and lays out the HUD for it. Pikmin 4's cameras also hold their view to 16:9,
which would put black bars beside the scene inside the wider frame: the engine's projection takes rt_view_aspect_bits
and rt_view_fov_bits for a 16:9 perspective view, the game's shape and the horizontal field of view that keeps the
vertical one (Hor+). Views of other shapes are left as the game made them. A third patch, in the engine's canvas
layout, stretches bars the game lays 1920 wide (the console's width) and at most 200 tall at the screen's left edge,
centre or right edge across the wider screen, as the button bar of the "Load rescue file now?" dialog
(`runtime/gfx_res.c` rt_canvas_slot_widen). Whole 16:9 panels, as the file select's, keep their shape and stay
centred. The present fits the wider picture into the window like any other (`PLUCKOMP_ASPECT`).

The window size and the 3D render scale make the game's screen-sized render targets (2D, 16:9 or the game aspect, at least 256 wide)
larger or smaller than the game creates them; viewports, scissors, copies and the shaders' texel coordinates follow
(`runtime/vk_texture.c` render_scale_of, `runtime/gfx_res.c`). The window images, where the game composes its frame and
draws its menus, HUD and text, take the window's scale; the other targets take the 3D render scale on top. A target a
shader stores into, or whose texels the CPU reads or writes, stays at the game's size, with every target of its size,
format and flags, and the log names each such kind and why ("stay at the game's size"). Pikmin 4 stores into two small
R16G16 float targets of its post-processing (640x360 and 533x300 docked); nothing stores into its window images.
`--shot` and `PLUCKOMP_SHOTS` save the window image at the size it is rendered at.

Pikmin 4 renders its 3D into a picture of its own (1600x900 docked, varied a little by its own dynamic resolution) and
draws it into the window image with one bilinear sample per pixel before the HUD. With `PLUCKOMP_UPSCALER=fsr` the
replay knows that draw by its fragment shader and, when the picture is smaller than the draw's viewport, records FSR 1
in its place: EASU from the picture's rectangle (the one the game's shader holds its coordinates to) to the viewport,
RCAS at the chosen sharpness, and a copy into the window image (`runtime/vk_exec_draw.c` upscale_draw,
`runtime/vk_fsr.c`). The log line `vk: FSR upscales the 3D picture WxH to WxH` names each new size.

`PLUCKOMP_UPSCALER=fsr3` runs AMD FSR 3.1 (the FidelityFX SDK 1.1.4's upscaler on its Vulkan backend,
`runtime/vk_fsr3.cpp`) at the same draw, also when the picture is as large as the viewport. Pikmin 4 has no temporal
anti-aliasing of its own (its anti-aliasing is a pass after the tonemap), so the inputs a temporal upscaler needs are
made by the replay (`runtime/vk_scene.c`):

- Jitter: draws of more than four vertices into a pass whose 32-bit depth target has the 3D picture's shape, at its
  size or half of it, have their viewport moved by a sub-pixel Halton(2,3) offset. Full-screen draws and the shadow
  maps are left alone. A frame is jittered only after one FSR 3.1 upscaled.
- Camera: UE4's View uniform buffer (4704 bytes) of the first draw into the scene depth whose ViewToClip is a
  perspective; its WorldToClip, with last frame's, gives the reprojection.
- Motion vectors: a compute pass reprojects the scene depth with it (`runtime/shaders/scene_mv.comp`). They carry the
  camera's motion only, so moving creatures and Pikmin can leave short trails.

FSR 3.1 reads the tonemapped picture (SDR), the scene depth (inverted, infinite far plane) and those motion vectors and
writes an image of the viewport's size, which a blit puts into the window image. The log says
`vk: FSR 3.1 upscales the 3D picture WxH to WxH` at the first frames and after each history reset, and every 600
upscaled frames how many found no camera. `PLUCKOMP_FSR3_DEBUG=1` turns on the SDK's input checks (warnings in the log),
`PLUCKOMP_FSR3_VIEW=1` shows FSR 3.1's own debug view in place of the picture. The SDK's shaders are built by
`python tools/ffx_shaders.py` (glslangValidator from MSYS2 CLANG64) into the committed
`runtime/third_party/FidelityFX/spirv/ffx_fsr3upscaler_vk.h`.

`PLUCKOMP_UPSCALER=dlss` runs NVIDIA DLSS super resolution on the same inputs at the same draw (`runtime/vk_dlss.c`).
No NVIDIA SDK code is built in: the driver's NGX core (`_nvngx.dll`, found through the registry key
`HKLM\SOFTWARE\NVIDIA Corporation\Global\NGXCore`; `libnvidia-ngx.so.1` on Linux) is loaded at start on an NVIDIA
GPU and its Vulkan extensions are added to the device, so DLSS can be picked at any time. NGX comes up at the first
DLSS frame and loads the DLSS model library from the executable's folder: `nvngx_dlss.dll` (310.x), which NVIDIA
distributes with its DLSS SDK (https://github.com/NVIDIA/DLSS, `lib/Windows_x86_64/rel/`) and which this repository
does not carry. The feature is made for the highest quality mode whose render size range (NGX's optimal settings) takes the
scene, at that range's largest size, with the scene as its top left subrectangle: at a 1920x1080 window that is Quality,
960x540 to 1920x1080, so the game's dynamic resolution keeps one feature and its history. A scene outside the range
makes a new one. The models are NVIDIA's recommendation for 310.x (K, M for Performance, L for
Ultra Performance); `PLUCKOMP_DLSS_PRESET=a`..`m` takes one model in every mode. Without an RTX GPU, the NGX core or the
DLL, the log says why (`dlss: ...: DLSS off for this run`) and FSR 1 upscales instead.

The launcher fetches the DLL for players. Its Settings page has, on the Launcher tab, **Download DLSS**, which
asks first, with NVIDIA's license a button away, and then downloads `nvngx_dlss.dll` 310.9.16 from NVIDIA's repository
into `game/` (pinned to the commit of tag v310.9.16 and checked against its SHA-256, `DLSS_URL` and `DLSS_SHA256` in
`installer/src/launcher.h`; the `dlss` task, also `--headless --do dlss`). The button shows Installed instead when
`game/nvngx_dlss.dll` is there, whoever put it there, and disabled where NVIDIA's driver has no NGX core (the same
registry key). After a download `launcher.toml` has `dlss = 'yes'`, and an install, update or Play that finds the DLL
gone fetches it again (`installer/src/tasks.c` ensure_dlss); that download failing does not fail the task, the game
runs and FSR 1 stands in. `--settings` opens that tab at start (for `--shot`; `--page home|files|mods|settings` and
`--tab N` open any page and tab). FSR 1 and FSR 3.1 need nothing downloaded: their code and
shaders are in this repository and the launcher's toolchain compiles them with the game.

`PLUCKOMP_PASS_PROBE=FIRST-LAST` logs, for those presents, the first draw of each pass and every draw of six vertices
or fewer: targets, fragment shader id and sampled images; with `PLUCKOMP_UB_DUMP=DIR` the first draw of each pass with
a depth target also writes its vertex and fragment uniform buffers to DIR. Used to map the game's frame for FSR 3.1 and DLSS.

The game runs Unreal Engine's fixed frame rate at 30 fps: each frame advances its clock by 1/30 s. A limit above 30
turns that off, so the clock follows real time and frames are paced at the limit (`runtime/frame_rate.c`). Logic the
game counts in frames rather than time would run faster then, so the lifted code counts 30 of them a second at any limit
(`recomp/patches.py`, `rt_frame_pulse`); counts of uses, such as locks and list lengths, stay as they are. Input scripts
count presents and expect the default 30. Cutscenes keep their speed: the game's sequence players step by
`FApp::FixedDeltaTime`, and the lifted code gives them the frame's real delta above 30 instead. The Pikmin keep up with
the captain: where their movement takes 1/30 s for a frame (its stuck checks, the move target), the lifted code takes the
frame's delta (`recomp/patches.py`, issue 9).

After building, run `python tests/settings_test.py build/<title>-v<version>` to test settings with a temporary
profile, virtual controllers and SDL dummy audio and video. This uses the compiled objects and requires no game window.

`PLUCKOMP_MENU_TEST=N` opens the F1 panel at present N, then the panel's PC Settings page at each tab, Map controls
and the leave prompt, and saves each as `menu-test-<page>.png` (`quit`, `display`, ..., `map-controls`, `leave`, in
`PLUCKOMP_MENU_TEST_DIR`, default the working directory) once the present thread has painted it; it closes the panel
30 presents after the last and saves no setting (runtime/menu.c menu_test_frame). The game's PC Settings page is the
game's widgets, which `tests/input/pc_settings.txt` shoots (below).

The host's own panels (the F1 panel and its page, the software keyboard and the FPS overlay) are painted on the CPU
(runtime/ui_paint.c) as translucent cards with round corners, anti-aliased at the window's resolution, and blended
over the game picture by a compute pass (runtime/shaders/panel_blend.comp, gfx_present.c blend_panel), which dims the
game behind the F1 panel and the keyboard. Their text is the system's UI font, read from its TrueType file
(runtime/ui_font.c): Segoe UI (semibold for titles) on Windows; Noto Sans, DejaVu Sans or Liberation Sans from
`/usr/share/fonts` on Linux. Without any of them the panels fall back to their built-in 5x7 font. A panel is painted
again only when what it shows changes, since a full painting takes milliseconds at the window's resolution: each
present first records the painting without pixels (ui_paint.c ui_record) and compares it with the last (gfx_present.c
stage_panel).

The PC Settings page has a hidden Debug group for v2.0.1 (`runtime/debug_warp.c`): Unlock areas, Warp and Teleport. Only a line
`debug_menu = 1` typed into `settings.ini` in the profile turns it on, read at start; nothing else does, and the menu
never writes it. The log then says `debug: menu enabled by settings.ini`, the page shows the Debug group last, the F1
panel's page shows a Debug tab and both show DEBUG in their corner.
Unlock changes the loaded save (a game save made while it is on keeps it). `PLUCKOMP_DEBUG_TEST=<present>:<action>,...`
runs its actions headless (`save`, `return`, `up`, `unlock`, `unlock0`, `warp=<label>`) once the group is on, and four
that only it has: `portals` and `actors` list the level's portals and actors in the log, `to=<x>:<y>:<z>` moves the
captain to a place and `near=<class>` beside the nearest actor of a class, such as `near=GChappy_C`. With
`PLUCKOMP_MEASURE` on, `<level>+<present>:<action>` counts from the start of that level, as in an input script.

An input script (`--input-script FILE`) holds buttons on given presents. One entry per line, `#` starts a comment:

```
# FIRST[-LAST] NAME...: hold the NAMEs from present FIRST through LAST (FIRST alone: that present only)
320-325 A
380-385 A
400-460 LS=0,1        # left stick up; x and y in -1..1
@4-4.2 Y              # from 4 to 4.2 s of game time, in a run with PLUCKOMP_FPS_EXACT (see below)
1+318-408 LS=0,1      # frames 318 to 408 of the first level with a traced actor, with PLUCKOMP_MEASURE
```

NAMEs: `A B X Y L R ZL ZR PLUS MINUS LSTICK RSTICK UP DOWN LEFT RIGHT`, and `LS=x,y` / `RS=x,y`. Each entry is logged
when its first present comes, and the first 64 button changes the game reads are logged as `hid: buttons`. A button
pressed and released between two of the game's polls still shows in the next two. These go to the game alone. Two more
reach the runtime's own panels: `KEY=<SDL key name>` (`Return`, `Escape`, `Down`, `E`) presses that key through SDL's
event queue at FIRST and lets it go after LAST, as a keyboard does, and `SHOT=<name>` saves the window as shown, panels
included, as `<name>.png` in `PLUCKOMP_SHOTS_DIR`.
`tests/input/title_a.txt` leaves the title screen (see the roadmap, Milestone 5); `tests/input/level_skip.txt` also
skips the intro movie and the opening cutscenes and has the first level in control by present 4000.
`tests/input/load_save.txt` continues the story a `level_skip.txt` run saved (see Saves). `tests/input/pc_settings.txt`
opens the PC Settings page from the title screen, works it with the keyboard alone (Q and E switch group), saves a shot
of each group, Map controls and the leave prompt, and leaves without applying (its header says what the log shows).
`tests/input/pc_settings_close.txt` closes the field's menu from inside that page and opens it again (issue 29); it needs
a copy of a profile whose story is past the prologue. They expect what they were written for: `title_a.txt`,
`level_skip.txt` and `pc_settings.txt` an empty profile, `load_save.txt` one with that save, so give each check its own
`--profile`. `pc_settings.txt` needs a window (not `--null-gfx`) for its shots:

```
set PLUCKOMP_SHOTS_DIR=..\runs
pluckomp.exe --frames 3000 --profile ..\empty --input-script ..\..\tests\input\pc_settings.txt
```

### Measuring at another frame rate

The game's logic was written for 30 fps, so some of it goes wrong above that. To put numbers on it, run the same input
at two rates and compare what the actors do. Three variables, read at the start:

- `PLUCKOMP_MEASURE=FILE` writes a CSV trace: one `ai` line per frame for each chosen actor (game time, present, class,
  address, position, velocity, state) and a `jump-*` line for each call of the state in which a Pikmin or the captain
  jumps onto Oatchi. A `cam` line per frame has the camera's place, angles and field of view (times 1000, in the `result`
  column), and a `seq` line per frame and level sequence how many seconds into it the sequence is.
- `PLUCKOMP_MEASURE_CLASSES=GHappy,GPikmin` chooses the actors by the start of their class name; `*` is all of them.
- `PLUCKOMP_FPS_EXACT=N@K/S` makes every frame exactly 1/N s of game time, however long it takes to draw. The game runs
  at 30 until K frames after the first class of the list first ran in the Sth level that has it (1 without `/S`), then
  at N. Times in the trace and the `@` lines of an input script count from there. It needs the other two variables, and
  `PLUCKOMP_FPS_LIMIT` is ignored. `N~M@K/S` takes turns between frames of 1/N and 1/M s, which shows code that mixes up
  the last frame's length with this one's. With `:clock` at the end, N (above 30) becomes a frame limit as players set it
  instead: the game steps by the clock, and times are real ones.

```
set PLUCKOMP_MEASURE=..\runs\60.csv
set PLUCKOMP_MEASURE_CLASSES=GHappy,GAvatar,GPikmin
set PLUCKOMP_FPS_EXACT=60@30/2
pluckomp.exe --null-gfx --frames 3400 --profile ..\saves --input-script ..\runs\jump.txt
```

`python tools/compare_trace.py 30.csv 60.csv` shows the jumps side by side, `--actors` how far each actor is from where
it was in the first trace, `--jumps` every jump. `--states 30a.csv 30b.csv 60.csv` shows for each class and AI state how
often it was entered, how long it lasted and how fast the actor moved, and marks with `!` what differs from the first two
traces (two runs at 30) by more than they do from each other; `--all` shows the unmarked states too and `--to` ends the
comparison at a time. `--counters` shows how fast the game's frame counters run: at every
rate an AI state should count 30 updates per second, and an actor that leaves the ground should count as airborne within
0.1 s. `--camera` shows for each second how far the view is from the first trace's in place, angle and field of view, and
`--sequences` how fast each cutscene ran and how far its place is off. Run 30 fps twice first: two runs are not
identical, and their spread is what a difference has to exceed. Give each run its own copy of the profile, since the game
writes to it.

## Mods

`python tests/launcher/mods_test.py` checks the scanner (`runtime/mods_scan.c`) and the launcher's page model
(`installer/src/mods.c`) on made-up mods, without the game: every folder layout, every reason to refuse one, the order,
`mods.txt` and adding. For the game itself, `python tests/make_test_mod.py` makes test mods in `build/test-mods/` from
your extracted RomFS: two that change the title's "Press Any Button", two that repaint the title logo (white, and
transparent) as `.utoc` containers, a loose file, and four the game must refuse. Then, with a profile of its own:

```
pluckomp.exe --mods ..\test-mods --profile ..\modtest --frames 480 --shot title.png
```

The log lists the mods and why one is off, and names the file behind each `mod_<n>_P`; the picture shows the logo and
the text of whichever mod is higher in `..\modtest\mods.txt`. The test mods hold game data and stay in `build/`.

## Saves

Saves live in the profile (`build/profile`, `--profile DIR`): the committed save under `save/<user>/`, the working
copy and the commit in progress under `save-tx/`, the three saves before the current one under `save-backup/`,
the copies made before the active mods changed under `save-mods/`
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

## Launcher

The player's program (`installer/`, docs/architecture.md, Launcher): C on SDL3, for Windows and Linux. The platform
calls are in `installer/src/plat_win.c` and `installer/src/plat_linux.c`.

- `python installer/build_launcher.py` - `build/launcher/bin/Pluckomp.exe` with `SDL3.dll` and `libiconv-2.dll`, or
  on Linux `build/launcher/bin/Pluckomp` with `libSDL3.so.0` and `licenses/SDL3.txt` (system clang and SDL3 as
  `tools/setup_linux.sh` installs them; an RPATH of `$ORIGIN`). `--version` (default `VERSION`) and `--repo` (default
  `hydradosantos-code/Pluckomp-no-AVX2`, the repository whose releases it updates from) are built in; `--console` makes a
  console program for debugging (Windows). The window draws everything itself, anti-aliased at the screen's pixel
  density (`installer/src/draw.c`): text in Baloo 2 (`installer/fonts/`, SIL Open Font License) through stb_truetype
  (`installer/src/third_party/`), and the garden art and icons painted at start from shapes in
  `installer/src/art.c`, so the launcher carries no image files but the icon of its exe.
- `python tools/app_icon.py` - draws `tools/icon/pluckomp.ico`, the icon of `Pluckomp.exe` and `pluckomp.exe` on Windows,
  again after an edit of `tools/icon/pluckomp.svg` (48 px and up) or `pluckomp-small.svg` (below). Needs `rsvg-convert`
  (MSYS2 CLANG64 `librsvg`); the builds use the committed `.ico`.
- `python installer/toolchain.py --out build/launcher/toolchain` - the player's toolchain from the MSYS2 CLANG64
  packages pinned in `installer/toolchain.lock` (each checked against its SHA-256), with the licences in
  `share/licenses/`. `--cache DIR` keeps the downloaded packages; `--lock` resolves the packages again from the
  repository and rewrites the lock (then check that the game still builds with it). Needs Python 3.14+.
- `PLUCKOMP_TOOLCHAIN=DIR` - `tools/build_game.py` (and so `build_launcher.py`) takes clang, lld, Ninja and the CLANG64
  libraries from that toolchain instead of `C:\msys64`. The launcher sets it for the builds it runs.
- `python installer/make_release.py --launcher build/launcher/bin --toolchain build/launcher/toolchain` - the release
  assets in `build/release/`: `Pluckomp-<version>-windows-x64.zip`, `pluckomp-toolchain-<id>-windows-x64.zip`,
  `release.json` and `SHA256SUMS`. The code is the files git tracks (`--src` picks another checkout), the translator
  comes from `build/xlate` (`--xlate`), and every packed file passes `tools/check_content.py`'s checks. On Linux
  (`--platform linux`, the default there) it makes `Pluckomp-<version>-linux-x64.zip` and
  `pluckomp-toolchain-<id>-linux-x64.zip`, with the
  launcher and translator marked executable, and takes `--toolchain` as the zip `installer/toolchain_linux.py` made.
  `--merge DIR... --out DIR` combines the release folders of both platforms
  into one `release.json` and `SHA256SUMS`.

### Linux

The Linux launcher works as the Windows one does, with a toolchain asset of its own, so that it installs on a machine
with no compiler, headers or Python packages, a Steam Deck included.

- `python installer/toolchain_linux.py --zip build/launcher/toolchain-linux.zip --sdl3 /usr/local` - the toolchain:
  Ubuntu 24.04 packages from snapshot.ubuntu.com (clang 20 and lld, glibc's headers and libraries, libstdc++, Ninja,
  Python 3.12 with numpy, cryptography and lz4, libvpx, Opus, zlib and the Vulkan loader), each checked against the
  SHA-256 in `installer/toolchain-linux.lock`; the Vulkan headers 1.4.363 and VMA 3.5.0 from their tags; and SDL3
  3.4.20 from an install prefix (`--sdl3`; `tools/setup_linux.sh` builds one into `/usr/local`). `--lock SNAPSHOT`
  resolves the packages again in that snapshot (`YYYYMMDDTHHMMSSZ`) and rewrites the lock; `--cache DIR` keeps the
  downloads; `--extract ZIP DIR` unpacks a toolchain zip as the launcher does. Needs Python 3.14+ or the `zstd`
  command. About 154 MiB zipped,
  511 MiB unpacked.
- The zip is a sysroot: `usr/` from the packages, with glibc's own shared libraries and loader moved to `lib/` and
  `lib64/`, where its `libc.so` linker script names them, and `usr/local/` with SDL3, the Vulkan headers and VMA. Its
  symbolic links are zip entries with the Unix link mode, which the launcher's unzip makes again (only links that stay
  inside the folder). Package licences are in `usr/share/doc/<package>/copyright`.
- The tools run from it on the host's glibc. Each program in `usr/` has a DT_RPATH, relative to itself, naming
  `usr/lib/x86_64-linux-gnu`, `usr/local/lib` and `usr/lib/llvm-20/lib` (not `lib/`), written by patchelf (pinned in the
  lock as a `tool`, run only by the machine that packs the toolchain). LD_LIBRARY_PATH stays off them: Ninja runs
  every command through the host's `/bin/sh`, which would load the toolchain's libraries too, and Arch's bash fails with
  Ubuntu's older libreadline. The launcher puts `usr/bin` and `usr/lib/llvm-20/bin` first on PATH, sets
  `OPENSSL_MODULES` to `usr/lib/x86_64-linux-gnu/ossl-modules` (Ubuntu's libcrypto looks for its providers in
  `/usr/lib/x86_64-linux-gnu/ossl-modules`, which SteamOS lacks, and `cryptography` fails without the legacy one)
  and `PLUCKOMP_TOOLCHAIN`, and runs Ubuntu's `usr/bin/python3.12`, which finds its library beside itself. The newest
  glibc symbol version the toolchain's programs and libraries need is 2.38, the same as the game's, and the install
  checks the host has it.
- With `PLUCKOMP_TOOLCHAIN` set on Linux, `tools/build_game.py` and `installer/build_launcher.py` take clang, lld and
  Ninja from the toolchain and compile and link with `--sysroot` set to it, and the game bundles the toolchain's SDL3,
  libvpx and Opus. The game it builds needs glibc 2.38, as before.
- `tests/linux_toolchain_smoke.py`, run with the toolchain's Python in that environment, imports the packages and
  compiles all of `runtime/` with the toolchain against a made-up module layout; the release workflow runs it on
  Ubuntu and in an Arch Linux container, the base of SteamOS.

Other differences from Windows: downloads go through the system's `libcurl.so.4`, loaded at run time (HTTPS only,
redirects to HTTPS only); the build tools run in a process group of their own that the launcher ends when it exits or
gets SIGINT, SIGTERM or SIGHUP, and that the kernel's parent-death signal ends if the launcher is killed; the game
starts in a session of its own (`setsid`), so it outlives the launcher; programs copied into `game/` are made
executable again (`plat_make_executable`); and the DLSS download is not offered yet, as the launcher has no pinned
`libnvidia-ngx-dlss.so` to fetch.

### Settings file

`launcher.toml` next to `Pluckomp.exe`, written by the launcher when the player picks files:

```toml
[game]
base = 'D:\Games\Pikmin 4.xci'                  # base game, NSP or XCI
updates = ['D:\Games\Pikmin 4 v2.0.1.nsp']      # update files
keys = 'D:\Switch\prod.keys'                    # passed to tools/extract.py by path, never read by the launcher

[update]
api = 'https://api.github.com'                  # GitHub API root; plain http is accepted only for 127.0.0.1
repo = 'hydradosantos-code/Pluckomp-no-AVX2'    # whose releases to install and update from

[upscaler]
dlss = 'yes'                                    # set when the player downloads DLSS in Settings
dlss_url = 'http://127.0.0.1:8799/nvngx_dlss.dll'   # tests only: where nvngx_dlss.dll comes from (default: NVIDIA's)
```

For each install the launcher writes `work/extract.toml` from it for `tools/extract.py --config`.

### Running it

- `Pluckomp.exe` - the window. `--do install|update|check|play|scan` starts that task; `--headless --do TASK` runs it with
  no window and exits 0 on success (logs in `logs/launcher.log` and `logs/task.log`). After `--`, extra arguments go
  to `pluckomp.exe` on play (`Pluckomp.exe --headless --do play -- --frames 400 --shot title.png`).
- `--shot FILE.bmp` (with `--shot-after MS`) - save the window once, for docs.
- `--preview-install [STEP]` - show the window as it looks during a first install, going round the real steps from
  STEP (1-8) with made-up progress and log lines. Nothing runs and nothing is written; it is for checking the look.
- `--after PID` - wait up to 15 s for that process to end before starting. A launcher that replaced itself starts the
  new one with its own PID, so the new one can rotate `logs/launcher.log` and remove the old exe and DLLs. If the log
  still cannot be moved, the new launcher appends to it instead of truncating it.
- `PLUCKOMP_LAUNCHER_KILL=POINT` - debug: end the launcher at once at that point, as a kill would. `step:<name>` at the
  start of a step (`check`, `toolchain`, `exefs`, `extract`, `generate`, `compile`, `translator`, `install`,
  `commit`, `update-check`, `download`, `unpack`), `journal:<n>` after the nth move of the commit. The build tools
  end with it (on Windows they run in a job object that closes with the launcher; on Linux the kernel's parent-death
  signal ends the tool the launcher started).

### The game version and older launchers

`installer/game.json` names the version the launcher builds in `target`. Its top-level fields stay at 2.0.0: launchers
up to 0.4.1 read only those, and they run a new release's tools with them during an update. For such a launcher
`recomp/gen.py` and `tools/build_game.py` keep the 2.0.0 game that is already built and succeed (`tools/retired.py`), so
the new launcher gets installed. `tests/retired_test.py` checks that.

The new launcher reads the installed game's version from `game/game-version.txt` (missing: 2.0.0). While it is not the
target, Home shows the move and Play still starts the old game. An install copies the saves to
`profile/backup-<version>/`, commits the new game, then deletes the 2.0.0 folders in `work/`. The version of the chosen
files comes from `tools/extract.py --scan`, which reads only the title lists; `--headless --do scan` logs what it finds.

### Releases

`.github/workflows/release.yml` runs on a pushed tag `v<VERSION>` (or by hand): its Windows job builds the toolchain,
the translator and the launcher (with the toolchain it ships) and runs `make_release.py`; its Linux job, on Ubuntu
24.04, runs `tools/setup_linux.sh` (with `PLUCKOMP_SKIP_DOTNET=1`, .NET coming from `actions/setup-dotnet`) and builds
the Linux toolchain (with the SDL3 that script built), smoke-tests it on Ubuntu and in Arch Linux, and builds the
Linux translator, the launcher (with the toolchain it ships) and the zip; its publish job merges the two (`make_release.py --merge`) and attaches the
assets to a **draft** release whose body is `docs/releases/<VERSION>.md` (the run fails without it). Running it again for the same
tag replaces the assets and notes of that draft; a published release is left alone. Publishing the draft on GitHub is what makes it the latest release the launchers see. By hand, the
same: `installer/toolchain.py --out`, `tools/build_xlate.py`, `installer/build_launcher.py` with `PLUCKOMP_TOOLCHAIN`,
`installer/make_release.py` on each platform and `--merge`, then upload the merged folder's files (both launcher zips,
both toolchain zips, `release.json` and `SHA256SUMS`) to a release named `v<VERSION>`.

To try an update without a release, serve release folders locally:

```
python tests/launcher/fake_releases.py --root build/launcher/releases     # build/launcher/releases/<version>/<assets>
```

and set `api = 'http://127.0.0.1:8765'` in the test folder's `launcher.toml`. `--rate KIB` slows downloads.
`python tests/launcher/sync_test.py` checks that the launcher dates the files an update changed as new, so that Ninja
builds them again. `python tests/launcher/switch_test.py` checks the move from 2.0.0: when the old data is deleted, and
the copy of the saves.

## Steam, the Steam Runtime and the Steam Deck (Linux)

### What the binary needs

`objdump -T pluckomp` asks for glibc 2.38 at most: the `__isoc23_*` names glibc 2.38's headers give `strtol`,
`strtoul`, `sscanf` and `fscanf`, and `arc4random` (2.36). libstdc++ is linked statically and nothing asks for
`GLIBCXX`. The libraries it names are `libvulkan.so.1`, `libSDL3.so.0`, `libvpx.so.9`, `libopus.so.0`, `libz.so.1`,
`libm`, `libgcc_s` and `libc`. The shader translator (`xlate/pluckomp_xlate`, NativeAOT) asks for glibc 2.34 and
`libm` only.

On Linux `tools/build_game.py` copies `libSDL3.so.0`, `libvpx.so.9` and `libopus.so.0` beside the binary, with their
licences in `licenses/`, and links with an RPATH of `$ORIGIN` (DT_RPATH, which the loader searches before
`LD_LIBRARY_PATH`), so the build folder carries what SteamOS or an older Steam Runtime lacks; `--no-bundle` leaves
them out. The Vulkan loader, zlib and glibc always come from the system or the runtime. The build folder also needs
the translator: the runtime looks for `xlate/pluckomp_xlate` in the folders above the binary (runtime/gfx_shader.c
init_paths), so keep `xlate/` beside the build folder, or package it.

### A folder to copy to a Deck

`tools/package_linux.py` (Linux only) makes a folder that runs on its own:

```
.venv-linux/bin/python tools/package_linux.py --build ~/pluckomp-linux/<title>-v<version> --out ~/pluckomp-linux/deck/Pluckomp
```

It holds `pluckomp` with the bundled libraries and `licenses/` (with this project's licence and notices), the
translator (`pluckomp_xlate` and `pluckomp_xlate.id` beside `pluckomp`, which init_paths tries first), the build's
`shader-cache/` and `pipeline-keys.bin`, `pluckomp.sh` and a README; `--no-caches` leaves the two caches out. 446 MiB
for v2.0.0 when last measured (136 MiB as a .tar.gz), of which `pluckomp` is 407 MiB. The caches are safe to carry: a shader whose cache
key differs on the other machine (another translator, other host answers, runtime/gfx_shader.c gfx_shader_set_host)
is translated again there from its stored input (`shader-cache/in/`), and the boot prewarm builds the pipelines met
here from `pipeline-keys.bin`. `pipeline-cache.bin` is not copied: it is the driver's own blob, which another GPU or
driver rejects by its header.

`pluckomp.sh [GAME_DIR] [options]` passes `--exefs`, `--romfs`, `--profile ./profile` and `--mods ./mods`; the binary's own default
paths point into the checkout it was built from (`modules.c` `rt_default_exefs`, `rt_default_romfs`). GAME_DIR holds
the game's `exefs/` and `romfs/` (`build/extract/<title>/<version>/`, 11 GB, copied separately); without it
the first line of `game-dir.txt` beside the script names it, else `./game`. A `--profile` among the options wins. The
log goes to `logs/pluckomp.log` and Mesa's shader cache to `mesa-cache/` in the folder.

What the folder carries from the game: `pluckomp` is the game's code recompiled, and `modules.c` bakes into it the
module layout, the ExeFS files' SHA-256 (checked at load) and the two default paths; the shader cache holds the game's
shaders (`in/`) and their SPIR-V. Nothing else: no ExeFS, RomFS or keys. Like the build folder, it is for the user's
own machines and stays out of the repository (the tool refuses an `--out` inside the checkout). The Switch's shared
fonts, which only Chinese and Korean text needs, are read from `shared-fonts/` beside the binary or
`<romfs>/../../firmware/shared-fonts` (runtime/ov_system.c ov_shared_font_dir); the tool copies none.

Checked from a copy at `~/pluckomp-linux/deck-copy/Pluckomp` with the game in its `game/`: `--selftest` and the
level_skip run to present 4000 in SteamLinuxRuntime_4 (`ldd` there shows the folder's SDL3, libvpx and Opus),
`strace` of a 600-present run shows no file access under the checkout, and with an empty `PLUCKOMP_SHADER_CACHE` the
shaders come from the folder's `pluckomp_xlate`. Run as a non-Steam game through `pluckomp.sh` it passes level_skip
too.

Where it runs: SteamOS 3 and SteamLinuxRuntime_4 (Debian 13, glibc 2.41, which also ships SDL3 3.4.18, libvpx 9 and
Opus). Steam Linux Runtime 3.0 (sniper, Debian 12) has glibc 2.36, too old for a build made on Ubuntu 24.04 (glibc
2.39), and so is the SDL3 built here. Supporting sniper would mean building in its SDK container
(`registry.gitlab.steamos.cloud/steamrt/sniper/sdk` with podman or docker); SteamLinuxRuntime_4 needs nothing.

### In SteamLinuxRuntime_4

With Steam's SteamLinuxRuntime_4 installed (it is a tool in the Steam library), its entry point runs a command in the
runtime's container (pressure-vessel). The home folder is shared; another folder the build reads, such as a checkout
on another drive that holds `build/extract`, must be named:

```
SLR=~/.steam/steam/steamapps/common/SteamLinuxRuntime_4
cd ~/pluckomp-linux/<title>-v<version>
PRESSURE_VESSEL_FILESYSTEMS_RW=/mnt/shared $SLR/_v2-entry-point --verb=waitforexitandrun -- ./pluckomp --selftest
PRESSURE_VESSEL_FILESYSTEMS_RW=/mnt/shared $SLR/_v2-entry-point --verb=waitforexitandrun -- \
  ./pluckomp --frames 4000 --profile ~/pluckomp-linux/runs/slr/profile --input-script tests/input/level_skip.txt
```

(`tests/input/level_skip.txt` from the checkout.) `ldd` inside the container shows the bundled SDL3, libvpx and Opus
and the runtime's own glibc and Vulkan loader. `--selftest`, `--boot` and the level_skip run to present 4000 pass in
it, at the same pacing as on the host.

### As a non-Steam game

Add it with Steam's Games > Add a Non-Steam Game to My Library (Browse, then the file). Point it at a small script
rather than the binary, so the run gets its trace, its profile and its log:

```
#!/bin/bash
cd ~/pluckomp-linux/<title>-v<version>
export PLUCKOMP_TRACE=gfx,perf
exec ./pluckomp --profile ~/pluckomp-linux/steam-profile > ~/pluckomp-linux/steam.log 2>&1
```

For gamescope, the game's Properties > Launch Options take it as a prefix, with gamescope's WSI layer in the game's
environment as `~/pluckomp-linux/runs/gs.sh` sets it up:

```
~/pluckomp-linux/runs/gs.sh 60 -- %command%
```

What Steam does to a native non-Steam game (Steam client of December 2026): it starts it on the host, not in a
runtime, with an empty `LD_LIBRARY_PATH`; it preloads `gameoverlayrenderer.so` (the 32-bit copy fails to preload with
a harmless `wrong ELF class` line) and turns on its overlay and Fossilize Vulkan layers, both of which load; it sets
`SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD=1` and a list of ignored devices, so with Steam Input on, SDL sees
Steam's virtual pad in place of the real one. Under gamescope the game gets the overlay's environment variable but
neither the preload nor the overlay layer. Measured on this desktop (RTX 4060, X11, a 75 Hz monitor; level_skip to
present 4000 at 30 fps, 1280x720 window):

| Run | Present modes offered | Mode | Mean | 1% low | Median 60-present interval |
|---|---|---|---|---|---|
| Steam Linux Runtime 4, no Steam | fifo, fifo_relaxed, immediate, fifo_latest_ready | fifo_latest_ready | 29.5 fps | 24.5 fps | - |
| Steam, plain | fifo, fifo_relaxed, immediate, fifo_latest_ready | fifo_latest_ready | 29.4 fps | 24.0 fps | 33.33 ms |
| Steam, nested gamescope -r 60 | mailbox, fifo_latest_ready, fifo | mailbox | 29.2 fps | 14.4 fps | 33.36 ms |
| nested gamescope -r 60, no Steam | mailbox, fifo_latest_ready, fifo | mailbox | 29.6 fps | 21.2 fps | 33.37 ms |

The longest present is the level's load (1.2-1.5 s) in every run. The first Steam + gamescope run (14.4 fps 1% low)
had two stretches of 12 frames of 70-100 ms each early on (presents 197-208 and 330-342) that the perf trace's waits
do not cover. Repeated on an idle desktop, alternating, they did not come back:

| Run (idle desktop) | Mean | 1% low | Max |
|---|---|---|---|
| Steam, nested gamescope -r 60, run 1 | 29.5 fps | 21.2 fps | 1186 ms |
| nested gamescope -r 60, no Steam, run 1 | 29.5 fps | 21.1 fps | 1251 ms |
| Steam, nested gamescope -r 60, run 2 | 29.5 fps | 21.2 fps | 1185 ms |
| nested gamescope -r 60, no Steam, run 2 | 29.4 fps | 21.2 fps | 1384 ms |

In all four the presents over 60 ms fall in the same places, the loads and scene changes around presents 600-720,
1020-1080, 1200-1260 and 1440-1500, so the 1% low under gamescope (21 against 24-25 fps without it) is gamescope's
and the game's, not Steam's. The first run's stretches came from something else on the desktop at the time; with
nothing to reproduce, Steam's Fossilize layer (`ENABLE_VK_LAYER_VALVE_steam_fossilize_1=0`) was not tried. The window
keeps its size under Steam, F1 opens and closes the menu, and the menu test's pages save as without Steam. Opening the overlay itself (Shift+Tab) was not tried.

Steam Input, with a DualSense on USB and the "Pluckomp plain" shortcut (Steam client of December 2026). In each case
the game reports one pad, `input: gamepad "DualSense Wireless Controller" is the Pro Controller`; its buttons and
sticks work, it rumbles (`input: first rumble`), and Options and Create together open and close the F1 menu:

| Controller setting of the shortcut | What SDL sees |
|---|---|
| Default | the real DualSense (054c:0ce6), read directly: Steam made no virtual pad for it and does not list it in `SDL_GAMECONTROLLER_IGNORE_DEVICES` |
| Enable Steam Input | Steam's virtual pad (28de:11ff, "Microsoft X-Box 360 pad 0"), which SDL names after the real pad; the DualSense is on the ignore list |
| Disable Steam Input | the real DualSense, as with the default |

Over Bluetooth the pad did not come up at all on this desktop: BlueZ refused its HID link ("Rejected connection from
!bonded device"), as the pairing had not bonded; pairing it again from `bluetoothctl` (pair, trust, connect) or a USB
cable fixes that.

### Steam Deck defaults

On a Steam Deck (`SteamDeck=1` in the environment, which Steam sets there, or the DMI board name `Jupiter` or `Galileo`
in `/sys/class/dmi/id/board_name`; `SteamDeck=0` turns it off) the Linux build starts from other defaults
(runtime/cfg.c deck_defaults): window size 1280x800, borderless, and the handheld console mode. The log says so in a
`cfg: Steam Deck (...)` line. The environment and `settings.ini` still win over them, as over every default.

Handheld fits the Deck's screen better. The game resolution follows, on Linux, the height of the picture fitted into the
window (runtime/gfx_res.c out_scale_of), 720 lines of the 1280x800 screen with 40-row bars above and below, so in
handheld mode the game draws its field, menus and HUD at the console's own 1280x720 with no scaling at all, where docked
draws 1600x900, which the scale turns into 1067x600 and FSR 1 upscales to 1280x720. Windows keeps the window's whole
height.
To try the defaults on another machine, set `SteamDeck=1` and run in a 1280x800 nested gamescope, where borderless gets
the Deck's screen size (on a larger monitor borderless takes the monitor's size):

```
SteamDeck=1 PLUCKOMP_MENU_TEST=300 PLUCKOMP_MENU_TEST_DIR=~/pluckomp-linux/runs/deck \
  ~/pluckomp-linux/runs/gs.sh 60 -- ./pluckomp --frames 4000 --shot ~/pluckomp-linux/runs/deck/last.png \
  --profile ~/pluckomp-linux/runs/deck/profile --input-script tests/input/level_skip.txt
```

### Checks that need a Deck

Each with an empty profile of its own and `PLUCKOMP_TRACE=gfx,perf`; compare the `gfx: present mode`, `gfx: monitor
refresh rate` and `shown: run` lines. In Game Mode, use the script above as the non-Steam game (Launch Options
`PLUCKOMP_TRACE=gfx,perf %command%` work too) and read the log over SSH or in Desktop Mode.

1. Game Mode present modes and cadence at each refresh rate: set the Quick Access menu's refresh rate to 60, then 40
   (and 90 on an OLED Deck), frame limit off, and run level_skip to present 4000:
   `PLUCKOMP_TRACE=gfx,perf ./pluckomp --frames 4000 --profile ~/runs/gm60/profile --input-script level_skip.txt > ~/runs/gm60/log.txt 2>&1`.
   At 60 Hz the `refreshes per frame` should be mostly 2, at 40 Hz alternating 1 and 2 (30 fps does not divide 40),
   at 90 Hz mostly 3.
2. Desktop Mode: the same run from Konsole, borderless and then `PLUCKOMP_WINDOW_MODE=fullscreen`, to see the modes
   KWin offers and whether mailbox is among them.
3. Steam's frame limiter with mailbox: in Game Mode at 60 Hz, set the limiter to 30 and run once with the default
   (`PLUCKOMP_VK_PRESENT=mailbox`) and once with `PLUCKOMP_VK_PRESENT=fifo`; compare the 1% low and `changes` of the
   `shown: run` lines, and whether `PLUCKOMP_FPS_LIMIT=0` with the limiter alone paces as well.
4. Memory mode on the APU: `auto` picks `import` there (`mem: mode` line). Run level_skip with
   `PLUCKOMP_MEMORY=import` and with `PLUCKOMP_MEMORY=mirror`, and compare the mean, the 1% low and the
   `frametime:` lines.
5. Steam Input with the Deck's own controls: `input: SDL gamepads, 1 connected` with Steam's virtual pad, the game's
   buttons, rumble, the F1 panel from Start and Back pressed together (the Deck keeps Guide), and the PC Settings page
   from the game's Options. On this desktop a
   DualSense passed all of that with Steam Input on and off (above); the Deck's built-in controls only come through
   Steam Input.

## Checks

- `python tools/check_content.py` - the content guard CI runs
- `python tests/check_content_test.py` - unit checks for the guard
- `python tests/extract_test.py` - round trips of the extractor on synthetic NSP / XCI images
- `python tests/retired_test.py` - the tools let a launcher that knows only 2.0.0 through an update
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
