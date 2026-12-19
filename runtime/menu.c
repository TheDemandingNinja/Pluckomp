// The F1 menu: a panel in the middle of the window, drawn over the game picture. Its main screen has Resume, Settings
// and Quit game; Settings is a screen of tabs (Game, Display, Graphics, Audio, Controls) whose rows change settings in
// <profile>/settings.ini through cfg_save (cfg.c). The Controls tab holds the menu's button style and Map controls,
// which opens a screen of its own (the Map controls page, TAB_MAP) binding keys and gamepad buttons to the Switch's
// buttons and stick directions (input.c bindings); its rows scroll. A changed value is only shown (in blue) until Apply
// saves every changed value and puts it in effect; Back, or closing the menu, drops values not applied. Each row says whether Apply puts it in effect at once
// or it is used at the next start. A row of the second kind whose applied value differs from the one the game started
// with shows RESTART beside its value, and the main screen says a restart is due (restart_due).
//
// With `debug_menu = 1` in settings.ini (debug_warp.c, set by hand only) an extra tab, Debug, holds action rows: they
// act at once on Enter or a click, need no Apply and save nothing. Both screens then show a DEBUG mark in their top
// right corner, so screenshots tell such a run apart.
//
// F1 opens and closes it, and on a gamepad Guide or Start and Back pressed together (pad_toggle). While it is open
// the game gets no keyboard or gamepad input: opening it lets go of every key and button the game saw held
// (input_release), and closing it reads the gamepad again, after the gamepad button that closed it is let go
// (drain_event). The game keeps running behind it.
// Main screen: Up / Down (or W / S, the keypad's 8 / 2) move, Enter or Space picks, Escape or Backspace closes.
// Settings: Up / Down move between rows, Left / Right (A / D) change the value, Enter or Space steps it forward, Q / E
// (Page Up / Page Down) switch tabs, Escape or Backspace goes back.
// Gamepad: the d-pad or the left stick moves and changes, the confirm button picks or steps, the back button goes
// back or closes, L / R switch tabs. Which face buttons those are is the Controls tab's Button style
// (PLUCKOMP_MENU_BUTTONS, menu_confirm): Nintendo, the default, confirms with the right one and backs with the bottom
// one; PlayStation / Xbox the other way round. The game's own buttons are input.c's and do not change with it.
// Mouse: hovering an item selects it; a left click picks it, or on a row steps its value (on "<" back, elsewhere
// forward); a right click on a row steps back; a click on a tab opens it.
//
// The FPS overlay (PLUCKOMP_FPS_OVERLAY, a row of the Game tab) is drawn by the same code: a small panel in the window's
// top left corner with the game's presents per second and the mean frame time, open menu or not.
//
// Threads: the window thread owns the state (menu_sdl_event); the present reads it from atomics and paints the panel
// on the CPU (menu_paint) with ui_paint.c's 5x7 font, scaled by whole pixels with the window's height. gfx_present.c
// copies it into the swapchain image after the game picture. Values are read from cfg on each paint.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "audio.h"
#include "cfg.h"
#include "debug.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "menu.h"
#include "menu_locale.h"
#include "platform/platform.h"
#include "ui_paint.h"

// ---- the main screen
enum { ITEM_RESUME, ITEM_SETTINGS, ITEM_QUIT, ITEM_COUNT };
static const char *const item_text[ITEM_COUNT] = {"RESUME", "SETTINGS", "QUIT GAME"};

// ---- the settings
typedef struct { const char *value, *name; } Choice;
// An action row (the Debug tab): no setting behind it. text gives the value column, step (may be NULL) is Left /
// Right, pick is Enter, A or a click on the value.
typedef struct {
    const char *(*text)(char *buf, size_t cap);
    void (*step)(int d);
    void (*pick)(void);
} Action;
typedef struct {
    const char *key;          // the cfg name
    const char *label;
    const Choice *choices;
    int n;
    const char *desc;         // wrapped to the panel
    int restart;              // read once: applies at the next start
    void (*apply)(void);      // window thread, after Apply saved the value: puts it in effect; NULL when read where used
    const Action *act;        // an action row: key, choices and n are unused
    int bind;                 // a Controls row: input.c's action bind - 1, its keys and gamepad inputs; else 0
} Row;

// Every supported integer cap is a valid value, including caps entered through the launcher.
#define FPS(n) {#n, #n " FPS"}
#define DECADE(d) FPS(d##0), FPS(d##1), FPS(d##2), FPS(d##3), FPS(d##4), FPS(d##5), FPS(d##6), FPS(d##7), FPS(d##8), FPS(d##9)
static const Choice fps_choices[] = {
    DECADE(3), DECADE(4), DECADE(5), DECADE(6), DECADE(7), DECADE(8), DECADE(9), DECADE(10),
    DECADE(11), DECADE(12), DECADE(13), DECADE(14), DECADE(15), DECADE(16), DECADE(17), DECADE(18),
    DECADE(19), DECADE(20), DECADE(21), DECADE(22), DECADE(23), FPS(240),
    {"display", "DISPLAY"}, {"unlimited", "UNLIMITED"},
};
#undef DECADE
#undef FPS
static const Choice mode_choices[] = {{"docked", "DOCKED"}, {"handheld", "HANDHELD"}};
// PLUCKOMP_LANG (ov_system.c ov_language): the languages Pikmin 4 has text for, read once at the start
static const Choice language_choices[] = {
    {"auto", "AUTO"}, {"en-US", "ENGLISH (US)"}, {"en-GB", "ENGLISH (UK)"}, {"ja", "JAPANESE"}, {"fr", "FRENCH"},
    {"fr-CA", "FRENCH (CANADA)"}, {"de", "GERMAN"}, {"es", "SPANISH"}, {"es-419", "SPANISH (LATIN AMERICA)"},
    {"it", "ITALIAN"}, {"nl", "DUTCH"}, {"pt-BR", "PORTUGUESE (BRAZIL)"}, {"ko", "KOREAN"},
    {"zh-Hans", "CHINESE (SIMPLIFIED)"}, {"zh-Hant", "CHINESE (TRADITIONAL)"},
};
static const Choice focus_choices[] = {{"1", "ON"}, {"0", "OFF"}};
static const Choice overlay_choices[] = {{"0", "OFF"}, {"1", "ON"}};
static const Choice resolution_choices[] = {
    {"1280x720", "1280 X 720"}, {"1280x800", "1280 X 800"}, {"1366x768", "1366 X 768"}, {"1600x900", "1600 X 900"},
    {"1920x1080", "1920 X 1080"}, {"1920x1200", "1920 X 1200"}, {"2560x1440", "2560 X 1440"}, {"2560x1600", "2560 X 1600"}, {"3200x1800", "3200 X 1800"},
    {"3840x2160", "3840 X 2160"}, {"2560x1080", "2560 X 1080"}, {"3440x1440", "3440 X 1440"},
    {"5120x1440", "5120 X 1440"},
};
// PLUCKOMP_UPSCALER and PLUCKOMP_FSR_SHARPNESS (vk_fsr.c, vk_scene.c, vk_dlss.c), read at each frame's upscale
static const Choice upscaler_choices[] = {
    {"fsr", "FSR 1"}, {"fsr3", "FSR 3.1"}, {"dlss", "DLSS"}, {"game", "BILINEAR (GAME)"},
};
static const Choice sharpness_choices[] = {
    {"0", "0 (OFF)"}, {"20", "20"}, {"40", "40"}, {"60", "60"}, {"80", "80"}, {"100", "100"},
};
static const Choice window_mode_choices[] = {
    {"windowed", "WINDOWED"}, {"borderless", "BORDERLESS"}, {"fullscreen", "FULLSCREEN"},
};
// PLUCKOMP_VK_PRESENT (gfx_present.c pick_present_mode): the swapchain's present mode
static const Choice vsync_choices[] = {{"mailbox", "FAST"}, {"fifo", "ON"}, {"immediate", "OFF"}};
// PLUCKOMP_ASPECT (gfx_present.c gfx_fit_rect), read at each present
static const Choice aspect_choices[] = {{"fit", "FIT"}, {"stretch", "STRETCH"}};
// PLUCKOMP_GAME_ASPECT (gfx_res.c rt_game_width), read when the game sets its resolution
static const Choice game_aspect_choices[] = {
    {"16:9", "16:9"}, {"21:9", "21:9"}, {"32:9", "32:9"}, {"window", "WINDOW"},
};
// PLUCKOMP_MENU_BUTTONS (menu_confirm): the face buttons this menu confirms and goes back with, read at each press.
// PlayStation and Xbox pads put their confirm button in the same place, so one choice covers both; the older value
// "xbox" still works and shows as it (row_value).
static const Choice button_style_choices[] = {
    {"nintendo", "NINTENDO"}, {"playstation", "PLAYSTATION / XBOX"},
};
// PLUCKOMP_RUMBLE (input.c input_apply_rumble): the gamepad's rumble strength in percent
static const Choice rumble_choices[] = {{"0", "OFF"}, {"50", "LOW"}, {"100", "NORMAL"}, {"150", "STRONG"}};

// The present mode is picked when the swapchain is made: the next present makes a new one.
static void apply_vsync(void) { gfx_window_mark_dirty(); }
#define N(a) (int)(sizeof a / sizeof *a)

#define PCT(n) {#n, #n "%"}
static const Choice volume_choices[] = {
    {"0", "MUTED"}, PCT(5), PCT(10), PCT(15), PCT(20), PCT(25), PCT(30), PCT(35), PCT(40), PCT(45),
    PCT(50), PCT(55), PCT(60), PCT(65), PCT(70), PCT(75), PCT(80), PCT(85), PCT(90), PCT(95), PCT(100),
};
static const Choice dead_choices[] = {
    PCT(0), PCT(5), PCT(10), PCT(15), PCT(20), PCT(25), PCT(30), PCT(35), PCT(40),
};
static const Choice menu_languages[] = {{"en", "ENGLISH"}, {"es", "ESPANOL"}};
static const Choice scene_choices[] = {PCT(50), PCT(60), PCT(67), PCT(75), PCT(80), PCT(90), PCT(100), PCT(110), PCT(120)};
static const Choice gain_choices[] = {PCT(25), PCT(50), PCT(75), PCT(100), PCT(125), PCT(150), PCT(175), PCT(200), PCT(300), PCT(400)};
static const Choice size_choices[] = {PCT(50), PCT(75), PCT(100), PCT(125), PCT(150), PCT(200)};
static const Choice color_choices[] = {PCT(50), PCT(60), PCT(70), PCT(80), PCT(90), PCT(100), PCT(110), PCT(120), PCT(130), PCT(140), PCT(150)};
static const Choice saturation_choices[] = {PCT(0), PCT(25), PCT(50), PCT(60), PCT(70), PCT(80), PCT(90), PCT(100), PCT(110), PCT(120), PCT(130), PCT(140), PCT(150)};
static const Choice device_choices[] = {{"0","AUTO"}, {"1","1"}, {"2","2"}, {"3","3"}, {"4","4"},
                                        {"5","5"}, {"6","6"}, {"7","7"}, {"8","8"}};
