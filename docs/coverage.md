# SVC, IPC and NVN coverage

What Pikmin 4 v2.0.0 asks of the Switch OS and GPU driver, and how the host runtime answers it. Two runs:

- `PLUCKOMP_TRACE=svc,host,ipc pluckomp.exe --boot`: from `nn::init::Start` to the game's first NVN call
  (`nvnBootstrapLoader("nvnDeviceInitialize")` from main+0x60bc284, in UE4's NVN RHI bring-up).
- `PLUCKOMP_TRACE=svc,ipc,gfx pluckomp.exe --frames 600`: on to the 600th present with the null renderer (about 23 s
  on a 16-thread desktop).

The runs were made on 2.0.0. Pluckomp now builds 2.0.1, and the addresses given here are 2.0.1's. Its `sdk` and
`subsdk0` are the same files and only `main` differs, which imports eight `nn::bcat` functions less.

## How the OS boundary is cut

As in TotK Recomp, the boundary sits at the SDK's `nn::*` functions, not at IPC: the loader binds a host function
(`HOST_OVERRIDE`) in place of every GOT, GLOB_DAT and ABS64 relocation that names an overridden symbol. The SDK code
behind an override never runs, so the Horizon service it would have opened is never asked for. What is not overridden
runs lifted; if it reaches a service, `sm:` stops with the service's name (`ipc.c`), which is how each gap below was
found. Where the SDK client is a thin protocol layer (audio, Opus), the service itself is served in process instead,
so the SDK's own client code runs unchanged.

## Boot path, v2.0.0

The run passes the three module constructors (`main` 970 entries, `subsdk0` 45, `sdk` 110), `nnMain` and UE4's
engine pre-init: about 4260 SVCs on 20 guest threads, no IPC session other than `sm:`.

## First frames, v2.0.0

With `--frames 600` the game creates its NVN device, a 1280x720 RGBA8 window for the first three presents, then a
1920x1080 RGBA8 window (docked). Wwise brings up its audio on `audren:u`, `audout:u` and `hwopus`. The game then shows
the controller applet over and over (no controller is connected, see `nn::hid` below) and keeps presenting: 600
presents, 454 000 SVCs, 47 guest threads, 955 000 NVN calls to 170 distinct procs, exit 0.

### SVCs reached

| SVC | Name | Calls (`--boot`) | Calls (600 frames) | Served by |
|---|---|---|---|---|
| 0x01 | SetHeapSize | 1 | 1 | `memory.c` |
| 0x04 | MapMemory | 19 | 46 | `memory.c` (thread stacks) |
| 0x05 | UnmapMemory | | 6 | `memory.c` |
| 0x06 | QueryMemory | 59 | 146 | `memory.c`, `svc.c` |
| 0x08 | CreateThread | 19 | 46 | `kernel.c` |
| 0x09 | StartThread | 19 | 46 | `kernel.c` |
| 0x0A | ExitThread | | 7 | `kernel.c` |
| 0x0B | SleepThread | 1 | 197 960 | `kernel.c` |
| 0x0C | GetThreadPriority | 1 | 1 | `kernel.c` |
| 0x0D | SetThreadPriority | 18 | 40 | `kernel.c` |
| 0x0F | SetThreadCoreMask | 20 | 48 | `kernel.c` |
| 0x15 | CreateTransferMemory | | 1 | `ipc.c` (audio renderer work buffer) |
| 0x16 | CloseHandle | | 28 | `kernel.c` |
| 0x17 | ResetSignal | | 535 | `kernel.c` |
| 0x18 | WaitSynchronization | 2 | 18 | `kernel.c` |
| 0x1A | ArbitrateLock | 4 | 37 275 | `kernel.c` |
| 0x1B | ArbitrateUnlock | 66 | 65 920 | `kernel.c` |
| 0x1C | WaitProcessWideKeyAtomic | 78 | 47 766 | `kernel.c` |
| 0x1D | SignalProcessWideKey | 681 | 51 996 | `kernel.c` |
| 0x1F | ConnectToNamedPort | | 1 | `ipc.c` (`sm:` only) |
| 0x21 | SendSyncRequest | | 6550 | `ipc.c` |
| 0x25 | GetThreadId | 20 | 47 | `kernel.c` |
| 0x29 | GetInfo | 22 | 23 | `svc.c`, `memory.c` |
| 0x2C | MapPhysicalMemory | 3234 | 45 702 | `memory.c` (`nn::os::AllocateMemoryPages`) |
| 0x45 | CreateEvent | 1 | 2 | `kernel.c` |

GetSystemTick (0x1E) never shows: the lifter reads `CNTPCT_EL0` through `rt_ticks` instead. `svc.c` serves more SVCs
than this list (the rest of TotK Recomp's set); an SVC it does not know stops with its number and caller.

### IPC services reached

| Service | Reached through | Served by | Commands seen (600 frames) |
|---|---|---|---|
| `audren:u` | `nn::audio` (Wwise `CAkLEngine::InitPlatformContext`, `CAkSink`) | `audren.c` and its mixer `audio_mixer.c` (TotK Recomp): UE4's audio mixer (32 kHz, 64 voices, one device sink) plays the movie sound on it, mixed to a second SDL3 stream on the output device; headless, voices are consumed silently in real time | manager 0, 1, 4; `IAudioRenderer` 4 (RequestUpdate, 540), 5, 7; `IAudioDevice` 5, 10, 12 |
| `audout:u` | `nn::audio::OpenDefaultAudioOut` (Wwise `CAkSink::Init`) | `audout.c`: Wwise's final mix (PCM16, 48 kHz stereo, 1024 frames a buffer) to the selected output through SDL3 (`audio_sdl.c`), buffers given back as the device takes them; headless, given back in real time without output | manager 1; `IAudioOut` 0, 1, 2, 7 (append, 938), 8 (released, 4993) |
| `hwopus` | `nn::codec::HardwareOpusDecoder` (Wwise `CAkOpusDecodingMgr::Init`) | `hwopus.c`: libopus, one decoder per session; the SDK client converts the session to a CMIF domain (`ipc.c`) | manager 1 (GetWorkBufferSize, 10); no decoder opened yet. Past the title: manager 0, `IHardwareOpusDecoder` 8 (DecodeInterleaved, auto-select buffers), 48 kHz stereo, 48 decoders to present 12600 |

Every other service the game would open (fsp-srv, bsd:u, hid, nvdrv, time, appletOE, acc:u0, aoc:u, nifm:u, ...) is
answered by an override before the SDK gets to it.

### NVN procs reached

The game loads 519 NVN procs by name; `runtime/nvn_procs.inc` (TotK 1.2.1's list) has all but two of them,
`nvnDeviceApplyDeferredFinalizes` and `nvnQueueAcquireTexture`, which get NULL and are logged by name, as on hardware
for an unknown name. A proc that is in the table but has no implementation stops with its name when called. The 170
reached in 600 frames, by object:

| Object | Procs |
|---|---|
| Device, DeviceBuilder | Initialize, GetInteger, SetDepthMode, SetWindowOriginMode, GetSeparateSamplerHandle, GetSeparateTextureHandle, GetImageHandle, RegisterFastClearColor, RegisterFastClearDepth; SetDefaults, SetFlags |
| Queue, QueueBuilder | Initialize, SubmitCommands, Flush, Finish, WaitSync, PresentTexture; SetDefaults, SetDevice, SetCommandFlushThreshold, SetControlMemorySize |
| MemoryPool, MemoryPoolBuilder | Initialize, GetFlags, Map, GetBufferAddress, GetSize, Finalize; SetDefaults, SetDevice, SetFlags, SetStorage |
| Texture, TextureBuilder, TextureView, TexturePool | 9, 14, 5 and 3 procs (RegisterTexture, RegisterImage), including SetDepthStencilMode |
| Sampler, SamplerBuilder, SamplerPool | Initialize; 9 setters; Initialize, RegisterSampler |
| Program | Initialize, SetShaders |
| Window, WindowBuilder | Initialize, AcquireTexture, Get/SetPresentInterval, Finalize; SetDefaults, SetDevice, SetNativeWindow, SetTextures |
| Sync, Event, EventBuilder | Initialize, Wait, Finalize; Initialize, Signal, GetValue; SetStorage |
| CommandBuffer | 53 procs: recording and its memory, render targets, clears, viewports, binds, copies, barriers, counters, `FenceSync` |
| State objects | Blend 4, ChannelMask 2, Color 2, DepthStencil 7, Multisample 1, Polygon 3, VertexAttrib 3, VertexStream 3 |

Added for Pikmin 4 on top of TotK Recomp's front end: `nvnTexturePoolRegisterImage` (images share the texture pool's
ids), `nvnCommandBufferFenceSync` (a record the back end fences with its submission's value), `nvnQueueWaitSync`, and
stencil-plane sampling kept in the texture description instead of stopping.

## Imports and overrides

`main` and `subsdk0` import 1211 symbols, 530 of them from `nn::*`, `nv::` and the NVN / nvgr libraries. The counts
below are overrides the runtime defines, some of them (from TotK Recomp) for functions this version does not import.
Most of what runs lifted is pure library code (`nn::os` locks and events over SVCs, `nn::util`, `nn::mem`, `nn::lmem`,
`nn::cstd`, the `nn::prepo` report builders, the hid vibration mixer classes); the ones below would reach a service
once the game calls them.

| Area | Overrides defined (file) | Answer | Still lifted, reaches a service when called |
|---|---|---|---|
| `nn::fs` | 45 (`fs_host.c`, `romfs.c`) | RomFS from the extracted directory, saves under the profile directory | none |
| `nn::oe`, `applet`, `am` | 31 (`ov_system.c`, `ov_services.c`) | docked, focused, version 2.0.1; `ExecuteProgram` is a named fatal | none |
| `nn::time` | 16 (`ov_system.c`) | host clock and zone | none |
| `nn::account` | 11 (`ov_system.c`, `ov_services.c`) | one local user; no network service account | none |
| `nn::aoc` | 4 (`ov_system.c`, `ov_services.c`) | no add-on content | none |
| `nn::hid` | 31 (`ov_hid.c`) | one connected Pro Controller (player 1) driven by the host's gamepad, keyboard and input script (`input.c`); the game reads it through `GetNpadState` (full key, id No1) twice a frame. Its two vibration devices are the gamepad's rumble (`SendVibrationValue`, and `detail::SendVibrationValues`, which `VibrationNode::Update` sends the `VibrationTarget` values with). No nn::hid keyboard, mouse or touch input; `ShowControllerSupport` returns at once | none |
| `nn::socket` | 25 (`ov_services.c`) | no network: `Socket` fails with ENETDOWN | none |
| `nn::nifm`, `nn::bcat`, `nn::ldn` | 14 (`ov_services.c`) | no network: a submitted request stays on hold for 100 ms, then resolves unavailable; no delivery cache, no local wireless | `nn::nsd::ResolveEx`, `nn::ssl` |
| `nn::vi`, `nv` | 8 (`ov_services.c`) | display and layer identities, 60 Hz vsync event, graphics allocators recorded | none |
| `nn::prepo`, `nn::err`, `nn::ec`, `nn::ro`, `nn::pctl`, `nn::diag`, `nn::nfp`, `nn::pl` | (`ov_system.c`, `ov_services.c`) | dropped reports, no shop, no NFC reader, no shared font | `nn::ngc::ProfanityFilter` (system data; not reached in 600 frames) |
| `nn::audio`, `nn::codec` | none: served as `audren:u`, `audout:u`, `hwopus` | played on the host's default output (windowed runs) | none |
| `movie::Decoder` | 21 (`ov_movie.c`) | VP9 decoders (type 3) on the host with libvpx: frames written into the game's NVN texture (mode 2) or NV12 buffers (mode 1); other types run the library's code | none |
| `nn::album` | 4 (`ov_services.c`) | the photo mode's pictures saved as PNG files in `<profile>/album`; `ShowAlbumFiles` returns at once | none |
| `nn::swkbd`, `nn::web` | none | | applets, not reached |
| NVN, `nvgr_*` | `nvnBootstrapLoader` and every proc (`nvn_procs.c`, `nvn_api_*.c`, `nvn_ext.c`) | null back end: no GPU, presents logged | none |

The movie decoder needs a word. The SDK movie library in subsdk0 is Android's MediaCodec over NvMM; its VP9 decoder
opens NVDEC through NvRm and aborts in `NvOsDrvOpen`, as TotK Recomp found for its movies. At its title (about frame 55)
the game builds two decoders for `MOV_Title_Outdoor.webm`, whose demuxer is UE4's WebMMedia plugin in `main`: VP9
(type 3, output format 3, mode 2) and the audio track (type 5, output format 1, mode 1). subsdk0's
`DecoderImpl::IsOutputFormatSupported` takes format 3 only in mode 2, the texture mode: the game passes its own
`NVNtexture` (1920x1080 RGBA8_SRGB) as the `Buffer`'s base with its `NVNdevice` and an `NVNsync` (`Buffer::SetNvnDev`,
`SetNvnSync`), and `CopyOutputBufferToClientTextureAndRelease` blits the frame there on the GPU and releases the
output index. `ov_movie.c` decodes with libvpx on a worker thread, converts each frame to RGBA (BT.709, limited range),
writes it into that texture with the back end's `WriteTexels` and fences the sync at the newest submit; TotK Recomp's
buffer mode (format 4, NV12) is kept. The audio decoder runs the library's own code: its `Configure` succeeds and no
service is reached in 600 frames.

The nifm hold needs one too. On 2.0.0 the game's BCAT pre-sync runnable stores its status 1
after `FRunnableThread::Create` returns, while the thread's `Run` submits a network request, polls
`IsNetworkRequestOnHold` every 10 ms and stores status 6 when the request resolves without a network. A request that
resolved at once let `Run` finish first in most runs; status 1 then overwrote the 6 and the boot sequence waited in its
`WaitPreSyncBCAT` state forever. On a console the request is an IPC round trip and stays on hold while nifm evaluates
it, so the creator always stores first. 2.0.1 no longer has that runnable; the hold stays, as a console does the same.

## Past the title, v2.0.0

With input (Milestone 5) the run goes on. `runtime/game_state.c` logs the boot sequence's state as the game changes it
(`game: boot sequence <State> at present N`): the sequence object's update (main+0x1f58780) keeps the state as a u32 at
+0xd4, an index into the game's own state names (main's rodata, "OnStart, OnFirstBoot, ..., MenuTitle, Finish"), and
is reached only through indirect calls, so its dispatch slot is pointed at a host wrapper.

`tests/input/title_a.txt` (A every 60 presents from present 310) gives, the same in every run, null and Vulkan back
ends:

| Present | What happens |
|---|---|
| 54 | `OnMenuTitle`, `MenuTitle`: the title screen, its logo intro over the title movie |
| 300 | the title takes the first press; "Press Any Button" fades in soon after (on screen by 360) |
| next A presses | the title menu (Story), the "Game progress is saved automatically" notice, Number of Players, Creature Activity Level, a loading screen |
| 617 | `OnLoadSaveData`, `LoadSaveData`, `Finish`: the title is left, the save is created (4 files) |
| 700-3850 | the intro movie (a VP9 movie of 3141 frames, on the host decoder) |
| 6000 | the opening cutscene in 3D, with Olimar's dialog waiting for A |
| 12000 | gameplay: the first level ("Find the Ship Parts"), the player in control (A every 90 presents) |

The title takes input only once its logo intro is over, and that is the game's own wait. A single A press (held four
presents) at present P opens the title menu for P = 300 and later and does nothing for P = 298 and earlier (on Vulkan
a shot 45 presents later shows the menu or not; headless, `Finish` comes one A press sooner or not): 300 was taken in all 6 runs (2 headless, 4 Vulkan), 298 in none of 4, 299 in one of 2 Vulkan
runs and neither headless run. The press does reach the game: `GetNpadState` (the full-key overload, the only one it
reads) returns it and `hid: buttons 0x1` is logged, the title just ignores it; `nn::hid`'s keyboard, mouse and touch
calls are not polled for it. The wait counts game frames, not time: with the process held to two host cores (12-22
fps for the first 120 presents) a press at 290 is still ignored, and on one core (6-13 fps) a press at 200, 14 s
after the title appeared, is too; a clock-based wait would have ended by then. From `MenuTitle` at present 54 that is
246 frames, 8.2 s at the 30 fps the game runs at here and on a console, so a console waits as long. The earlier note
of a start somewhere between presents 350 and 600 that varied between runs came from `title_a.txt`'s 60-present
spacing (its presses at 280 and 340 straddle 300) and did not reproduce with the current build.

