# Pluckomp settings review

Open the game's **Options** (- or + on the title screen, or the pause menu in the field) and choose **PC Settings**.
F1 or **Start + Back** on a controller opens a small panel to resume, quit or open the same settings on the runtime's
own page, with tabs. The launcher's Settings page edits the same settings before the game starts, by tab, and can
restore a safe display, reset every setting and manage the optional DLSS download. See the
[settings reference](building.md#input) for every choice, its profile name and when it takes effect.

## What changed

The settings moved from an F1 panel into the game's own Options, as a PC Settings page made of the game's own Settings
widgets: its sections, rows, help box, button bar and dialog, with the runtime's rows and text in them; the help box
is a window beside the list, so the help covers no row. Five groups
cover 35 preferences, a page each that L and R switch between as the F1 panel's page switches tabs, and Map controls
shows its rows in the same list; the panel language, panel size and button
style rows went, since the page follows the game's language and the game's own buttons. The F1 panel keeps the
runtime's own page as well, reached from its PC Settings item, with the same rows in tabs. The profile still uses settings.ini and existing names,
and old lines for the removed rows are left alone. The default experience stays at 30 FPS with the game's texture
filtering, full volume, 10% dead zones, normal stick directions and background mute off.

| Area | What players can do | What needed attention |
| --- | --- | --- |
| Display | Choose window mode, size, game aspect, picture fit, frame limit and VSync | Game aspect widens the view. Picture fit changes how the result fills the screen. Borderless uses the desktop. 16:10 sizes, frame limit presets from 30 to 240 FPS (other caps typed into settings.ini or the launcher show as Custom) and a 15-second prompt for display changes. Display shows the monitor-based limit even when a different cap is active. |
| Graphics | Choose the upscaler and FSR sharpening, scene resolution, dynamic scaling, anisotropic filtering, brightness and saturation | The row reports an FSR 1 fallback after a temporal upscaler fails. FSR sharpness is greyed out where it does nothing, with the reason in its help line. |
| Audio | Adjust master, game, music, voice, effect and movie levels, background mute and output device | The controls preserve guest gain and device timing. |
| Controls | Remap keys and gamepad buttons, pick the controller, rumble, independent dead zones, right-stick X/Y inversion and sensitivities | Inversion affects game input, including keyboard stick bindings. Binding reset is separate from Restore defaults. A new binding of A, B, X, Y or the d-pad moves the page's own controls with it. |
| Pluckomp | Choose console mode, game text language, background behavior, gamepad focus and FPS overlay | Invalid console or language entries fall back to platform mode or US English. Background input explains its dependency. |

## Reliability

- Apply used to rewrite the file for every edit, discard pending state on failure and limit output to a fixed
  buffer. It now prepares one atomic replacement, preserves unrelated lines and comments, and keeps edits for retry.
  Environment overrides lock the corresponding controls. The file still has a limit of 128 distinct setting names.
- Saved changes to console mode and aspect could affect later render sizing during the same session.
  The game now uses startup values for every restart-only preference. Reverting a value clears its restart warning.
- Restore defaults stages a group's defaults and leaves bindings alone. Apply names how many changes wait, across every
  group, and leaving the page with changes asks Apply, Keep editing or Discard in the game's own dialog. A failed save
  says why and keeps the changes. The game keeps running behind the page, and nothing on it writes the game's save or
  the game's own settings.
- The PC Settings button exists on v2.0.0 only, where the menus' offsets are known; another version logs one line
  and keeps settings.ini and the environment variables.
- The hidden debug actions remain opt-in. Developer switches for renderer experiments and scheduler behavior stay
  outside the player menu.

## Comparison and remaining work

The comparison uses public project documentation. Features differ by game and version.

| Reference | Relevant options | Implications for Pluckomp |
| --- | --- | --- |
| [OdysseyRecomp](https://github.com/rwwo8/OdysseyRecomp/blob/main/README.md) | Launcher settings, internal resolution, sharpening, anisotropic filtering, color adjustments and mouse camera controls | Pluckomp now has independent 3D scale, filtering, color adjustment, hold-to-turn mouse controls and launcher display editing. Camera speed is limited by the game stick. |
| [Mario Kart World recomp](https://github.com/adriadam10/mkw-recomp/wiki/Settings-and-mkw.ini) | Start-screen and in-game settings, master volume, background mute, sound categories and circular stick dead zone | Master volume, mute and stick calibration are covered. Music, dialogue and effects use the game's Wwise routing. |
| [Zelda 64 Recompiled](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/dev/README.md) | In-game graphics, gameplay, audio and input settings plus a manual frame limiter | The in-game page offers presets; the launcher and settings.ini take any cap from 30 to 240, which the page shows as Custom. |

## Using the new settings

- **Display recovery.** In the launcher's Settings, Launcher tab, turn on Safe display for a conservative 720p windowed profile (turning it
  off puts the player's own display settings back), or Reset settings (after a confirmation) to put every setting back to its default.
  In game, Apply asks within 15 seconds whether to keep a window mode or size change. Keep saves all staged changes
  together. Revert, B or the timeout restores the previous display. The pending values can still be edited or discarded.
- **Mouse camera.** Turn on Mouse camera and hold the right mouse button to turn. It feeds the right stick and
  affects any game screen that reads it. A gyro camera was left out: it could only steer the same emulated stick.
- **Scene scaling.** A value of 75% renders each side of a normal 1600×900 scene at three quarters of its
  usual size. The window and HUD stay at their chosen resolution. Dynamic resolution can lower this further.
  Zero saturation gives a grayscale image. These adjustments leave the F1 panel unchanged.
- **Audio routing.** [Audio coverage](coverage.md) documents two independently controllable streams.
  Music, Voices and Effects adjust Wwise sources before mixing.
  Game mix controls the final Wwise stereo mix. Movie mix controls the separate UE audio renderer.
  Wwise effects over movies still follow Game mix. Output selection uses numbered SDL playback slots at restart.
  Auto follows the default device. Device ordering can change between connections.
- **Background loading.** Run in background defaults to on. Turning it off pauses guest threads together
  and resumes them on focus return. Background mute remains independent.
- **Page language.** The page and the PC Settings button follow the game's language: Spanish for es and es-419,
  English otherwise, with its accents in the game's font. Binding names and debug actions remain English. The page is
  laid out by the game, so it scales with the game's menus.

## Remaining limitations

- Voices covers character dialogue. Calls and vocal sounds routed with actions follow Effects. A movie's
  baked-in music, speech and effects share Movie mix.
- Frame limits above 30 FPS remain experimental. The game's frame counts keep their 30 FPS timing, but many of them have
  not been checked in play. The original rate remains the default.
- The mouse emulates a stick. There is no native game pointer, and no gyro camera.

## Verification

The [settings test](../tests/settings_test.py) uses a temporary profile and four processes. It drives the settings
model as the page does and covers read-only failure and retry, long profiles, duplicate settings, invalid startup
values, Apply across groups, Restore defaults and discard, restart behavior, the Custom frame limit, display timeout
and Keep with dummy SDL video, Map controls' capture (a key, Escape and a gamepad button cancelling, a locked input
refused), F1 opening and closing the panel, the panel's own
PC Settings page from the keyboard (tabs, a change, the leave prompt's Keep editing and Discard, F1 acting as Back),
changes the game's page holds kept while the panel opens and closes, the mouse on the panel and its page (PC
Settings, tabs, a row's arrow, a Map controls cell's capture, cancel and clear, the bar's Back and the prompt's
Discard), Spanish help and labels for every row, two virtual pads, mouse camera
input, stick calibration, Wwise source routing, gain persistence, scheduler pause and resume, and focus mute with dummy
SDL audio.

[tests/input/pc_settings.txt](../tests/input/pc_settings.txt) drives the page in the game from the title screen with
keys sent through SDL alone, switching group with Q and E, and saves a shot of each group, Map controls, the leave
prompt and the Options it returns to. Its run on Windows paged through every group and round from the last to the
first with the open group highlighted in the tab names along the top, opened each at its first row, left only the row
with the cursor looking focused when coming back to a group left on another row or on Apply, ignored E in Map controls
and came back to the Map controls row from it, and showed the L / R Tab guide in the bar; a Spanish run with the Debug
group on fit its six tab names in the section. Scrolling Graphics and Map controls down to the end and back up
kept the tab bar at the top, a row at a time, with no row under it. On Windows with an RTX 4060, input scripts opened the page from the
title screen and from the field's pause menu,
went through every group, applied a restart-only value, greyed out FSR sharpness with the bilinear upscaler, used the
leave prompt's Apply, Keep editing and Discard, got a failed save's reason with a read-only settings.ini, and opened
and closed the page 21 times in a row with the quit panel opened and closed between. In Map controls they switched
columns, captured a key, cancelled captures with Escape and with a key on a gamepad row, cleared a gamepad input,
reset all bindings and applied, and the bindings reached settings.ini. A keyboard run kept a new window size from the
display prompt; another let the prompt time out and got the previous window size back with the change still staged
and no settings.ini written. Spanish runs at 30 FPS on the title screen showed the page, Map controls and the leave
prompt in Spanish, and a 21:9 1680x720 window at 60 FPS drew the page and Map controls. A temporary log of the save's
commits showed only the commit made while the game loads in runs that changed, applied and discarded settings, so the
page writes nothing to the game's save. The F1 panel's own page was shot at every tab with `PLUCKOMP_MENU_TEST`, and
keyboard runs in the field opened it from F1, changed a value, discarded it at the leave prompt, applied a window size
and kept it from the display prompt; with the game's page open, the panel's PC Settings was greyed out and skipped.
Physical gamepads, Linux and the Steam Deck have not been tried with either page.

Earlier checks still stand: on Windows, eight simulated focus losses during a 4,000-frame windowed run resumed at the
same frame each time. A separate headless run reached frame 4,000 with three distinct Wwise gains. Headless PCM
captures confirmed silence with all categories muted, nonzero output from each category in isolation and half the
music amplitude at 50%. Windows gameplay reached frame 4000 at 1280×720 with 75% scene scale and FSR 3.1, and a run on
an RTX 4060 initialized DLSS at 80% scale. The color shader passed spirv-val. Linux, Steam Deck, physical controllers,
audible output and forced GPU fallback still need verification.