#undef PCT
static const Choice filter_choices[] = {{"game", "GAME"}, {"2", "2X"}, {"4", "4X"}, {"8", "8X"}, {"16", "16X"}};

static const char *reset_text(char *buf, size_t cap) { (void)buf; (void)cap; return ""; }
static void reset_tab(void);
static const Action defaults_act = {reset_text, NULL, reset_tab};
#define RESET_TAB {"", "RESET THIS TAB", NULL, 0, \
    "Restore this tab's defaults. Bindings are separate under Map controls. Apply saves changes. Back discards them.", \
    0, NULL, &defaults_act}

static const Row audio_rows[] = {
    {"PLUCKOMP_VOLUME", "MASTER VOLUME", volume_choices, N(volume_choices),
     "Adjusts all game audio on Apply. Choose Muted for silence. Your system volume stays the same.", 0, audio_apply_volume},
    {"PLUCKOMP_BACKGROUND_MUTE", "MUTE IN BACKGROUND", overlay_choices, N(overlay_choices),
     "Silence the game while another window has focus. Returning restores your chosen volume. Takes effect on Apply.",
     0, audio_apply_volume},
    {"PLUCKOMP_GAME_VOLUME", "GAME MIX", volume_choices, N(volume_choices),
     "Overall gameplay level after the Music, Voices and Effects controls. Master volume also applies.", 0, audio_apply_volume},
    {"PLUCKOMP_MUSIC_VOLUME", "MUSIC", volume_choices, N(volume_choices),
     "Music routed through the game music bus. Movie soundtracks use Movie mix.", 0, audio_apply_volume},
    {"PLUCKOMP_VOICE_VOLUME", "VOICES", volume_choices, N(volume_choices),
     "Character dialogue. Creature calls and character sounds mixed with actions follow Effects.", 0, audio_apply_volume},
    {"PLUCKOMP_EFFECTS_VOLUME", "EFFECTS", volume_choices, N(volume_choices),
     "Actions, environment, creature calls and interface sounds.", 0, audio_apply_volume},
    {"PLUCKOMP_MOVIE_VOLUME", "MOVIE MIX", volume_choices, N(volume_choices),
     "Adjusts the separate engine audio stream used for movies. Sounds played by the game over a movie keep their game mix level.", 0, audio_apply_volume},
    {"PLUCKOMP_OUTPUT_DEVICE", "OUTPUT DEVICE", device_choices, N(device_choices),
     "Auto follows your system output. Choose a numbered playback device to use on the next start. Missing devices fall back to Auto.", 1},
    RESET_TAB,
};

static const Row game_rows[] = {
    {"PLUCKOMP_OPERATION_MODE", "CONSOLE MODE", mode_choices, N(mode_choices),
     "Whether the game runs as on a docked or a handheld console. Applies at the next start.", 1},
    {"PLUCKOMP_LANG", "LANGUAGE", language_choices, N(language_choices),
     "The language of the game's text. Auto: your system's language, or English (US) when the game does not "
     "have it. Applies at the next start.", 1},
    {"PLUCKOMP_ASSUME_FOCUS", "RUN IN BACKGROUND", focus_choices, N(focus_choices),
     "On keeps the game running when you switch windows. Off pauses gameplay and loading until you return. "
     "Takes effect the next time you switch windows.", 0, input_apply_background},
    {"PLUCKOMP_BACKGROUND_INPUT", "GAMEPAD IN BACKGROUND", overlay_choices, N(overlay_choices),
     "On: the gamepad keeps controlling the game while another window has the focus, with Run in background on. "
     "The keyboard works only in the game's window. Takes effect on Apply.", 0, input_apply_background},
    {"PLUCKOMP_FPS_OVERLAY", "FPS OVERLAY", overlay_choices, N(overlay_choices),
     "Shows the game's frame rate and frame time in the top left corner, averaged over half a second. Takes "
     "effect on Apply.", 0},
    {"PLUCKOMP_MENU_LANG", "MENU LANGUAGE", menu_languages, N(menu_languages),
     "Choose the language of this panel. The game language is separate.", 0},
    {"PLUCKOMP_MENU_SCALE", "MENU SIZE", size_choices, N(size_choices),
     "Changes the F1 panel in whole pixel steps, limited by the window size. The game HUD stays unchanged.", 0},
    RESET_TAB,
};

static const Row display_rows[] = {
    {"PLUCKOMP_WINDOW_MODE", "WINDOW MODE", window_mode_choices, N(window_mode_choices),
     "Borderless: a window over the whole monitor. Fullscreen: the monitor is the game's alone, at the window "
     "size below. F11 switches too. Takes effect on Apply.", 0, wsys_apply_display},
    {"PLUCKOMP_GAME_ASPECT", "GAME ASPECT", game_aspect_choices, N(game_aspect_choices),
     "The shape the game renders at. 16:9 is the console's. 21:9 and 32:9 show more to the sides, for ultrawide "
     "monitors. Window: the window's shape. Applies at the next start.", 1},
    {"PLUCKOMP_ASPECT", "PICTURE FIT", aspect_choices, N(aspect_choices),
     "Fit: the picture keeps its shape, with black bars in a window of another shape. Stretch: it fills the "
     "window. Takes effect on Apply.", 0,
#ifdef __linux__
     gfx_res_apply   // on Linux the game resolution follows the fitted picture (gfx_res.c out_scale_of)
#endif
    },
    // The game renders at the window's size (gfx_res.c): a new size reaches it with the new swapchain
    {"PLUCKOMP_WINDOW_SIZE", "WINDOW SIZE", resolution_choices, N(resolution_choices),
     "Windowed uses this size. Fullscreen picks the nearest supported mode. Borderless uses the desktop. "
     "Takes effect on Apply.", 0, wsys_apply_display},
    {"PLUCKOMP_FPS_LIMIT", "FRAME LIMIT", fps_choices, N(fps_choices),
     "Type 30 to 240 or use arrows for 1 FPS steps. Confirm cycles presets. Display follows the monitor up to 240 FPS. "
     "Unlimited removes the cap. Above 30 FPS is experimental and can cause glitches.", 0},
    {"PLUCKOMP_VK_PRESENT", "VSYNC", vsync_choices, N(vsync_choices),
     "Fast: no tearing or waiting, extra frames dropped. On: waits for the monitor. Off: no waiting, may tear. "
     "Takes effect on Apply.", 0, apply_vsync},
    RESET_TAB,
};

static const Row graphics_rows[] = {
    {"PLUCKOMP_DYNAMIC_RES", "DYNAMIC RESOLUTION", overlay_choices, N(overlay_choices),
     "On: when the GPU cannot keep the frame limit, the 3D resolution drops, to half at most, and rises again "
     "when it can. Takes effect on Apply.", 0, gfx_res_apply},
    {"PLUCKOMP_UPSCALER", "UPSCALER", upscaler_choices, N(upscaler_choices),
     "FSR 1 sharpens. Bilinear is softer. FSR 3.1 and DLSS are experimental and may leave trails. DLSS needs an RTX "
     "GPU and NVIDIA's DLSS library. If either method fails, FSR 1 takes over.", 0},
    {"PLUCKOMP_FSR_SHARPNESS", "FSR SHARPNESS", sharpness_choices, N(sharpness_choices),
     "How much FSR sharpens the upscaled 3D scene. 0 turns its sharpening pass off. Takes effect on Apply.", 0},
    {"PLUCKOMP_ANISO", "ANISOTROPIC FILTERING", filter_choices, N(filter_choices),
     "Keeps tiled textures sharper at an angle. Higher levels can cost GPU time. Game keeps the original filtering. "
     "Applies at the next start.", 1},
    {"PLUCKOMP_SCENE_SCALE", "3D RENDER SCALE", scene_choices, N(scene_choices),
     "Experimental. Scales each side of the 3D scene relative to the game's normal resolution. Dynamic resolution uses this as its ceiling. HUD resolution stays fixed.", 0, gfx_res_apply},
    {"PLUCKOMP_BRIGHTNESS", "BRIGHTNESS", color_choices, N(color_choices),
     "Adjust the final picture before the F1 overlay. 100% keeps the original brightness.", 0},
    {"PLUCKOMP_SATURATION", "SATURATION", saturation_choices, N(saturation_choices),
     "Adjust color intensity before the F1 overlay. 100% keeps the original colors.", 0},
    RESET_TAB,
};

// ---- the Debug tab (debug_warp.c); shown only when settings.ini turns it on
static int warp_sel;   // window thread: the destination the Warp row shows
static const char *unlock_text(char *buf, size_t cap) { (void)buf; (void)cap; return debug_unlock() ? "ON" : "OFF"; }
static void unlock_step(int d) { debug_set_unlock(d > 0); }
static void unlock_pick(void) { debug_set_unlock(!debug_unlock()); }
static const char *warp_text(char *buf, size_t cap) { return debug_warp_text(warp_sel, buf, cap); }
static void warp_step(int d) {
    int n = debug_warp_count();
    if (n) warp_sel = (warp_sel + d + n) % n;
}
static void warp_pick(void) {
    if (!debug_warp_count()) return;
    debug_warp(warp_sel);
    rt_log("menu: warp to %s", debug_warp_label(warp_sel));
}
static const char *save_text(char *buf, size_t cap) { return debug_pos_text(DEBUG_POS_SAVE, buf, cap); }
static const char *return_text(char *buf, size_t cap) { return debug_pos_text(DEBUG_POS_RETURN, buf, cap); }
static const char *up_text(char *buf, size_t cap) { return debug_pos_text(DEBUG_POS_UP, buf, cap); }
static void save_pick(void) { debug_pos(DEBUG_POS_SAVE); }
static void return_pick(void) { debug_pos(DEBUG_POS_RETURN); }
static void up_pick(void) { debug_pos(DEBUG_POS_UP); }
static const Action unlock_act = {unlock_text, unlock_step, unlock_pick}, warp_act = {warp_text, warp_step, warp_pick},
                    save_act = {save_text, NULL, save_pick}, return_act = {return_text, NULL, return_pick},
                    up_act = {up_text, NULL, up_pick};

static const Row debug_rows[] = {
    {"", "UNLOCK AREAS", NULL, 0,
     "On: every area's first base camp counts as found in the loaded save, so the area select offers it. A save the "
     "game writes while on keeps that; Off puts back what it changed.", 0, NULL, &unlock_act},
    {"", "WARP", NULL, 0,
     "Left / Right pick a map, Enter goes there by the game's own level move, as through a cave entrance. Where the "
     "level has no entrance (the prologue) Unreal's OpenLevel, which may lead elsewhere.", 0, NULL, &warp_act},
    {"", "SAVE POSITION", NULL, 0, "Enter keeps the player's position and facing.", 0, NULL, &save_act},
    {"", "RETURN TO SAVED", NULL, 0, "Enter puts the player back at the saved position.", 0, NULL, &return_act},
    {"", "MOVE UP", NULL, 0, "Enter lifts the player 3 m, out of a wall or floor they are stuck in.", 0, NULL, &up_act},
};