Through 20 000 presents (`--null-gfx`, A every 90) the game neither stops nor asks for a missing service. The colour steps the `--shot` images of these scenes seemed to show were not in the picture: the
render targets read back (scene colour, tonemapped and post-processed targets, the window texture) are smooth, and
the shots were byte-identical to them. The shots were 8 MB PNGs of uncompressed deflate blocks, and image viewers that
re-encode files that large showed them with steps; `rt_write_png` (`boot.c`) now deflates them with zlib (about
2-4 MB). Eye adaptation is consistent: the exposure of the 1x1 adaptation target is 0.18 over the average luminance it
measured (1.29, 1.73 and 1.81 in the kitchen, the cutscene and the level). Some runs froze after the intro movie, more often
when it was skipped: a guest spinlock waited on a word that clang had loaded into a register once (roadmap, Milestone
5); the generator now makes every load-only loop read memory on each pass. `tests/input/level_skip.txt` skips the
intro movie and the opening cutscenes with + and reaches the level by present 4000.
What it needed
on the way: `IHardwareOpusDecoder` command 8 (the cutscene voices), RomFS reads into frozen guest memory
(`romfs.c` now thaws the buffer as `fs_host.c` does; with the Vulkan back end the first pak read after the title was
fatal), and a function-discovery fix in `recomp/gen.py` (an ADRP+ADD pair across an overwrite of the register made a
start inside a function of main, and one of its jump-table targets was unreachable: `rt_dispatch: no function at guest
pc main+0x585f500` on leaving the title).

