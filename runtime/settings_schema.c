// The settings' table (settings_schema.h): every row of the settings screen's tabs.
#include "settings_schema.h"

#include "audio.h"
#include "cfg.h"
#include "debug.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "settings_model.h"

// Every supported integer cap is a valid value, including caps entered through the launcher.
#define FPS(n) {#n, #n " FPS"}
#define DECADE(d) FPS(d##0), FPS(d##1), FPS(d##2), FPS(d##3), FPS(d##4), FPS(d##5), FPS(d##6), FPS(d##7), FPS(d##8), FPS(d##9)
const Choice fps_choices[] = {
    DECADE(3), DECADE(4), DECADE(5), DECADE(6), DECADE(7), DECADE(8), DECADE(9), DECADE(10),
    DECADE(11), DECADE(12), DECADE(13), DECADE(14), DECADE(15), DECADE(16), DECADE(17), DECADE(18),
    DECADE(19), DECADE(20), DECADE(21), DECADE(22), DECADE(23), FPS(240),
    {"display", "DISPLAY"}, {"unlimited", "UNLIMITED"},
};
#undef DECADE
#undef FPS
const int fps_choice_count = N(fps_choices);
static const Choice mode_choices[] = {{"docked", "DOCKED"}, {"handheld", "HANDHELD"}};
// PLUCKOMP_LANG (ov_system.c ov_language): the languages Pikmin 4 has text for, read once at the start
static const Choice language_choices[] = {
    {"auto", "AUTO"}, {"en-US", "ENGLISH (US)"}, {"en-GB", "ENGLISH (UK)"}, {"ja", "JAPANESE"}, {"fr", "FRENCH"},
    {"fr-CA", "FRENCH (CANADA)"}, {"de", "GERMAN"}, {"es", "SPANISH"}, {"es-419", "SPANISH (LATIN AMERICA)"},
    {"it", "ITALIAN"}, {"nl", "DUTCH"}, {"pt-BR", "PORTUGUESE (BRAZIL)"}, {"ko", "KOREAN"},
    {"zh-Hans", "CHINESE (SIMPLIFIED)"}, {"zh-Hant", "CHINESE (TRADITIONAL)"},
};
static const Choice focus_choices[] = {{"1", "ON"}, {"0", "OFF"}};
const Choice overlay_choices[] = {{"0", "OFF"}, {"1", "ON"}};
static const Choice resolution_choices[] = {
    {"1280x720", "1280 X 720"}, {"1280x800", "1280 X 800"}, {"1366x768", "1366 X 768"}, {"1600x900", "1600 X 900"},
    {"1920x1080", "1920 X 1080"}, {"1920x1200", "1920 X 1200"}, {"2560x1440", "2560 X 1440"}, {"2560x1600", "2560 X 1600"}, {"3200x1800", "3200 X 1800"},
    {"3840x2160", "3840 X 2160"}, {"2560x1080", "2560 X 1080"}, {"3440x1440", "3440 X 1440"},
    {"5120x1440", "5120 X 1440"},
};
// PLUCKOMP_UPSCALER and PLUCKOMP_FSR_SHARPNESS (vk_fsr.c, vk_scene.c, vk_dlss.c), read at each frame's upscale
const Choice upscaler_choices[] = {
    {"fsr", "FSR 1"}, {"fsr3", "FSR 3.1"}, {"dlss", "DLSS"}, {"game", "BILINEAR (GAME)"},
};
const Choice sharpness_choices[] = {
    {"0", "0 (OFF)"}, {"20", "20"}, {"40", "40"}, {"60", "60"}, {"80", "80"}, {"100", "100"},
};
const Choice window_mode_choices[] = {
    {"windowed", "WINDOWED"}, {"borderless", "BORDERLESS"}, {"fullscreen", "FULLSCREEN"},
};
// PLUCKOMP_VK_PRESENT (gfx_present.c pick_present_mode): the swapchain's present mode
const Choice vsync_choices[] = {{"mailbox", "FAST"}, {"fifo", "ON"}, {"immediate", "OFF"}};
// PLUCKOMP_ASPECT (gfx_present.c gfx_fit_rect), read at each present
static const Choice aspect_choices[] = {{"fit", "FIT"}, {"stretch", "STRETCH"}};
// PLUCKOMP_GAME_ASPECT (gfx_res.c rt_game_width), read when the game sets its resolution
static const Choice game_aspect_choices[] = {
    {"16:9", "16:9"}, {"21:9", "21:9"}, {"32:9", "32:9"}, {"window", "WINDOW"},
};
// PLUCKOMP_MENU_BUTTONS (menu_confirm): the face buttons this menu confirms and goes back with, read at each press.
// PlayStation and Xbox pads put their confirm button in the same place, so one choice covers both; the older value
// "xbox" still works and shows as it (row_value).
const Choice button_style_choices[] = {
    {"nintendo", "NINTENDO"}, {"playstation", "PLAYSTATION / XBOX"},
};
// PLUCKOMP_RUMBLE (input.c input_apply_rumble): the gamepad's rumble strength in percent
static const Choice rumble_choices[] = {{"0", "OFF"}, {"50", "LOW"}, {"100", "NORMAL"}, {"150", "STRONG"}};