// ---- the Map controls page (input.c bindings), opened from the Controls tab: a row per Switch button and stick
// direction with its keys and gamepad inputs side by side, the cell picked by Left / Right (g_col). Enter, A or a click on a cell waits for the next key
// or gamepad button or trigger (capture_event), which becomes that cell's binding, moved off any other row of the
// column that had it. Delete, the gamepad's top face button or a right click clears a cell. Changes wait for Apply.
static const char *open_text(char *buf, size_t cap) { (void)buf; (void)cap; return "OPEN"; }
static void bind_reset(void);
static void map_open(void);
static const Action reset_act = {reset_text, NULL, bind_reset}, map_act = {open_text, NULL, map_open};
#define B(i) {"", NULL, NULL, 0, NULL, 0, NULL, NULL, (i) + 1}
static const Row map_rows[] = {
    B(0), B(1), B(2), B(3), B(4), B(5), B(6), B(7), B(8), B(9), B(10), B(11),
    B(12), B(13), B(14), B(15), B(16), B(17), B(18), B(19), B(20), B(21), B(22), B(23),
    {"", "RESET ALL BINDINGS", NULL, 0,
     "Restore all keyboard and gamepad bindings. Apply saves them. Stick settings and rumble stay as they are.",
     0, NULL, &reset_act},
};
#undef B
_Static_assert(N(map_rows) == INPUT_ACTIONS + 1, "the Map controls page needs a row per input.c action");

#define MAP_ROW 2   // the Controls tab's Map controls row, which Back on the page returns to
static const Row control_rows[] = {
    {"PLUCKOMP_MENU_BUTTONS", "BUTTON STYLE", button_style_choices, N(button_style_choices),
     "Nintendo: right confirms, bottom goes back. PlayStation / Xbox: bottom confirms, right goes back. This menu "
     "only. Takes effect on Apply.", 0},
    {"PLUCKOMP_RUMBLE", "RUMBLE", rumble_choices, N(rumble_choices),
     "How strongly the gamepad rumbles when the game vibrates the controller. Off: never. Takes effect on Apply.", 0,
     input_apply_rumble},
    {"", "MAP CONTROLS", NULL, 0,
     "Choose a Switch button or stick direction, then assign your own keys or gamepad buttons.",
     0, NULL, &map_act},
    {"PLUCKOMP_LEFT_DEADZONE", "LEFT STICK DEAD ZONE", dead_choices, N(dead_choices),
     "Raise this if your character moves when you release the stick. Lower values respond to smaller movements. "
     "Applies to gameplay on Apply.", 0, input_apply_sticks},
    {"PLUCKOMP_RIGHT_DEADZONE", "RIGHT STICK DEAD ZONE", dead_choices, N(dead_choices),
     "Raise this if the camera drifts when you release the stick. Applies to gameplay on Apply.", 0, input_apply_sticks},
    {"PLUCKOMP_INVERT_RIGHT_X", "INVERT RIGHT STICK X", overlay_choices, N(overlay_choices),
     "Reverse left and right for the right stick and its keyboard bindings in game, including menus. Takes effect on Apply.",
     0, input_apply_sticks},
    {"PLUCKOMP_INVERT_RIGHT_Y", "INVERT RIGHT STICK Y", overlay_choices, N(overlay_choices),
     "Reverse up and down for the right stick and its keyboard bindings in game, including menus. Takes effect on Apply.",
     0, input_apply_sticks},
    {"PLUCKOMP_CONTROLLER", "CONTROLLER", device_choices, N(device_choices),
     "Auto keeps the current gamepad. Choose a connected slot to switch. A missing slot falls back to an available pad.", 0, input_select_controller},
    {"PLUCKOMP_STICK_SENSITIVITY", "RIGHT STICK SPEED", gain_choices, N(gain_choices),
     "Scales the physical right stick after its dead zone. Higher settings reach full turning speed sooner.", 0, input_apply_camera},
    {"PLUCKOMP_MOUSE_CAMERA", "MOUSE CAMERA", overlay_choices, N(overlay_choices),
     "Hold the right mouse button and move to steer the right stick. Release to return the pointer. The game limits turn speed.", 0, input_apply_camera},
    {"PLUCKOMP_MOUSE_SENSITIVITY", "MOUSE SENSITIVITY", gain_choices, N(gain_choices),
     "Adjust how much mouse movement is needed to turn while holding the right mouse button.", 0, input_apply_camera},
    RESET_TAB,
};

// The pages of the settings screen. The tab bar shows the first TAB_COUNT; Debug only when turned on, and Map
// controls, the last, never: it is opened from the Controls tab's row and has the screen to itself.
typedef struct { const char *name; const Row *rows; int n; int controls; } Tab;
static const Tab tabs[] = {
    {"GAME", game_rows, N(game_rows)}, {"DISPLAY", display_rows, N(display_rows)},
    {"GRAPHICS", graphics_rows, N(graphics_rows)}, {"AUDIO", audio_rows, N(audio_rows)},
    {"CONTROLS", control_rows, N(control_rows)}, {"DEBUG", debug_rows, N(debug_rows)},
    {"MAP CONTROLS", map_rows, N(map_rows), 1},
};
#define TAB_MAX N(tabs)
#define TAB_CONTROLS 4
#define TAB_MAP (TAB_MAX - 1)
#define TAB_COUNT tab_count()
static int tab_count(void) { return TAB_MAX - 1 - !debug_menu_on(); }   // Debug, the last of the bar, when turned on
#define ROWS_MAX 10                     // the rows the panel shows; a tab with more scrolls (g_scroll)
#define ROWS_ALLOC 32                   // the most rows a tab has
_Static_assert(N(game_rows) <= ROWS_MAX && N(display_rows) <= ROWS_MAX && N(debug_rows) <= ROWS_MAX &&
               N(graphics_rows) <= ROWS_MAX && N(audio_rows) <= ROWS_MAX &&
               N(control_rows) <= ROWS_ALLOC && N(map_rows) <= ROWS_ALLOC, "a tab has more rows than ROWS_MAX");

// ---- state, written on the window thread
enum { SCREEN_MAIN, SCREEN_SETTINGS };
// g_row: a row of the tab, then the tab's row count for Apply and one more for Back. g_scroll: the tab's first row
// shown; g_tab TAB_MAP is the Map controls page. g_col: that page's column, BIND_KEY or BIND_PAD. g_capture: 1 while
// a cell of it waits for its new key or button.
static volatile int32_t g_open, g_screen, g_sel, g_tab, g_row, g_scroll, g_col, g_capture;
// The values changed and not applied: the choice's index plus one, 0 for none.
static volatile int32_t g_pending[TAB_MAX][ROWS_ALLOC];
// The Map controls page's bindings changed and not applied: the packed binding (input.h) | BIND_PENDING, 0 for none.
#define BIND_PENDING (1 << 30)
static volatile int32_t g_bind[INPUT_ACTIONS][2];
static int stick_dir, stick_x;   // window thread: the left stick's last step on each axis (-1, 0, 1), one per push

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }

static volatile int32_t save_failed, locked_binding;

static void discard(void) {
    st(&save_failed, 0);
    st(&locked_binding, 0);
    int n = 0;
    st(&g_capture, 0);
    for (int t = 0; t < TAB_COUNT; t++)
        for (int r = 0; r < tabs[t].n; r++) n += __atomic_exchange_n(&g_pending[t][r], 0, __ATOMIC_RELAXED) != 0;
    for (int a = 0; a < INPUT_ACTIONS; a++)
        for (int d = 0; d < 2; d++) n += __atomic_exchange_n(&g_bind[a][d], 0, __ATOMIC_RELAXED) != 0;
    if (n) rt_log("menu: %d changed setting%s not applied, dropped", n, n == 1 ? "" : "s");
}

// A restart is due for the row: it is read at the start and the value applied since differs from the one in use.
static int restart_due(int tab, int row) {
    const Row *r = &tabs[tab].rows[row];
    return r->restart && strcmp(cfg_start_value(r->key), cfg_value(r->key));
}

static int any_restart_due(void) {
    for (int t = 0; t < TAB_COUNT; t++)
        for (int r = 0; r < tabs[t].n; r++)
            if (restart_due(t, r)) return 1;
    return 0;
}

static int any_pending(void) {
    for (int t = 0; t < TAB_COUNT; t++)
        for (int r = 0; r < tabs[t].n; r++)
            if (ld(&g_pending[t][r])) return 1;
    for (int a = 0; a < INPUT_ACTIONS; a++)
        if (ld(&g_bind[a][0]) || ld(&g_bind[a][1])) return 1;
    return 0;
}

// ---- the bindings the Map controls page shows: changed and not applied, else the ones in use
static int32_t shown_bind(int a, int dev) {
    int32_t p = ld(&g_bind[a][dev]);
    return p ? p & ~BIND_PENDING : input_bind_get(a, dev);
}

// Shows packed as action a's binding on dev, to apply; the binding in use leaves nothing to apply.
static void set_bind(int a, int dev, int32_t packed) {
    if (cfg_from_env(input_bind_cfg(a, dev))) return;
    st(&g_bind[a][dev], packed == input_bind_get(a, dev) ? 0 : packed | BIND_PENDING);
}

// The column a Map controls row has its cursor in: the keyboard's on a stick direction, which has no gamepad column.
static int bind_col(int a) { return input_action_has_pad(a) ? ld(&g_col) : BIND_KEY; }

// code becomes action a's only input on dev and leaves every other action's binding on dev.
static void bind_capture(int a, int dev, int code) {
    st(&g_capture, 0);
    st(&locked_binding, 0);
    // Check all locked cells before taking this input away from any other action.
    for (int b = 0; b < INPUT_ACTIONS; b++) {
        if (dev == BIND_PAD && !input_action_has_pad(b)) continue;
        if (!cfg_from_env(input_bind_cfg(b, dev))) continue;
        for (int k = 0; k < BIND_MAX; k++) {
            if (bind_code(shown_bind(b, dev), k) != code) continue;
            st(&locked_binding, 1 + a * 2 + dev);
            return;
        }
    }
    for (int b = 0; b < INPUT_ACTIONS; b++) {
        if (b == a || (dev == BIND_PAD && !input_action_has_pad(b))) continue;
        int32_t old = shown_bind(b, dev), keep = 0;
        int n = 0, moved = 0;
        for (int k = 0; k < BIND_MAX; k++) {
            int c = bind_code(old, k);
            if (c == code) moved = 1;
            else if (c >= 0) keep |= (int32_t)(c + 1) << (10 * n++);
        }
        if (moved) set_bind(b, dev, keep);
    }
    set_bind(a, dev, bind_pack1(code));
    rt_log("menu: %s %s bound to code %d, to apply", input_action_label(a), dev == BIND_KEY ? "key" : "gamepad", code);
}