## Audio, v2.0.0

Wwise mixes in software. A title run logged with `PLUCKOMP_TRACE=audio` settles where the mix goes: every buffer Wwise
appends to `audout:u` (`CAkSink`) holds PCM16 at 48 kHz stereo, 1024 frames, with sample peaks up to about 0.09 of
full scale. The `audren:u` renderer (32 kHz, 160-sample frames, 64 voices, 3 effects, one device sink `MainAudioOut`)
belongs to UE4's own audio mixer (`SwitchAudioMixer.cpp` in main), not to Wwise. It starts no voice on the title
screen, which earlier notes here took for all of the game; from the intro movie on it plays one voice (PCM16 stereo,
`sample_format` 2): the movie's soundtrack, stereo Vorbis in the `MOV_*.webm` files, which the SDK movie library's own
type 5 decoder turns into PCM. `audio_mixer.c` (TotK Recomp's mixer) mixes the renderer's voices into its device sink.
In a windowed run that mix plays as a float stream at the renderer's rate on the same device as `audout.c`'s streams
(`audio_sdl.c` opens one logical device, binds every stream to it and SDL mixes and resamples them), and the device's
clock paces the render thread: a frame is rendered once the device has taken the queue below max(20 ms, two device
periods). Without a device the renderer gets no mixer state and its voices are consumed silently on its own timer,
as before.

In a windowed run `audout.c` queues each buffer to an SDL3 stream on the default playback device (`audio_sdl.c`) and
gives it back once the device has taken all of it; Wwise keeps 3-4 buffers queued, 55-85 ms ahead of the device.
Buffers never go back faster than 1.002 times real time, and a device that takes nothing for 250 ms while buffers wait
hands the clock back to the host until it plays again. Driven by hand (a device paused 10 s out of every 30, and one
that drops its queue every 2 s) the game kept 99.5% and 100.1% of real time, and `title_a.txt` still reached `Finish`
at present 617. `--null-gfx` and `PLUCKOMP_AUDIO=0` open no device and give buffers back on the host clock, as before.
Pausing an audio out (`StopAudioOut`) unbinds its stream alone, so the renderer's stream plays on.

`hwopus` decodes with libopus. The cutscene voices are its packets (48 kHz stereo, a decoder per line, 48 to present
12600): with the decoder forced back to silence the cutscene's level falls from 0.078 to 0.056 RMS, and nothing before
it changes. The intro movie's sound does not come through `hwopus` (the dumps match with and without it); the
movie's audio decoder (type 5) is the library's own, and its PCM reaches the renderer, not `audout:u`. Before
`audio_mixer.c` the movie's music was missing: during the movie a dump held only Wwise's sounds, mono and gated.

Checked with `PLUCKOMP_AUDIO_DUMP` on Windows (WASAPI, 48 kHz stereo device, 480-frame period): a windowed run of
12 600 presents (the title, its menus, the intro movie, the opening cutscene with A every 90 presents, the first
level), 421 s of the device's own output, has no underrun, no stall, no run of silence inside sound and no
sample-to-sample jump that stands out from its surroundings; the samples played kept pace with the host clock
(480 256 every 10 s) and the device stayed 55-85 ms behind from start to end. Listened to: not yet.

The renderer's mix, checked with `PLUCKOMP_AUDIO_DUMP` on the same device: a windowed run of 2000 presents (A every 60
presents from 100 to 825, then every 90 from 1000) plays the intro movie from present 647. Its first nonzero frame
comes 25.5 s after the renderer opens, as the movie starts, and from there the dump is stereo (L-R difference
0.006-0.03 RMS over 2 s windows, against 0.001 or less in the Wwise-only stretch after it) and follows the renderer's
own level (0.014, 0.015, 0.019, 0.013 RMS over 5 s). Neither stream underran or stalled, the renderer's queue stayed
at 15 ms and nothing was skipped or dropped. With the renderer playing, `title_a.txt` still reaches `Finish` at present
617 and `level_skip.txt` commits slot A (commit 6) in a windowed run. Listened to: not yet.

