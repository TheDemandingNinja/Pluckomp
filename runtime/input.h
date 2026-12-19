// Host input for the connected controller (runtime/input.c): an SDL3 gamepad, the keyboard and an input script, merged
// into one Switch npad state that ov_hid.c hands the game.
#pragma once
#include <stddef.h>
#include <stdint.h>

union SDL_Event;

// nn::hid::NpadButton bits
enum {
    NPAD_A = 1u << 0, NPAD_B = 1u << 1, NPAD_X = 1u << 2, NPAD_Y = 1u << 3,
    NPAD_STICK_L = 1u << 4, NPAD_STICK_R = 1u << 5, NPAD_L = 1u << 6, NPAD_R = 1u << 7,
    NPAD_ZL = 1u << 8, NPAD_ZR = 1u << 9, NPAD_PLUS = 1u << 10, NPAD_MINUS = 1u << 11,
    NPAD_LEFT = 1u << 12, NPAD_UP = 1u << 13, NPAD_RIGHT = 1u << 14, NPAD_DOWN = 1u << 15,
    // StickLLeft, StickLUp, StickLRight, StickLDown, then the same for the right stick: set from the stick positions
    NPAD_STICK_L_DIRS = 1u << 16,
    NPAD_STICK_R_DIRS = 1u << 20,
};
#define NPAD_STICK_MAX 32767   // nn::hid::AnalogStickMax; +y is up

typedef struct { uint64_t buttons; int32_t lx, ly, rx, ry; } InputState;

// The merged state now, from any thread (the game's polling threads through ov_hid.c).
void input_poll(InputState *out);
// Any thread: the buttons of mask (NpadButton bits) pressed on the gamepad or the keyboard since the last call, which
// are then cleared; input_poll's reading is not changed. The PC Settings page (settings_page.c) takes L and R with it.
// The input script's button names do not reach it, its KEY= presses do.
uint64_t input_take_pressed(uint64_t mask);
// main.c: --input-script FILE, before the boot. Lines are "FIRST[-LAST] NAME..." (see input.c), fatal on a bad line.
void input_script_load(const char *path);
// boot.c rt_frame_presented: the game's nth present (from 1), the clock of the input script.
void input_frame(uint64_t n);

// gfx_window_sdl.c, on the window thread: after SDL video is up (opens the gamepad subsystem), and every event.
void input_sdl_init(void);
void input_sdl_event(const union SDL_Event *e);
// Window thread: reads PLUCKOMP_BACKGROUND_INPUT and has SDL deliver gamepad events in the background or not (at
// input_sdl_init, and the PC Settings page's Apply).
void input_apply_background(void);
void input_apply_sticks(void);
void input_apply_camera(void);
void input_select_controller(void);
int input_selected_event(const union SDL_Event *e);
// ---- rumble: the game's vibration (ov_hid.c) on the open gamepad's motors
// Any thread: the controller's vibration now, as the amplitudes (0..1) of its low (160 Hz) and high (320 Hz) bands.
// They drive the gamepad's low and high frequency motors, scaled by PLUCKOMP_RUMBLE.
void input_rumble(float low, float high);
// Window thread: reads PLUCKOMP_RUMBLE, the strength in percent, 0 for none (input_sdl_init, the menu's Apply).
void input_apply_rumble(void);
// menu.c, window thread: lets go of every key and gamepad button and stick (as losing the focus); resync 1 then reads
// the gamepad's state again (as regaining it).
void input_release(int resync);

// ---- bindings: the keys and gamepad buttons of each Switch input (the PC Settings page's Controls tab)
// An action is one Switch button or one direction of a stick, numbered in the menu's order. Each has up to BIND_MAX
// keys (settings.ini PLUCKOMP_KEY_<NAME>) and, for a button, up to BIND_MAX gamepad inputs (PLUCKOMP_PAD_<NAME>).
// A binding is packed in an int32: code k + 1 in bits 10k..10k+9, 0 for no code. A key's code is its SDL scancode,
// a gamepad input's an SDL_GamepadButton or BIND_PAD_LTRIGGER / BIND_PAD_RTRIGGER.
enum { BIND_KEY, BIND_PAD };
#define BIND_MAX 2
#define BIND_PAD_LTRIGGER 32
#define BIND_PAD_RTRIGGER 33
#define BIND_PAD_CODES 34
#define INPUT_ACTIONS 24   // input_action_count()
int input_action_count(void);
const char *input_action_label(int a);   // "A", "L STICK UP", ...
int input_action_has_pad(int a);         // a button: gamepad inputs bind to it; the sticks' directions are the sticks'
const char *input_bind_cfg(int a, int dev);   // the setting's name: PLUCKOMP_KEY_<NAME> or PLUCKOMP_PAD_<NAME>
// The binding in use (settings, else the default), and the default.
int32_t input_bind_get(int a, int dev);
int32_t input_bind_default(int a, int dev);
// 1 when the menu may capture code for a binding on dev: not F1, F11 or Escape (the menu's own, Escape cancels a
// capture), not the gamepad's Guide (the menu's too). A default may still hold Escape.
int input_bind_code_ok(int dev, int code);
// The binding as Map controls shows it ("RETURN / SPACE", "NONE"), cut to max_chars.
void input_bind_text(int dev, int32_t packed, char *buf, size_t cap, int max_chars);
// The host page's hint for switching tabs (menu.c): the open gamepad's shoulder buttons by its type ("L1/R1", "LB/RB",
// "L / R"), the keys Q / E without one. At most as wide as "Q / E", which fits beside the Debug tab.
const char *input_shoulder_text(void);
// Window thread: the Switch buttons and stick directions (NpadButton bits, the stick directions from bit 16) a key or
// gamepad button press is bound to, 0 for other events. The F1 panel and the host page read the game's A, B, X, L, R
// and directions with it, so they follow the player's bindings.
uint64_t input_event_buttons(const union SDL_Event *e);
// The host page's name for action a in its button hints: the Switch button's ("A") with a gamepad open, as the game's hints, else the first key
// bound to it ("Return").
const char *input_button_hint(int a, char *buf, size_t cap);
enum { INPUT_ACT_A, INPUT_ACT_B, INPUT_ACT_X, INPUT_ACT_Y, INPUT_ACT_L, INPUT_ACT_R };   // input_action_label order
// Format a binding for cfg_save. An empty value restores its default.
void input_bind_value(int a, int dev, int32_t packed, char *v, size_t cap);
// Window thread: reads every binding from the settings and puts it in effect (input_sdl_init, the menu's Apply).
void input_apply_bindings(void);
static inline int bind_code(int32_t packed, int k) { return (int)((packed >> (10 * k)) & 1023) - 1; }
static inline int32_t bind_pack1(int code) { return code + 1; }