static void bind_reset(void) {
    st(&locked_binding, 0);
    for (int a = 0; a < INPUT_ACTIONS; a++)
        for (int d = BIND_KEY; d <= BIND_PAD; d++)
            if (d == BIND_KEY || input_action_has_pad(a)) set_bind(a, d, input_bind_default(a, d));
}

// The Map controls row under the cursor: its action, -1 elsewhere.
static int cur_action(void) {
    if (ld(&g_screen) != SCREEN_SETTINGS) return -1;
    const Tab *t = &tabs[ld(&g_tab)];
    int r = ld(&g_row);
    return r < t->n && t->rows[r].bind ? t->rows[r].bind - 1 : -1;
}

static void bind_clear(void) {
    int a = cur_action();
    st(&locked_binding, 0);
    if (a >= 0) set_bind(a, bind_col(a), 0);
}

// ---- scrolling: the rows a tab shows and where
static int rows_vis(int tab) { return tabs[tab].controls ? ROWS_MAX - 1 : ROWS_MAX; }   // Map controls: a header row
static int rows_top(int tab) { return tabs[tab].controls ? 1 : 0; }   // in rows, under the header

// Selects row r of the current tab and scrolls it into view.
static void set_row(int r) {
    int tab = ld(&g_tab), vis = rows_vis(tab), sc = ld(&g_scroll), n = tabs[tab].n;
    st(&g_row, r);
    if (r >= n) r = n - 1;   // Apply and Back: the last rows stay in view
    if (r < sc) sc = r;
    if (r >= sc + vis) sc = r - vis + 1;
    if (sc > n - vis) sc = n - vis;
    st(&g_scroll, sc < 0 ? 0 : sc);
}

static void scroll_by(int d) {
    int tab = ld(&g_tab), sc = ld(&g_scroll) + d, max = tabs[tab].n - rows_vis(tab);
    st(&g_scroll, sc > max ? (max < 0 ? 0 : max) : sc < 0 ? 0 : sc);
}

// The gamepad button being handled (button), -1 outside it; and the one that closed the menu, eaten until it is let go
// (drain_event). Closing reads the gamepad again (input_release), and B pressed to back out or A on Resume would reach
// the game newly held; the reading waits for that button's release instead, as osk.c finish does for its panel.
// Window thread.
static int via_button = -1, drain_button = -1;

static void set_open(int on) {
    if (on == ld(&g_open)) return;
    discard();
    st(&g_tab, 0);
    st(&g_sel, ITEM_RESUME);
    st(&g_screen, SCREEN_MAIN);
    st(&g_open, on);
    stick_dir = stick_x = 0;
    drain_button = on ? -1 : via_button;
    if (drain_button < 0) input_release(!on);
    rt_log("menu: %s", on ? "opened" : "closed");
}

// 1 when the event was the closing button's and goes no further. Its release, or the gamepad going, ends the drain.
static int drain_event(const SDL_Event *e) {
    if (drain_button < 0) return 0;
    int ours = (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e->type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
               e->gbutton.button == drain_button;
    if ((ours && e->type == SDL_EVENT_GAMEPAD_BUTTON_UP) || e->type == SDL_EVENT_GAMEPAD_REMOVED) {
        drain_button = -1;
        input_release(1);
    }
    return ours;
}

// ---- the values
// "" for an unset key without a default. The window mode shows the mode in use when unset (gfx_cfg_window_mode reads
// the older PLUCKOMP_FULLSCREEN then).
static const char *row_value(const Row *r) {
    if (r->choices == window_mode_choices) return gfx_window_mode_name(gfx_cfg_window_mode());
    // The Button style once had a separate "xbox" value; it confirms as "playstation" does (menu_confirm_south)
    if (r->choices == button_style_choices && !strcmp(cfg_value(r->key), "xbox")) return "playstation";
    return cfg_value(r->key);
}

static int row_index(const Row *r) {
    const char *v = row_value(r);
    for (int i = 0; i < r->n; i++)
        if (!strcmp(r->choices[i].value, v)) return i;
    return -1;   // a value set by hand that the row does not list
}

// The choice a row shows: the value changed and not applied, else the one in use.
static int shown_index(int tab, int row) {
    int p = ld(&g_pending[tab][row]);
    return p ? p - 1 : row_index(&tabs[tab].rows[row]);
}

// The value a setting's row shows: changed and not applied, else the one in use.
static const char *shown_value(const char *key) {
    for (int t = 0; t < TAB_COUNT; t++)
        for (int k = 0; k < tabs[t].n; k++) {
            const Row *r = &tabs[t].rows[k];
            if (strcmp(r->key, key)) continue;
            int i = shown_index(t, k);
            return i >= 0 ? r->choices[i].value : row_value(r);
        }
    return cfg_value(key);
}

// The text a row shows for choice i (-1: the value in use, which the row does not list).
static const char *row_text(const Row *r, int i, char *buf, size_t cap) {
    if (i < 0) {
        snprintf(buf, cap, "%.31s", row_value(r));
        for (char *p = buf; *p; p++)
            if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
        return buf;
    }
    if (r->choices == device_choices && i > 0) {
        int n = 0;
        const char *name = NULL;
        if (r->apply == input_select_controller) {
            SDL_JoystickID *ids = SDL_GetGamepads(&n);
            if (ids && i <= n) name = SDL_GetGamepadNameForID(ids[i - 1]);
            SDL_free(ids);
        } else {
            SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n);
            if (ids && i <= n) name = SDL_GetAudioDeviceName(ids[i - 1]);
            SDL_free(ids);
        }
        snprintf(buf, cap, "%d %.20s", i, name ? name : "(UNAVAILABLE)");
        return buf;
    }
    if (r->choices == upscaler_choices && !strcmp(r->choices[i].value, cfg_value(r->key)) && gfx_upscaler_failed()) {
        snprintf(buf, cap, "%s (USING FSR 1)", r->choices[i].name);
        return buf;
    }
    // VSync applied but the driver offers another mode: the one the swapchain got (pick_present_mode falls back to fifo)
    if (r->choices == vsync_choices && !strcmp(r->choices[i].value, cfg_value(r->key))) {
        const char *got = gfx_window_present_mode();
#ifdef __linux__
        // Fast on a surface without mailbox (NVIDIA under X11): FIFO_LATEST_READY, the Linux fallback, does the same
        if (!strcmp(got, "fifo_latest_ready")) {
            snprintf(buf, cap, "%s (LATEST READY)", r->choices[i].name);
            return buf;
        }
#endif
        if (*got && strcmp(got, r->choices[i].value)) {
            for (int k = 0; k < r->n; k++)
                if (!strcmp(r->choices[k].value, got)) {
                    snprintf(buf, cap, "%s (GOT %s)", r->choices[i].name, r->choices[k].name);
                    return buf;
                }
        }
    }
    // Dynamic resolution on and applied: the 3D render scale it uses now
    if (r->choices == overlay_choices && !strcmp(r->key, "PLUCKOMP_DYNAMIC_RES") && !strcmp(r->choices[i].value, "1") &&
        cfg_bool("PLUCKOMP_DYNAMIC_RES")) {
        snprintf(buf, cap, "ON, NOW %.0f%%", gfx_res_scene_scale() * 100);   // of the game's own 3D size
        return buf;
    }
    if (r->choices == fps_choices && !strcmp(r->choices[i].value, "display")) {
        snprintf(buf, cap, "DISPLAY (%d FPS)", frame_display_limit());
        return buf;
    }
    return r->choices[i].name;
}

// Why a row has no effect with the values the menu shows (changes not yet applied included), NULL when it has one.
// Such a row is drawn dimmed and its value does not step: FSR sharpness with the bilinear upscaler or DLSS.
static const char *row_unused(const Row *r) {
    if (cfg_from_env(r->key)) return "Controlled by the environment.";
    if (!strcmp(r->key, "PLUCKOMP_WINDOW_SIZE") && !strcmp(shown_value("PLUCKOMP_WINDOW_MODE"), "borderless"))
        return "Borderless fills your monitor. Choose Windowed or Fullscreen to set a size.";
    if (!strcmp(r->key, "PLUCKOMP_BACKGROUND_INPUT") && !strcmp(shown_value("PLUCKOMP_ASSUME_FOCUS"), "0"))
        return "Turn on Run in background to control the game while another window has focus.";
    if (!strcmp(r->key, "PLUCKOMP_SCENE_SCALE") && cfg_from_env("PLUCKOMP_RENDER_SCALE"))
        return "The PLUCKOMP_RENDER_SCALE test override controls the scene.";
    if (!strcmp(r->key, "PLUCKOMP_MOUSE_SENSITIVITY") && !strcmp(shown_value("PLUCKOMP_MOUSE_CAMERA"), "0"))
        return "Enable Mouse camera first.";
    if ((r->apply == audio_apply_volume || !strcmp(r->key, "PLUCKOMP_OUTPUT_DEVICE")) && !cfg_bool("PLUCKOMP_AUDIO"))
        return "Audio output is disabled. Remove PLUCKOMP_AUDIO=0 from your environment or profile and restart.";
    if (strcmp(r->key, "PLUCKOMP_FSR_SHARPNESS")) return NULL;
    const char *u = shown_value("PLUCKOMP_UPSCALER");
    if (!strcmp(u, cfg_value("PLUCKOMP_UPSCALER")) && gfx_upscaler_failed()) return NULL;
    return !strcmp(u, "game") ? "Not used: the upscaler is bilinear."
           : !strcmp(u, "dlss") ? "Not used: DLSS does not sharpen." : NULL;
}

// Steps the row's shown value by d, stopping at the ends; wrap: Enter and A go round to the first value after the
// last. The new value waits for Apply; stepping back to the value in use leaves nothing to apply.
static void step(int tab, int row, int d, int wrap) {
    const Row *r = &tabs[tab].rows[row];
    int i = shown_index(tab, row), j = i < 0 ? 0 : i + d;
    // A hand-edited percentage between two ticks steps to the nearest tick in the requested direction.
    if (i < 0 && (r->choices == volume_choices || r->choices == dead_choices || r->choices == sharpness_choices ||
                  r->choices == scene_choices || r->choices == gain_choices || r->choices == size_choices ||
                  r->choices == saturation_choices || r->choices == color_choices)) {
        int value = cfg_int(r->key);
        while (j < r->n && atoi(r->choices[j].value) < value) j++;
        if (d < 0 && j > 0) j--;
        if (j == r->n) j--;
    }
    if (r->choices == fps_choices && wrap && i >= 0 && i < 210) {
        // Confirm cycles the presets. Left and right still reach every integer cap.
        const int presets[] = {40, 45, 60, 75, 90, 120, 144, 165, 200, 240};
        for (int k = 0; k < N(presets); k++)
            if (presets[k] > i + 30) { j = presets[k] - 30; break; }
    }
    if (wrap) j = (j + r->n) % r->n;
    else if (j < 0 || j >= r->n) return;
    if (j == i) return;
    st(&g_pending[tab][row], j == row_index(r) ? 0 : j + 1);
}