// The present mode is picked when the swapchain is made: the next present makes a new one.
static void apply_vsync(void) { gfx_window_mark_dirty(); }

#define PCT(n) {#n, #n "%"}
const Choice volume_choices[] = {
    {"0", "MUTED"}, PCT(5), PCT(10), PCT(15), PCT(20), PCT(25), PCT(30), PCT(35), PCT(40), PCT(45),
    PCT(50), PCT(55), PCT(60), PCT(65), PCT(70), PCT(75), PCT(80), PCT(85), PCT(90), PCT(95), PCT(100),
};
const Choice dead_choices[] = {
    PCT(0), PCT(5), PCT(10), PCT(15), PCT(20), PCT(25), PCT(30), PCT(35), PCT(40),
};
static const Choice menu_languages[] = {{"en", "ENGLISH"}, {"es", "ESPANOL"}};
const Choice scene_choices[] = {PCT(50), PCT(60), PCT(67), PCT(75), PCT(80), PCT(90), PCT(100), PCT(110), PCT(120)};
const Choice gain_choices[] = {PCT(25), PCT(50), PCT(75), PCT(100), PCT(125), PCT(150), PCT(175), PCT(200), PCT(300), PCT(400)};
const Choice size_choices[] = {PCT(50), PCT(75), PCT(100), PCT(125), PCT(150), PCT(200)};
const Choice color_choices[] = {PCT(50), PCT(60), PCT(70), PCT(80), PCT(90), PCT(100), PCT(110), PCT(120), PCT(130), PCT(140), PCT(150)};
const Choice saturation_choices[] = {PCT(0), PCT(25), PCT(50), PCT(60), PCT(70), PCT(80), PCT(90), PCT(100), PCT(110), PCT(120), PCT(130), PCT(140), PCT(150)};
const Choice device_choices[] = {{"0","AUTO"}, {"1","1"}, {"2","2"}, {"3","3"}, {"4","4"},
                                        {"5","5"}, {"6","6"}, {"7","7"}, {"8","8"}};
#undef PCT
static const Choice filter_choices[] = {{"game", "GAME"}, {"2", "2X"}, {"4", "4X"}, {"8", "8X"}, {"16", "16X"}};


static const char *reset_text(char *buf, size_t cap) { (void)buf; (void)cap; return ""; }
static const Action defaults_act = {reset_text, NULL, settings_ui_reset_tab};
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
static const Action reset_act = {reset_text, NULL, settings_bind_reset};
const Action settings_map_act = {open_text, NULL, settings_ui_map_open};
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

static const Row control_rows[] = {
    {"PLUCKOMP_MENU_BUTTONS", "BUTTON STYLE", button_style_choices, N(button_style_choices),
     "Nintendo: right confirms, bottom goes back. PlayStation / Xbox: bottom confirms, right goes back. This menu "
     "only. Takes effect on Apply.", 0},
    {"PLUCKOMP_RUMBLE", "RUMBLE", rumble_choices, N(rumble_choices),
     "How strongly the gamepad rumbles when the game vibrates the controller. Off: never. Takes effect on Apply.", 0,
     input_apply_rumble},
    {"", "MAP CONTROLS", NULL, 0,
     "Choose a Switch button or stick direction, then assign your own keys or gamepad buttons.",
     0, NULL, &settings_map_act},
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

const Tab settings_tabs[] = {
    {"GAME", game_rows, N(game_rows)}, {"DISPLAY", display_rows, N(display_rows)},
    {"GRAPHICS", graphics_rows, N(graphics_rows)}, {"AUDIO", audio_rows, N(audio_rows)},
    {"CONTROLS", control_rows, N(control_rows)}, {"DEBUG", debug_rows, N(debug_rows)},
    {"MAP CONTROLS", map_rows, N(map_rows), 1},
};
_Static_assert(sizeof settings_tabs / sizeof *settings_tabs == TAB_MAX, "TAB_MAX counts the tabs");
int settings_tab_count(void) { return TAB_MAX - 1 - !debug_menu_on(); }
_Static_assert(N(game_rows) <= ROWS_MAX && N(display_rows) <= ROWS_MAX && N(debug_rows) <= ROWS_MAX &&
               N(graphics_rows) <= ROWS_MAX && N(audio_rows) <= ROWS_MAX &&
               N(control_rows) <= ROWS_ALLOC && N(map_rows) <= ROWS_ALLOC, "a tab has more rows than ROWS_MAX");