### Wwise source volume and focus

`recomp/patches.py` hooks the linear gain store in `CAkVPLSrcCbxNode::ComputeVolumeRays`.
`runtime/audio_sdl.c` applies the percentage in `rt_wwise_gain` before Wwise distributes the source to its
connections. The behavioral context points to the sound. Parent traversal follows the first output bus override
and then that bus's ancestors. The music and NPC dialogue branches were identified from bank routing.
The default levels bypass traversal and preserve the original float bits. Changing a slider affects ongoing
sources at the next gain calculation. An existing build needs `recomp/gen.py` and a rebuild to pick up the hook.

With background running disabled, `runtime/kernel.c` parks guest threads in `kern_focus_pause` and `core_take`
at scheduler checkpoints. Window events and host I/O continue. The guest sees a consistent focused state,
so the notification loop cannot pause only the main thread during an asynchronous load.

## Saves, v2.0.0

`nn::fs` saves are host directories in the profile (`fs_host.c`). The save mount is a working copy
(`save-tx/work/`), made from the newest save at the first mount and dropped at the last unmount. The game's `Commit`
copies it to `save-tx/new/` with every file and directory flushed (a file equal to the committed one becomes a hard
link to it), renames that to `save-tx/ready-<n>/` (the commit point), then swaps it in for `save/<user>/` and moves
the replaced save to `save-backup/` (three kept). `Commit` returns at once and a thread does the copy; the next change
to the save, `Unmount`, every exit path (`--frames`, closing the window, the guest's `ExitProcess`) wait for it, and a
fatal error or crash waits up to 2 s unless it happened on that thread. At start `save_recover` drops an unfinished
copy and finishes a commit past its commit point.

What the game writes (`PLUCKOMP_TRACE=fs`): `config.sav` on the title and at `Finish`; slot A (`A/single.sav`,
`quest.sav`, `prepo.sav` and `config.sav` again) when the prologue level loads, present 1040 of `level_skip.txt` on
an empty profile, and not again while the first day runs (to present 9000). All are UE4 `SaveGame` archives
(`CarrotSaveGame_Story` and others, zlib blocks); slot A's holds `SavedNum` 1, `LevelName` `Area011_P` and the
prologue quest `Prologue_Announce_SearchTreasure` active.

Checked, each on a fresh `--profile`:

| Run | Result |
|---|---|
| `level_skip.txt` to 9000, headless | slot A committed at present 1040 (commit 6), `save-tx/` empty at exit |
| `level_skip.txt` windowed, window closed after the slot A commit | the same save on disk, `save-tx/` empty |
| `load_save.txt` on either profile, headless and windowed (4 runs) | the title takes 5 presses instead of 6 (Story continues slot A, no new-game dialogs), `Finish` at 570-571, `A/single.sav`, `quest.sav`, `prepo.sav` read at `LoadSaveData`, no intro movie; at 3600 the player is in control in the prologue level, the same view as a fresh run's at 4000 |
| `PLUCKOMP_SAVE_KILL=6:1` to `6:5` (killed while copying, or after the copy before the commit point), then `title_a.txt` | `rolled back an unfinished commit`: the previous save (`config.sav` only) loads, the title asks the new-game dialogs and reaches `Finish` at 617, slot A is not read |
| `6:6` to `6:8` (killed at the commit point, after the committed save was moved away, after the new one was moved in), then `load_save.txt` | `completed a finished commit` (6, 7) or `moved the save an interrupted commit replaced to save-backup` (8); slot A loads, `Finish` at 571 |

After every restart `save-tx/` is empty: a killed commit loses at most that commit. Nothing needed fixing for the
save to load; the change was the kill knob, commit numbers in the log, and the bounded wait in the fatal and crash
paths. Not checked: a save at the end of a day (the input scripts do not play a day), the 2 s wait of a fatal error during a
commit (no run hit one), and a kill inside a file write
(the knob stops between files; a torn file is in `save-tx/new/`, which the rollback deletes whole).
