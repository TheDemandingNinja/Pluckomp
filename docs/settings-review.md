# Pluckomp settings review

Open **F1 → Settings** or press **Start + Back** together on a controller. Launcher Settings can
save display choices before startup, restore a safe display and manage the optional DLSS download. See the [settings reference](building.md#input) for
every choice, its profile name and when it takes effect.

## What changed

The previous player menu exposed 16 preferences and a binding editor. The current five tabs cover 38 preferences.
The profile still uses settings.ini and existing names. The default experience stays at 30 FPS with the game's
texture filtering, full volume, 10% dead zones, normal stick directions and background mute off.

| Area | What players can do | What needed attention |
| --- | --- | --- |
| Game | Choose console mode, game text, panel language and scale, background behavior, gamepad focus and FPS overlay | Invalid console or language entries could stop startup. Unknown values now fall back to platform mode or US English. Background input explains its dependency. |
| Display | Choose window mode, size, game aspect, picture fit, frame limit and VSync | Game aspect widens the view. Picture fit changes how the result fills the screen. Borderless uses the desktop. Added 16:10 sizes, integer caps from 30 to 240 FPS and a timed preview. Display now previews the monitor-based limit even when a different cap is active. |
| Graphics | Adjust scene resolution, dynamic scaling, upscaler, FSR sharpening, anisotropic filtering, brightness and saturation | The old upscaler help exceeded the panel. The new row reports an FSR 1 fallback after a temporal upscaler fails. Filtering was available only through configuration. |
| Audio | Adjust music, voices, effects, master, game and movie gains, background mute and output device | Previously the host exposed an audio device switch. The new controls preserve guest gain and device timing. |
| Controls | Pick confirm layout, rumble, bindings, independent dead zones and right-stick X/Y inversion | Button style changes F1 navigation only. Inversion affects game input, including keyboard stick bindings. Binding reset is separate from tab reset. |

## Reliability

- Apply used to rewrite the file for every edit, discard pending state on failure and limit output to a fixed
  buffer. It now prepares one atomic replacement, preserves unrelated lines and comments, and keeps edits for retry.
  Environment overrides lock the corresponding controls. The file still has a limit of 128 distinct setting names.
- Saved changes to console mode and aspect could affect later render sizing during the same session.
  The game now uses startup values for every restart-only preference. Reverting a value clears its restart warning.
- Reset this tab stages defaults and leaves bindings alone. Unsaved changes are marked in the title and the exit
  button reads Discard. Closing with F1 still drops pending edits. The game keeps running behind the menu.
- The hidden debug actions remain opt-in. Developer switches for renderer experiments and scheduler behavior stay
  outside the player menu.

## Comparison and remaining work

The comparison uses public project documentation. Features differ by game and version.

| Reference | Relevant options | Implications for Pluckomp |
| --- | --- | --- |
| [OdysseyRecomp](https://github.com/rwwo8/OdysseyRecomp/blob/main/README.md) | Launcher settings, internal resolution, sharpening, anisotropic filtering, color adjustments and mouse camera controls | Pluckomp now has independent 3D scale, filtering, color adjustment, hold-to-turn mouse controls and launcher display editing. Camera speed is limited by the game stick. |
| [Mario Kart World recomp](https://github.com/adriadam10/mkw-recomp/wiki/Settings-and-mkw.ini) | Start-screen and in-game settings, master volume, background mute, sound categories and circular stick dead zone | Master volume, mute and stick calibration are covered. Music, dialogue and effects use the game's Wwise routing. |
| [Zelda 64 Recompiled](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/dev/README.md) | In-game graphics, gameplay, audio and input settings plus a manual frame limiter | The launcher and in-game frame limit both accept typed numbers. Arrows step by one FPS and confirm cycles presets. |

## Using the new settings

- **Display recovery.** In launcher Settings choose Safe display to save a conservative 720p windowed profile.
  In game, Apply previews a window mode or size change for 15 seconds. Confirm to save all staged changes together.
  Timeout restores the previous display. The pending values can still be edited or discarded.
- **Mouse camera.** Turn on Mouse camera and hold the right mouse button to turn. It feeds the right stick and
  affects any game screen that reads it. A gyro camera was left out: it could only steer the same emulated stick.
- **Scene scaling.** A value of 75% renders each side of a normal 1600×900 scene at three quarters of its
  usual size. The window and HUD stay at their chosen resolution. Dynamic resolution can lower this further.
  Zero saturation gives a grayscale image. These adjustments leave the F1 overlay unchanged.
- **Audio routing.** [Audio coverage](coverage.md) documents two independently controllable streams.
  Music, Voices and Effects adjust Wwise sources before mixing.
  Game mix controls the final Wwise stereo mix. Movie mix controls the separate UE audio renderer.
  Wwise effects over movies still follow Game mix. Output selection uses numbered SDL playback slots at restart.
  Auto follows the default device. Device ordering can change between connections.
- **Background loading.** Run in background defaults to on. Turning it off pauses guest threads together
  and resumes them on focus return. Background mute remains independent.
- **Panel accessibility.** The panel has English and Spanish labels and preference help. Some secondary messages,
  bindings and debug actions remain English. Scale changes use integer pixels and must fit the display.

## Remaining limitations

- Voices covers character dialogue. Calls and vocal sounds routed with actions follow Effects. A movie's
  baked-in music, speech and effects share Movie mix.
- Frame-counted events can still run too fast above 30 FPS. The original rate remains the default.
- The mouse emulates a stick. There is no native game pointer, and no gyro camera.

## Verification

The [settings test](../tests/settings_test.py) uses a temporary profile and three processes. It covers read-only
failure and retry, long profiles, duplicate settings, invalid startup values, multi-tab Apply, reset and discard,
restart behavior, typed frame caps, display timeout and confirmation with dummy SDL video, two virtual pads,
mouse camera input, stick calibration, Wwise source routing, gain persistence, scheduler pause and resume, and focus mute with dummy SDL audio.

On Windows, eight simulated focus losses during a 4,000-frame windowed run resumed at the same frame each
time. A separate headless run reached frame 4,000 with three distinct Wwise gains. Headless PCM captures
confirmed silence with all categories muted, nonzero output from each category in isolation and half the
music amplitude at 50%. The original Linux loading report still needs a Linux retest.

Windows gameplay reached frame 4000 at 1280×720 with 75% scene scale and FSR 3.1. The HUD aligned in the field,
the temporal pass reported 800×450 input and both opening movie sequences decoded without dropped frames.
A second run on an RTX 4060 initialized DLSS at 80% scale. A final-window capture showed a grayscale game
behind a colored Spanish panel at zero saturation. The raw --shot capture precedes the display color pass.
The color shader passed spirv-val. The Vulkan validation layer was unavailable. Linux, Steam Deck, physical
controllers, audible output and forced GPU fallback still need verification.