// Stage only ordinary rows. Defaults follow the host, including the Deck's legacy borderless default.
static void reset_tab(void) {
    int tab = ld(&g_tab);
    for (int k = 0; k < tabs[tab].n; k++) {
        const Row *r = &tabs[tab].rows[k];
        if (!r->choices || cfg_from_env(r->key)) continue;
        const char *v = cfg_default(r->key);
        if (r->choices == window_mode_choices)
            v = !strcmp(cfg_default("PLUCKOMP_FULLSCREEN"), "1") ? "borderless" : "windowed";
        for (int i = 0; i < r->n; i++)
            if (!strcmp(v, r->choices[i].value)) st(&g_pending[tab][k], i == row_index(r) ? 0 : i + 1);
    }
}

// Saves every changed value, then runs each distinct apply hook once (the window mode and the resolution share one).
static void commit_all(void) {
    void (*hooks[TAB_MAX * ROWS_ALLOC])(void);
    CfgEdit edits[TAB_MAX * ROWS_ALLOC + INPUT_ACTIONS * 2];
    char bindings[INPUT_ACTIONS * 2][128];
    int nh = 0, n = 0, nb = 0;
    for (int t = 0; t < TAB_COUNT; t++)
        for (int k = 0; k < tabs[t].n; k++) {
            int p = ld(&g_pending[t][k]);
            if (!p) continue;
            const Row *r = &tabs[t].rows[k];
            edits[n++] = (CfgEdit){r->key, r->choices[p - 1].value};
            int seen = 0;
            for (int h = 0; h < nh; h++) seen |= hooks[h] == r->apply;
            if (r->apply && !seen) hooks[nh++] = r->apply;
        }
    for (int a = 0; a < INPUT_ACTIONS; a++)
        for (int d = BIND_KEY; d <= BIND_PAD; d++) {
            int32_t p = ld(&g_bind[a][d]);
            if (!p) continue;
            input_bind_value(a, d, p & ~BIND_PENDING, bindings[nb], sizeof bindings[0]);
            edits[n++] = (CfgEdit){input_bind_cfg(a, d), bindings[nb++]};
        }
    if (!cfg_save(edits, n)) {
        st(&save_failed, 1);
        return;
    }
    st(&save_failed, 0);
    for (int t = 0; t < TAB_COUNT; t++)
        for (int k = 0; k < tabs[t].n; k++) st(&g_pending[t][k], 0);
    for (int a = 0; a < INPUT_ACTIONS; a++)
        for (int d = BIND_KEY; d <= BIND_PAD; d++) st(&g_bind[a][d], 0);
    if (n) rt_log("menu: applied %d setting%s", n, n == 1 ? "" : "s");
    for (int h = 0; h < nh; h++)
        if (hooks[h] != wsys_apply_display) hooks[h]();   // display edits were already previewed
    if (nb) input_apply_bindings();
    if (ld(&g_open)) input_release(0);
}

// The timer runs on the window thread, even if a bad fullscreen mode stops presentation.
static uint64_t preview_until;
int menu_is_open(void) { return ld(&g_open); }
int menu_previewing(void) { return __atomic_load_n(&preview_until, __ATOMIC_ACQUIRE) != 0; }

static void apply_all(void) {
    for (int t = 0; t < TAB_COUNT; t++)
        for (int i = 0; i < tabs[t].n; i++)
            if (tabs[t].rows[i].apply == wsys_apply_display && ld(&g_pending[t][i])) {
                if (wsys_preview_display(shown_value("PLUCKOMP_WINDOW_MODE"), shown_value("PLUCKOMP_WINDOW_SIZE"))) {
                    __atomic_store_n(&preview_until, plat_now_ns() + 15000000000ull, __ATOMIC_RELEASE);
                } else {
                    st(&save_failed, 2);
                    wsys_apply_display();
                }
                return;
            }
    commit_all();
}

static void preview_finish(int keep) {
    __atomic_store_n(&preview_until, 0, __ATOMIC_RELEASE);
    if (keep) commit_all();
    if (!keep || ld(&save_failed)) wsys_apply_display();
}

void menu_check_display(void) {
    uint64_t until = __atomic_load_n(&preview_until, __ATOMIC_ACQUIRE);
    if (until && plat_now_ns() >= until) preview_finish(0);
}

// ---- the button style
// 1 when the menu's confirm button is the bottom one (PlayStation / Xbox), 0 for the right one (Nintendo, the default).
// The value applied, read at each press.
static int menu_confirm_south(void) { return strcmp(cfg_value("PLUCKOMP_MENU_BUTTONS"), "nintendo") != 0 &&
                                             *cfg_value("PLUCKOMP_MENU_BUTTONS"); }
static int menu_confirm(void) { return menu_confirm_south() ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST; }
static int menu_cancel(void) { return menu_confirm_south() ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH; }

// ---- moving
static void move(int d) {
    if (ld(&g_screen) == SCREEN_MAIN) {
        st(&g_sel, (ld(&g_sel) + d + ITEM_COUNT) % ITEM_COUNT);
    } else {
        int n = tabs[ld(&g_tab)].n + 2;   // the rows, Apply and Back
        set_row((ld(&g_row) + d + n) % n);
    }
}

static void switch_tab(int d) {
    if (ld(&g_screen) != SCREEN_SETTINGS || ld(&g_tab) == TAB_MAP) return;
    st(&g_tab, (ld(&g_tab) + d + TAB_COUNT) % TAB_COUNT);
    st(&g_scroll, 0);
    st(&g_col, BIND_KEY);
    set_row(0);
}

// The Controls tab's Map controls row: the page of bindings, at its first row. Changes on either wait for Apply.
static void map_open(void) {
    st(&g_tab, TAB_MAP);
    st(&g_scroll, 0);
    st(&g_col, BIND_KEY);
    set_row(0);
}

static void back(void) {
    if (ld(&g_screen) == SCREEN_SETTINGS && ld(&g_tab) == TAB_MAP) {   // back to the Controls tab, changes kept
        st(&g_tab, TAB_CONTROLS);
        st(&g_scroll, 0);
        set_row(MAP_ROW);
    } else if (ld(&g_screen) == SCREEN_SETTINGS) {
        discard();
        st(&g_screen, SCREEN_MAIN);
        st(&g_sel, ITEM_SETTINGS);
    } else {
        set_open(0);
    }
}

// Left / right on the settings screen: d -1 or 1. On Apply and Back, which sit side by side, it moves between them.
static void change(int d, int wrap) {
    if (ld(&g_screen) != SCREEN_SETTINGS) return;
    int tab = ld(&g_tab), r = ld(&g_row), n = tabs[tab].n, b = cur_action();
    const Action *a = r < n ? tabs[tab].rows[r].act : NULL;
    if (b >= 0) {
        if (wrap && !cfg_from_env(input_bind_cfg(b, bind_col(b)))) st(&g_capture, 1);
        else if (!wrap && input_action_has_pad(b)) st(&g_col, d < 0 ? BIND_KEY : BIND_PAD);
    } else if (a) {
        if (wrap) a->pick();
        else if (a->step) a->step(d);
    } else if (r < n) {
        if (!row_unused(&tabs[tab].rows[r])) step(tab, r, d, wrap);
    }
    else if (!wrap) st(&g_row, d < 0 ? n : n + 1);
}

static void pick(void) {
    if (ld(&g_screen) == SCREEN_SETTINGS) {
        int r = ld(&g_row), n = tabs[ld(&g_tab)].n;
        if (r == n) apply_all();
        else if (r > n) back();
        else change(1, 1);
        return;
    }
    switch (ld(&g_sel)) {
    case ITEM_RESUME: set_open(0); break;
    case ITEM_SETTINGS:
        st(&g_screen, SCREEN_SETTINGS);
        st(&g_scroll, 0);
        set_row(0);
        break;
    case ITEM_QUIT:
        rt_log("menu: quit game");
        gfx_window_closed();   // as closing the window: saves still being written finish first
        break;
    }
}

// The frame limit accepts a typed number as well as arrows and presets. One or two digits below
// the minimum leave the pending value alone while the player types the rest.
static void key(SDL_Scancode s) {
    static uint64_t last_digit;
    static int number;
    int t = ld(&g_tab), r = ld(&g_row);
    if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_0 && ld(&g_screen) == SCREEN_SETTINGS &&
        r < tabs[t].n && tabs[t].rows[r].choices == fps_choices && !row_unused(&tabs[t].rows[r])) {
        uint64_t now = plat_now_ns();
        if (now - last_digit > 1500000000ull || number >= 100) number = 0;
        last_digit = now;
        number = number * 10 + (s == SDL_SCANCODE_0 ? 0 : s - SDL_SCANCODE_1 + 1);
        if (number >= 30 && number <= 240) {
            int i = number - 30;
            st(&g_pending[t][r], i == row_index(&tabs[t].rows[r]) ? 0 : i + 1);
        }
        return;
    }
    last_digit = 0;
    number = 0;
    switch (s) {
    case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: case SDL_SCANCODE_W: move(-1); break;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: case SDL_SCANCODE_S: move(1); break;
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_KP_4: case SDL_SCANCODE_A: change(-1, 0); break;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_KP_6: case SDL_SCANCODE_D: change(1, 0); break;
    case SDL_SCANCODE_Q: case SDL_SCANCODE_PAGEUP: switch_tab(-1); break;
    case SDL_SCANCODE_E: case SDL_SCANCODE_PAGEDOWN: switch_tab(1); break;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: pick(); break;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: back(); break;
    case SDL_SCANCODE_DELETE: bind_clear(); break;
    default: break;
    }
}

