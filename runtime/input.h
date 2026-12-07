// Host input for the connected controller (runtime/input.c): an SDL3 gamepad, the keyboard and an input script, merged
// into one Switch npad state that ov_hid.c hands the game.
#pragma once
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
// main.c: --input-script FILE, before the boot. Lines are "FIRST[-LAST] NAME..." (see input.c), fatal on a bad line.
void input_script_load(const char *path);
// boot.c rt_frame_presented: the game's nth present (from 1), the clock of the input script.
void input_frame(uint64_t n);

// gfx_window_sdl.c, on the window thread: after SDL video is up (opens the gamepad subsystem), and every event.
void input_sdl_init(void);
void input_sdl_event(const union SDL_Event *e);
// Window thread: reads PLUCKOMP_BACKGROUND_INPUT and has SDL deliver gamepad events in the background or not (at
// input_sdl_init, and the F1 menu's Apply).
void input_apply_background(void);
// menu.c, window thread: lets go of every key and gamepad button and stick (as losing the focus); resync 1 then reads
// the gamepad's state again (as regaining it).
void input_release(int resync);