static void button(int b) {
    via_button = b;
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: move(-1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move(1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: change(-1, 0); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: change(1, 0); break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: switch_tab(-1); break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: switch_tab(1); break;
    case SDL_GAMEPAD_BUTTON_NORTH: bind_clear(); break;
    default:
        if (b == menu_confirm()) pick();
        else if (b == menu_cancel()) back();
        break;
    }
    via_button = -1;
}

// One step per push of the stick past half way; it has to come back near the middle before the next.
static void stick(int *last, int value, void (*fn)(int)) {
    int d = value > 16384 ? 1 : value < -16384 ? -1 : 0;
    if (d && d != *last) fn(d);
    if (d || (value > -8192 && value < 8192)) *last = d;
}
static void change_stick(int d) { change(d, 0); }

// ---- the gamepad's F1: Guide, or Start and Back together (+ and - in input.c's map), the second pressed while the
// first is held. Steam Deck and other hosts keep Guide for themselves, hence the pair. Once the pair has acted, Start
// and Back do nothing more until both are up; a close waits for that too, since closing reads the gamepad again
// (set_open, input_release) and the game would see + or - newly pressed. Opening cannot hide the first of the two from
// the game: it went to the game before the second came.
enum { COMBO_IDLE, COMBO_OPENED, COMBO_CLOSE };
static int combo;   // window thread

static int pad_held(SDL_JoystickID which, SDL_GamepadButton b) {
    SDL_Gamepad *g = SDL_GetGamepadFromID(which);
    return g && SDL_GetGamepadButton(g, b);
}

static void combo_done(void) {
    if (combo == COMBO_CLOSE) set_open(0);
    combo = COMBO_IDLE;
}

// 1 when the event was the gamepad's F1 or part of it and goes no further
static int pad_toggle(const SDL_Event *e) {
    if (e->type == SDL_EVENT_GAMEPAD_REMOVED) {   // its button releases never come
        combo_done();
        return 0;
    }
    if (e->type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && e->type != SDL_EVENT_GAMEPAD_BUTTON_UP) return 0;
    int b = e->gbutton.button, down = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    if (b == SDL_GAMEPAD_BUTTON_GUIDE) {
        if (down) set_open(!ld(&g_open));
        return 1;
    }
    if (b != SDL_GAMEPAD_BUTTON_START && b != SDL_GAMEPAD_BUTTON_BACK) return 0;
    SDL_JoystickID w = e->gbutton.which;
    if (combo != COMBO_IDLE) {
        if (down) return 1;
        if (!pad_held(w, SDL_GAMEPAD_BUTTON_START) && !pad_held(w, SDL_GAMEPAD_BUTTON_BACK)) combo_done();
        return 0;   // a release goes on as any other: to input.c once the menu is closed (F1 may have closed it)
    }
    // SDL updates the button state when it queues the event, so both pressed in one poll show held at the first
    // event; the pair then acts once, there.
    if (!down || !pad_held(w, b == SDL_GAMEPAD_BUTTON_START ? SDL_GAMEPAD_BUTTON_BACK : SDL_GAMEPAD_BUTTON_START))
        return 0;
    if (ld(&g_open)) combo = COMBO_CLOSE;
    else {
        combo = COMBO_OPENED;
        set_open(1);
    }
    return 1;
}

static void mouse(const SDL_Event *e);

// While a Controls cell waits for its input (g_capture): the next key, for a keyboard cell, or gamepad button or
// trigger pressed past half way, for a gamepad cell, becomes its binding. Escape, an input of the other kind or a
// mouse click cancels; F11 still switches fullscreen. Inputs the menu keeps (input_bind_code_ok) are ignored.
static int capture_event(const SDL_Event *e) {
    int a = cur_action(), dev = a >= 0 ? bind_col(a) : BIND_KEY;
    if (a < 0) {
        st(&g_capture, 0);
        return 0;
    }
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) return 0;
        if (e->key.repeat) return 1;
        if (dev != BIND_KEY || e->key.scancode == SDL_SCANCODE_ESCAPE) st(&g_capture, 0);
        else if (input_bind_code_ok(BIND_KEY, e->key.scancode)) bind_capture(a, BIND_KEY, e->key.scancode);
        return 1;
    case SDL_EVENT_KEY_UP: return e->key.scancode != SDL_SCANCODE_F11;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (dev != BIND_PAD) st(&g_capture, 0);
        else if (input_bind_code_ok(BIND_PAD, e->gbutton.button)) bind_capture(a, BIND_PAD, e->gbutton.button);
        return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (dev == BIND_PAD && e->gaxis.value > 16384) {
            if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) bind_capture(a, BIND_PAD, BIND_PAD_LTRIGGER);
            if (e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) bind_capture(a, BIND_PAD, BIND_PAD_RTRIGGER);
        }
        return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        return 1;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        st(&g_capture, 0);
        return 1;
    }
    return 0;
}

int menu_sdl_event(const SDL_Event *e) {
    if (menu_previewing()) {
        if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) {
            SDL_Scancode k = e->key.scancode;
            if (k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER) preview_finish(1);
            else if (k == SDL_SCANCODE_ESCAPE || k == SDL_SCANCODE_F1) preview_finish(0);
        } else if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            if (e->gbutton.button == menu_confirm()) preview_finish(1);
            else if (e->gbutton.button == menu_cancel()) preview_finish(0);
        } else if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if (e->button.button == SDL_BUTTON_LEFT || e->button.button == SDL_BUTTON_RIGHT)
                preview_finish(e->button.button == SDL_BUTTON_LEFT);
        }
        return e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP ||
               e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e->type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
               e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION || e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    }
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F1) {
        if (!e->key.repeat) set_open(!ld(&g_open));
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_UP && e->key.scancode == SDL_SCANCODE_F1) return 1;
    if (drain_event(e)) return 1;
    if (pad_toggle(e)) return 1;
    if (!ld(&g_open)) return 0;
    if (ld(&g_capture)) return capture_event(e);
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) return 0;   // fullscreen stays with the window
        if (!e->key.repeat || e->key.scancode < SDL_SCANCODE_1 || e->key.scancode > SDL_SCANCODE_0)
            key(e->key.scancode);   // a held arrow walks the list
        return 1;
    case SDL_EVENT_KEY_UP: return e->key.scancode != SDL_SCANCODE_F11;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: button(e->gbutton.button); return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_UP: return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:   // SDL's +y is down
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) stick(&stick_dir, e->gaxis.value, move);
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) stick(&stick_x, e->gaxis.value, change_stick);
        return 1;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        mouse(e);
        return 1;
    }
    return 0;
}

// ---- the panels, in units of `scale` pixels
#define ADV UI_ADV
#define REF_H UI_REF_H
// main screen
#define MAIN_W 120
#define TITLE_Y 8
#define RULE_Y 20
#define ITEMS_Y 26
#define ITEM_H 14
#define FOOT_Y (ITEMS_Y + ITEM_COUNT * ITEM_H + 6)
#define MAIN_H (FOOT_Y + 7 + 7)
// settings screen
#define SET_W 382
#define TABS_Y 22
#define TAB_H 12
#define TAB_W 52
#define ROWS_Y (TABS_Y + TAB_H + 6)
#define ROW_H 14
#define DESC_Y (ROWS_Y + ROWS_MAX * ROW_H + 4)
#define DESC_LINES 4
#define DESC_LH 10
#define BACK_Y (DESC_Y + DESC_LINES * DESC_LH + 4)
#define BACK_W 60
#define APPLY_X (SET_W / 2 - BACK_W - 4)      // Apply and Back side by side under the description
#define BACK_X (SET_W / 2 + 4)
#define SET_H (BACK_Y + ITEM_H + 6)
#define MARGIN 8
#define VALUE_W 214                     // the value column: "<", the text centred, ">"
#define KEY_X 122                        // the Controls tab's keyboard and gamepad columns
#define KEY_W 125
#define PAD_X (KEY_X + KEY_W + 2)
#define PAD_W (SET_W - MARGIN - PAD_X)

static int panel_w(int screen) { return screen == SCREEN_SETTINGS ? SET_W : MAIN_W; }
static int panel_h(int screen) { return screen == SCREEN_SETTINGS ? SET_H : MAIN_H + (any_restart_due() ? 10 : 0); }

static void text(const Canvas *cv, int y, const char *s, Rgb c) { s = menu_label(s); ui_text_at(cv, (cv->pw - ui_text_w(s)) / 2, y, s, c); }

// Up to `lines` lines of s, broken at spaces to fit w units, from (x, y).
static void text_wrap(const Canvas *cv, int x, int y, int w, int lines, const char *s, Rgb c) {
    int per = (w + 1) / ADV;
    for (int l = 0; l < lines && *s; l++, y += DESC_LH) {
        int n = (int)strlen(s);
        if (n > per) {
            n = per;
            while (n > 0 && s[n] != ' ') n--;
            if (!n) n = per;
        }
        char line[128];
        snprintf(line, sizeof line, "%.*s", n < (int)sizeof line ? n : (int)sizeof line - 1, s);
        ui_text_at(cv, x, y, line, c);
        s += n;
        while (*s == ' ') s++;
    }
}

static int panel_scale(int screen, int sw, int sh) {
    int pw = panel_w(screen), ph = panel_h(screen), s = sh / REF_H;
    int pct = cfg_int("PLUCKOMP_MENU_SCALE");
    if (pct >= 50 && pct <= 200 && pct != 100) s = (sh * pct + REF_H * 50) / (REF_H * 100);
    if (s < 1) s = 1;
    while (s > 1 && (pw * s > sw || ph * s > sh)) s--;
    return pw * s <= sw && ph * s <= sh ? s : 0;
}

// ---- the mouse
typedef enum { HIT_NONE, HIT_ITEM, HIT_TAB, HIT_ROW, HIT_APPLY, HIT_BACK } HitKind;
// minus / plus: on a row's "<" / ">"; col: on a Controls row, the column (BIND_KEY, BIND_PAD), else -1
typedef struct { HitKind kind; int index, minus, plus, col; } Hit;

// What is under the mouse at window position (x, y) in window units. The panel sits in the middle of the window's
// pixels as gfx_present.c draw_menu places it (the swapchain follows the window's size in pixels).
static Hit hit_at(SDL_Window *win, float x, float y) {
    Hit h = {HIT_NONE, -1, 0, 0, -1};
    int pw = 0, ph = 0, screen = ld(&g_screen);
    if (!win || !SDL_GetWindowSizeInPixels(win, &pw, &ph)) return h;
    int s = panel_scale(screen, pw, ph);
    if (!s) return h;
    float d = SDL_GetWindowPixelDensity(win);
    if (!(d > 0)) d = 1;
    int W = panel_w(screen), H = panel_h(screen);
    float u = (x * d - (pw - W * s) / 2) / s, v = (y * d - (ph - H * s) / 2) / s;   // in panel units
    if (u < MARGIN || u >= W - MARGIN) return h;
    if (screen == SCREEN_MAIN) {
        for (int i = 0; i < ITEM_COUNT; i++) {
            float top = ITEMS_Y + i * ITEM_H;
            if (v >= top && v < top + ITEM_H - 2) return (Hit){HIT_ITEM, i, 0, 0, -1};
        }
        return h;
    }
    if (v >= TABS_Y && v < TABS_Y + TAB_H) {
        if (ld(&g_tab) == TAB_MAP) return h;   // the page has no tab bar
        int i = (int)((u - MARGIN) / (TAB_W + 2));
        if (i >= 0 && i < TAB_COUNT && u - MARGIN - i * (TAB_W + 2) < TAB_W) return (Hit){HIT_TAB, i, 0, 0, -1};
        return h;
    }
    int tab = ld(&g_tab), sc = ld(&g_scroll);
    const Tab *t = &tabs[tab];
    for (int i = sc; i < t->n && i < sc + rows_vis(tab); i++) {
        float top = ROWS_Y + (i - sc + rows_top(tab)) * ROW_H;
        if (v < top || v >= top + ROW_H - 2) continue;
        if (t->rows[i].bind) {
            int a = t->rows[i].bind - 1;
            int col = u >= PAD_X ? (input_action_has_pad(a) ? BIND_PAD : -1) : u >= KEY_X ? BIND_KEY : -1;
            return (Hit){HIT_ROW, i, 0, 0, col};
        }
        return (Hit){HIT_ROW, i, u >= W - MARGIN - VALUE_W && u < W - MARGIN - VALUE_W + 12,
                     u >= W - MARGIN - 12 && u < W - MARGIN, -1};
    }
    if (v >= BACK_Y && v < BACK_Y + ITEM_H - 2) {
        if (u >= APPLY_X && u < APPLY_X + BACK_W) return (Hit){HIT_APPLY, 0, 0, 0, -1};
        if (u >= BACK_X && u < BACK_X + BACK_W) return (Hit){HIT_BACK, 0, 0, 0, -1};
    }
    return h;
}

static void mouse(const SDL_Event *e) {
    int click = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN, wheel = e->type == SDL_EVENT_MOUSE_WHEEL;
    if (e->type != SDL_EVENT_MOUSE_MOTION && !click && !wheel) return;
    int right = click && e->button.button == SDL_BUTTON_RIGHT;
    if (click && e->button.button != SDL_BUTTON_LEFT && !right) return;
    float x = wheel ? e->wheel.mouse_x : click ? e->button.x : e->motion.x;
    float y = wheel ? e->wheel.mouse_y : click ? e->button.y : e->motion.y;
    SDL_WindowID id = wheel ? e->wheel.windowID : click ? e->button.windowID : e->motion.windowID;
    Hit h = hit_at(SDL_GetWindowFromID(id), x, y);
    switch (h.kind) {
    case HIT_ITEM:
        st(&g_sel, h.index);
        if (click && !right) pick();
        break;
    case HIT_TAB:
        if (click && !right && h.index != ld(&g_tab) && ld(&g_tab) != TAB_MAP) {
            st(&g_tab, h.index);
            st(&g_scroll, 0);
            st(&g_col, BIND_KEY);
            set_row(0);
        }
        break;
    case HIT_ROW:
        st(&g_row, h.index);
        // On scrollable pages the wheel must reach the hidden rows without editing values on the way.
        if (wheel && tabs[ld(&g_tab)].n > rows_vis(ld(&g_tab))) {
            int before = ld(&g_scroll);
            if (e->wheel.y != 0) scroll_by(e->wheel.y > 0 ? -1 : 1);
            st(&g_row, h.index + ld(&g_scroll) - before);
            break;
        }
        if (tabs[ld(&g_tab)].rows[h.index].bind) {   // a Map controls row: a click binds the cell, a right click clears it
            if (h.col >= 0) st(&g_col, h.col);
            if (click && h.col >= 0) {
                if (right) bind_clear();
                else if (!cfg_from_env(input_bind_cfg(tabs[ld(&g_tab)].rows[h.index].bind - 1, h.col))) st(&g_capture, 1);
            }
            break;
        }
        // a click on "<" or ">" steps without wrapping round (on an action row it does not pick)
        if (click) change(right || h.minus ? -1 : 1, !right && !h.minus && !h.plus);
        if (wheel && e->wheel.y != 0) change(e->wheel.y > 0 ? 1 : -1, 0);
        break;
    case HIT_APPLY:
        st(&g_row, tabs[ld(&g_tab)].n);
        if (click && !right) apply_all();
        break;
    case HIT_BACK:
        st(&g_row, tabs[ld(&g_tab)].n + 1);
        if (click && !right) back();
        break;
    default: break;
    }
}

// ---- test hook
// PLUCKOMP_MENU_TEST=<present>: at that present the menu opens on its main screen, then the Settings screen at each
// tab in turn, then the Map controls page; each page's window image is saved as menu-test-main.png,
// menu-test-<tab>.png in PLUCKOMP_MENU_TEST_DIR (default: the working directory). A page is shot once it is on
// screen: menu_paint counts the panels it paints (g_paints), and the shot is asked for after the second paint that
// began after the page was set (the first may have read the page before), so the present that takes it (the one after
// the request, gfx_present.c present_image) shows that page. The next page waits until the shot is saved and at least
// 10 game presents have passed, so slow presents (after a load, under gamescope) cannot shift the pages. 30 presents
// after the last shot the menu closes. The game's input is left alone (no input_release), so a run with an input
// script keeps its clock.
static volatile uint32_t g_paints;   // menu_paint: panels painted by the present thread

#define TEST_MIN_PRESENTS 10    // game presents a page stays at least
#define TEST_TIMEOUT 600        // game presents a page waits for its shot before the hook gives it up

static void test_shot_name(int page, int pages, char *name, size_t cap) {
    if (!page) {
        snprintf(name, cap, "main");
        return;
    }
    snprintf(name, cap, "%s", tabs[page == pages ? TAB_MAP : page - 1].name);
    for (char *p = name; *p; p++) *p = (char)(*p >= 'A' && *p <= 'Z' ? *p - 'A' + 'a' : *p == ' ' ? '-' : *p);
}

void menu_test_frame(uint64_t n) {
    static uint64_t at = (uint64_t)-1, since, closing;   // since: the present the page was set
    static int page = -1, asked;
    static uint32_t paints0;
    if (at == (uint64_t)-1) {
        const char *e = cfg_get("PLUCKOMP_MENU_TEST");
        at = e ? strtoull(e, NULL, 10) : 0;
        if (at) rt_log("menu: test hook: open at present %llu", (unsigned long long)at);
    }
    if (!at || n < at) return;
    int pages = TAB_COUNT + 1;   // the tabs and Map controls
    if (closing) {
        if (n >= closing) {
            st(&g_open, 0);
            at = 0;
            rt_log("menu: test hook: closed");
        }
        return;
    }
    if (page >= 0) {
        uint32_t painted = __atomic_load_n(&g_paints, __ATOMIC_ACQUIRE) - paints0;
        if (!asked && painted >= 2) {
            const char *dir = cfg_get("PLUCKOMP_MENU_TEST_DIR");
            char path[1024], name[32];
            test_shot_name(page, pages, name, sizeof name);
            snprintf(path, sizeof path, "%s%smenu-test-%s.png", dir ? dir : "", dir ? "/" : "", name);
            gfx_present_shot(path);
            asked = 1;
        }
        int saved = asked && !gfx_present_shot_pending();
        if (!saved && n - since < TEST_TIMEOUT) return;
        if (!saved) rt_log("menu: test hook: page %d not shot in %d presents (%u painted)", page, TEST_TIMEOUT, painted);
        else if (n - since < TEST_MIN_PRESENTS) return;
        if (page == pages) {
            closing = n + 30;
            return;
        }
    }
    page++;
    st(&g_screen, page ? SCREEN_SETTINGS : SCREEN_MAIN);
    st(&g_sel, ITEM_SETTINGS);
    st(&g_tab, !page ? 0 : page == pages ? TAB_MAP : page - 1);
    st(&g_row, 0);
    st(&g_scroll, 0);
    st(&g_open, 1);
    paints0 = __atomic_load_n(&g_paints, __ATOMIC_ACQUIRE);
    since = n;
    asked = 0;
}

// ---- the FPS overlay
#define FPS_WINDOW_NS 500000000ull     // the overlay's numbers: means over this long
static volatile int32_t g_fps_x10 = -1, g_ms_x100;   // -1: no full window measured yet

void menu_fps_frame(void) {
    static uint64_t t0, frames;
    uint64_t now = plat_now_ns();
    if (!t0) { t0 = now; return; }
    frames++;
    uint64_t dt = now - t0;
    if (dt < FPS_WINDOW_NS) return;
    st(&g_ms_x100, (int)(dt / 10000ull / frames));
    st(&g_fps_x10, (int)(frames * 10000000000ull / dt));
    t0 = now;
    frames = 0;
}

static int fps_scale;   // the present thread: the scale menu_fps_layout chose
static void fps_text(char *buf, size_t cap) {
    int f = ld(&g_fps_x10), m = ld(&g_ms_x100);
    if (f < 0) snprintf(buf, cap, "-- FPS");
    else snprintf(buf, cap, "%d.%d FPS %d.%d MS", f / 10, f % 10, m / 100, m % 100 / 10);
}
#define FPS_PAD 3
#define FPS_W (FPS_PAD * 2 + 18 * ADV - 1)   // room for "999.9 FPS 999.9 MS", left aligned
#define FPS_H (FPS_PAD * 2 + 7)

int menu_fps_layout(int sw, int sh, int *x, int *y, int *w, int *h) {
    if (!cfg_bool("PLUCKOMP_FPS_OVERLAY")) return 0;
    int s = sh / REF_H;
    if (s < 1) s = 1;
    if ((FPS_W + 4) * s > sw || (FPS_H + 4) * s > sh) return 0;
    fps_scale = s;
    *x = *y = 4 * s;
    *w = FPS_W * s;
    *h = FPS_H * s;
    return 1;
}

void menu_fps_paint(uint8_t *dst, int w, int h, int bgra) {
    Canvas cv = {dst, w, h, fps_scale, bgra, FPS_W};
    char buf[32];
    fps_text(buf, sizeof buf);
    ui_fill(&cv, 0, 0, FPS_W, FPS_H, C_BG);
    ui_text_at(&cv, FPS_PAD, FPS_PAD, buf, C_TITLE);
}

// ---- painting
static int paint_screen;   // the present thread: the screen menu_layout sized, which menu_paint then draws

int menu_layout(int sw, int sh, int *w, int *h) {
    if (!ld(&g_open)) return 0;
    int screen = ld(&g_screen), s = panel_scale(screen, sw, sh);
    if (!s) return 0;
    paint_screen = screen;
    *w = panel_w(screen) * s;
    *h = panel_h(screen) * s;
    return 1;
}

// The DEBUG mark in a panel's top right corner while settings.ini turns the Debug tab on
static void debug_mark(const Canvas *cv, int w) {
    if (debug_menu_on()) ui_text_at(cv, w - 4 - ui_text_w("DEBUG"), 3, "DEBUG", C_WARN);
}

static void paint_main(const Canvas *cv) {
    int sel = ld(&g_sel);
    debug_mark(cv, MAIN_W);
    text(cv, TITLE_Y, "PLUCKOMP", C_TITLE);
    ui_fill(cv, MARGIN, RULE_Y, MAIN_W - 2 * MARGIN, 1, C_DIM);
    for (int i = 0; i < ITEM_COUNT; i++) {
        int y = ITEMS_Y + i * ITEM_H;
        if (i == sel) ui_fill(cv, MARGIN, y, MAIN_W - 2 * MARGIN, ITEM_H - 2, C_SEL);
        text(cv, y + 3, item_text[i], C_TEXT);
    }
    text(cv, FOOT_Y, "F1 TO CLOSE", C_DIM);
    if (any_restart_due()) text(cv, FOOT_Y + 10, "RESTART TO APPLY", C_WARN);
}

// A Map controls row at y: the action, its keys, its gamepad inputs (a stick direction: the stick, dimmed). The cell
// with the cursor is underlined on the selected row.
static void paint_bind(const Canvas *cv, int a, int y, int selected) {
    ui_text_at(cv, MARGIN + 4, y + 3, input_action_label(a), C_TEXT);
    int col = bind_col(a), capture = selected && ld(&g_capture);
    for (int d = BIND_KEY; d <= BIND_PAD; d++) {
        int x = d == BIND_KEY ? KEY_X : PAD_X, w = d == BIND_KEY ? KEY_W : PAD_W;
        char buf[64];
        const char *v = buf;
        Rgb c = C_TITLE;
        if (d == BIND_PAD && !input_action_has_pad(a)) {
            v = input_action_label(a)[0] == 'L' ? "L STICK" : "R STICK";
            c = C_DIM;
        } else if (capture && d == col) {
            v = d == BIND_KEY ? "PRESS A KEY" : "PRESS BUTTON";
            c = C_WARN;
        } else {
            int32_t p = shown_bind(a, d);
            input_bind_text(d, p, buf, sizeof buf, (w + 1) / ADV);   // n characters take n * ADV - 1 units
            c = ld(&g_bind[a][d]) ? C_PEND : cfg_from_env(input_bind_cfg(a, d)) ? C_WARN : p ? C_TITLE : C_DIM;
        }
        ui_text_at(cv, x + (w - ui_text_w(v)) / 2, y + 3, v, c);
        if (selected && d == col) ui_fill(cv, x + 2, y + 11, w - 4, 1, C_BORDER);
    }
}

// The description of the Map controls row of action a
static const char *bind_desc(int a, char *buf, size_t cap) {
    const char *label = input_action_label(a);
    int dev = bind_col(a);
    if (ld(&g_capture)) {
        snprintf(buf, cap, dev == BIND_KEY ? "Press the key for %s. Escape cancels."
                                           : "Press the gamepad button or trigger for %s. Escape cancels.", label);
    } else if (ld(&locked_binding) == 1 + a * 2 + dev) {
        snprintf(buf, cap, "That input is locked to another action by an environment variable. Choose a different input.");
    } else if (cfg_from_env(input_bind_cfg(a, dev))) {
        snprintf(buf, cap, "%s is set in the environment, which wins over this menu.", input_bind_cfg(a, dev));
    } else {
        snprintf(buf, cap, "Left / Right pick a column. Enter or the confirm button, then press the new key or "
                           "button. Delete or the top face button clears.%s",
                 input_action_has_pad(a) ? "" : " The gamepad's stick always works.");
    }
    return buf;
}

static void paint_settings(const Canvas *cv) {
    int tab = ld(&g_tab), sel = ld(&g_row);
    const Tab *t = &tabs[tab];
    text(cv, TITLE_Y, tab == TAB_MAP ? "MAP CONTROLS" : "SETTINGS", C_TITLE);
    if (ld(&save_failed)) ui_text_at(cv, MARGIN, TITLE_Y, menu_label("SAVE FAILED"), C_WARN);
    else if (any_pending()) ui_text_at(cv, MARGIN, TITLE_Y, menu_label("UNSAVED"), C_PEND);
    debug_mark(cv, SET_W);
    for (int i = 0; i < TAB_COUNT && tab != TAB_MAP; i++) {
        int x = MARGIN + i * (TAB_W + 2);
        ui_fill(cv, x, TABS_Y, TAB_W, TAB_H, i == tab ? C_SEL : C_TAB);
        if (i == tab) ui_fill(cv, x, TABS_Y + TAB_H - 1, TAB_W, 1, C_BORDER);
        ui_text_at(cv, x + (TAB_W - ui_text_w(menu_label(tabs[i].name))) / 2, TABS_Y + 3, menu_label(tabs[i].name), i == tab ? C_TEXT : C_DIM);
    }
    if (tab == TAB_MAP) ui_text_at(cv, MARGIN, TABS_Y + 3, "CONTROLS >", C_DIM);
    else if (TAB_COUNT > 1) {   // the connected gamepad's shoulder buttons, Q / E without one
        const char *hint = input_shoulder_text();
        ui_text_at(cv, SET_W - MARGIN - ui_text_w(hint), TABS_Y + 3, hint, C_DIM);
    }
    ui_fill(cv, MARGIN, TABS_Y + TAB_H + 2, SET_W - 2 * MARGIN, 1, C_DIM);
    int vx = SET_W - MARGIN - VALUE_W, sc = ld(&g_scroll), vis = rows_vis(tab);
    if (t->controls) {
        ui_text_at(cv, KEY_X + (KEY_W - ui_text_w(menu_label("KEYBOARD"))) / 2, ROWS_Y + 3, menu_label("KEYBOARD"), C_DIM);
        ui_text_at(cv, PAD_X + (PAD_W - ui_text_w(menu_label("GAMEPAD"))) / 2, ROWS_Y + 3, menu_label("GAMEPAD"), C_DIM);
    }
    if (t->n > vis) {   // the scroll bar, in the right margin
        int top = ROWS_Y + rows_top(tab) * ROW_H, h = vis * ROW_H - 2;
        ui_fill(cv, SET_W - MARGIN + 2, top, 2, h, C_TAB);
        ui_fill(cv, SET_W - MARGIN + 2, top + h * sc / t->n, 2, h * vis / t->n, C_DIM);
    }
    for (int i = sc; i < t->n && i < sc + vis; i++) {
        const Row *r = &t->rows[i];
        int y = ROWS_Y + (i - sc + rows_top(tab)) * ROW_H;
        if (i == sel) ui_fill(cv, MARGIN, y, SET_W - 2 * MARGIN, ROW_H - 2, C_SEL);
        if (r->bind) {
            paint_bind(cv, r->bind - 1, y, i == sel);
            continue;
        }
        int unused = !r->act && row_unused(r) != NULL;
        ui_text_at(cv, MARGIN + 4, y + 3, menu_label(r->label), unused ? C_DIM : C_TEXT);
        char buf[48];
        if (r->act) {
            const char *v = menu_label(r->act->text(buf, sizeof buf));
            // Map controls' OPEN is a hint, not a value: dimmed
            ui_text_at(cv, vx + (VALUE_W - ui_text_w(v)) / 2, y + 3, v, r->act == &map_act ? C_DIM : C_TITLE);
            if (i == sel && r->act->step) {
                ui_text_at(cv, vx + 2, y + 3, "<", C_TEXT);
                ui_text_at(cv, vx + VALUE_W - 7, y + 3, ">", C_TEXT);
            }
            continue;
        }
        int idx = shown_index(tab, i), due = !ld(&g_pending[tab][i]) && restart_due(tab, i);
        const char *v = menu_label(row_text(r, idx, buf, sizeof buf));
        char vbuf[64];
        if (due) snprintf(vbuf, sizeof vbuf, "%.21s (%s)", v, menu_spanish() ? "REINICIAR" : "RESTART"), v = vbuf;
        Rgb vc = ld(&g_pending[tab][i]) ? C_PEND : cfg_from_env(r->key) || due ? C_WARN : unused ? C_DIM : C_TITLE;
        ui_text_at(cv, vx + (VALUE_W - ui_text_w(v)) / 2, y + 3, v, vc);
        if (i == sel && !unused) {
            ui_text_at(cv, vx + 2, y + 3, "<", idx > 0 || idx < 0 ? C_TEXT : C_DIM);
            ui_text_at(cv, vx + VALUE_W - 7, y + 3, ">", idx < r->n - 1 ? C_TEXT : C_DIM);
        }
    }
    ui_fill(cv, MARGIN, DESC_Y - 3, SET_W - 2 * MARGIN, 1, C_DIM);
    if (sel < t->n && t->rows[sel].bind) {
        char d[320];
        int a = t->rows[sel].bind - 1;
        text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, bind_desc(a, d, sizeof d),
                  ld(&g_capture) || cfg_from_env(input_bind_cfg(a, bind_col(a))) ? C_WARN : C_DIM);
    } else if (sel < t->n) {
        const Row *r = &t->rows[sel];
        const char *unused = r->act ? NULL : row_unused(r);
        if (!r->act && cfg_from_env(r->key)) {
            char note[160];
            snprintf(note, sizeof note, "%s is set in the environment, which wins over this menu.", r->key);
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, note, C_WARN);
        } else if (!r->act && !ld(&g_pending[tab][sel]) && restart_due(tab, sel)) {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                      "Restart required: this value is saved and the game uses it from its next start. Quit the "
                      "game and start it again.", C_WARN);
        } else if (unused) {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, unused, C_WARN);
        } else {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                      r->act ? r->desc : menu_help(r->key, r->desc), C_DIM);
        }
    } else if (sel == t->n && ld(&save_failed)) {
        text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                  ld(&save_failed) == 2 ? "The window could not switch modes. Try another mode or resolution. Your changes are still pending." :
                  "Could not save settings.ini. Check the profile folder and file permissions, then try Apply again. "
                  "Your changes are still pending.", C_WARN);
    } else if (sel == t->n) {
        text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                  "Saves the changed values (in blue) to settings.ini in the profile folder and puts them in effect. "
                  "Rows marked for the next start need a restart.", C_DIM);
    } else {
        text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                  tab == TAB_MAP ? "Back to the Controls tab. Changed bindings stay until Apply, or until Settings is left."
                                 : "Back to the main screen. Changed values not applied are dropped.", C_DIM);
    }
    int pending = any_pending();
    if (sel == t->n) ui_fill(cv, APPLY_X, BACK_Y, BACK_W, ITEM_H - 2, C_SEL);
    if (sel > t->n) ui_fill(cv, BACK_X, BACK_Y, BACK_W, ITEM_H - 2, C_SEL);
    ui_text_at(cv, APPLY_X + (BACK_W - ui_text_w(menu_label("APPLY"))) / 2, BACK_Y + 3, menu_label("APPLY"), pending ? C_PEND : C_DIM);
    const char *back_text = menu_label(pending && tab != TAB_MAP ? "DISCARD" : "BACK");
    ui_text_at(cv, BACK_X + (BACK_W - ui_text_w(back_text)) / 2, BACK_Y + 3, back_text, C_TEXT);
}

void menu_paint(uint8_t *dst, int w, int h, int bgra) {
    int W = panel_w(paint_screen), H = panel_h(paint_screen);
    Canvas cv = {dst, w, h, w / W, bgra, W};
    ui_fill(&cv, 0, 0, W, H, C_BORDER);
    ui_fill(&cv, 1, 1, W - 2, H - 2, C_BG);
    uint64_t until = __atomic_load_n(&preview_until, __ATOMIC_ACQUIRE);
    if (until && paint_screen == SCREEN_SETTINGS) {
        uint64_t now = plat_now_ns();
        char line[64];
        snprintf(line, sizeof line, menu_spanish() ? "SE RESTAURA EN %u SEGUNDOS" : "REVERTING IN %u SECONDS", until > now ? (unsigned)((until - now + 999999999) / 1000000000) : 0);
        text(&cv, 75, "KEEP DISPLAY SETTINGS?", C_TITLE);
        text(&cv, 99, line, C_WARN);
        text(&cv, 125, "ENTER / CONFIRM / LEFT CLICK TO SAVE", C_TEXT);
        text(&cv, 142, "ESC / BACK / RIGHT CLICK TO REVERT", C_TEXT);
    } else if (paint_screen == SCREEN_SETTINGS) paint_settings(&cv);
    else paint_main(&cv);
    __atomic_fetch_add(&g_paints, 1, __ATOMIC_RELEASE);   // the test hook's sign that the page is on screen
}
