// Host input for the connected controller: an SDL3 gamepad, the keyboard and an input script, merged into one Switch
// npad state (input.h). ov_hid.c reads it in its GetNpadState overrides, on the game's threads.
//
// The gamepad and the keyboard come from the window's SDL events (gfx_window_sdl.c, window thread), which store them
// in atomics; input_poll reads those from any thread, so the window thread never waits on the game and the reverse.
// One gamepad is open at a time, the first SDL reports; when it goes the next one connected takes its place.
//
// By default the gamepad's face buttons go by position, as on a Switch controller: A is the east button, B south, X
// north, Y west, whatever the pad prints on them (an Xbox pad's B is the Switch's A). ZL and ZR are the triggers,
// pressed past TRIGGER_DOWN. Sticks get a radial dead zone and are rescaled beyond it to nn::hid's range;
// +y is up.
//
// Which keys and gamepad inputs press which Switch button or push which stick is the bindings' (acts, below): the
// defaults are in docs/building.md (Input), the PC Settings page's Controls tab changes them in settings.ini
// (PLUCKOMP_KEY_<NAME>, PLUCKOMP_PAD_<NAME>) and input_apply_bindings puts them in effect. The sticks themselves stay
// the gamepad's sticks.
//
// Keys count only while the window has the focus: losing it lets go of every key, and of every gamepad button and
// stick too unless PLUCKOMP_BACKGROUND_INPUT=1 (the Game tab's Gamepad in background row) keeps the gamepad working
// while another window has the focus (issue 15). Regaining the focus reads the gamepad's state again. The keyboard
// stays the focused window's: reading it in the background would take a system-wide hook.
//
// Rumble: the game's vibration (input_rumble, below) runs the open gamepad's motors, scaled by PLUCKOMP_RUMBLE (the
// Controls tab's Rumble row).
//
// The input script (--input-script FILE) is for headless runs: it presses buttons on given presents, so a run with
// --frames N is the same every time. One entry per line, '#' starts a comment:
//   FIRST[-LAST] NAME...    hold NAMEs from present FIRST through LAST (FIRST alone: that one present)
// NAMEs: A B X Y L R ZL ZR PLUS MINUS LSTICK RSTICK (the stick clicks) UP DOWN LEFT RIGHT (the d-pad), and
// LS=x,y / RS=x,y for a stick position, x and y in -1..1 (+y up). Overlapping entries add up; a stick position from the
// script wins over the gamepad's and the keyboard's. KEY=<SDL key name> ("Return", "Escape", "Down", "Q") presses
// that key through SDL's event queue at FIRST and lets it go after LAST, as a player's keyboard does: it reaches the
// host's panels (menu.c) as well as the game. SHOT=<name> saves the window as it is shown, panels included, as
// <name>.png in PLUCKOMP_SHOTS_DIR (gfx_present_shot); it is how tests look at the PC Settings page.
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "cfg.h"
#include "host.h"
#include "gfx.h"
#include "input.h"
#include "platform/platform.h"

static int32_t dead_pct[2] = {10, 10}, invert_right;

void input_apply_sticks(void) {
    for (int i = 0; i < 2; i++) {
        int pct = cfg_int(i ? "PLUCKOMP_RIGHT_DEADZONE" : "PLUCKOMP_LEFT_DEADZONE");
        __atomic_store_n(&dead_pct[i], pct < 0 ? 0 : pct > 40 ? 40 : pct, __ATOMIC_RELAXED);
    }
    int axes = cfg_bool("PLUCKOMP_INVERT_RIGHT_X") | (cfg_bool("PLUCKOMP_INVERT_RIGHT_Y") << 1);
    __atomic_store_n(&invert_right, axes, __ATOMIC_RELAXED);
}

#define TRIGGER_DOWN 9830       // of SDL's 0..32767 trigger range, 30%
#define STICK_DIR_AT 16384      // a stick direction bit is set past half deflection on that axis
#define KEY_DIAG 23170          // NPAD_STICK_MAX / sqrt(2): two keys of a stick keep it on the circle

// ---- bindings (input.h): each action's keys and gamepad inputs
// Actions in the menu's order. bit is the action's NpadButton bit: a button's own, or a stick direction's
// (NPAD_STICK_L_DIRS / NPAD_STICK_R_DIRS + left, up, right, down), which the keyboard turns into a stick position.
#define K1(a) ((a) + 1)
#define K2(a, b) (((a) + 1) | (((b) + 1) << 10))
typedef struct { const char *name, *label; uint8_t bit; int32_t key, pad; } Act;
static const Act acts[] = {
    {"A", "A", 0, K2(SDL_SCANCODE_RETURN, SDL_SCANCODE_SPACE), K1(SDL_GAMEPAD_BUTTON_EAST)},
    {"B", "B", 1, K2(SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_ESCAPE), K1(SDL_GAMEPAD_BUTTON_SOUTH)},
    {"X", "X", 2, K1(SDL_SCANCODE_X), K1(SDL_GAMEPAD_BUTTON_NORTH)},
    {"Y", "Y", 3, K1(SDL_SCANCODE_Y), K1(SDL_GAMEPAD_BUTTON_WEST)},
    {"L", "L", 6, K1(SDL_SCANCODE_Q), K1(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)},
    {"R", "R", 7, K1(SDL_SCANCODE_E), K1(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)},
    {"ZL", "ZL", 8, K1(SDL_SCANCODE_1), K1(BIND_PAD_LTRIGGER)},
    {"ZR", "ZR", 9, K1(SDL_SCANCODE_3), K1(BIND_PAD_RTRIGGER)},
    {"PLUS", "+", 10, K2(SDL_SCANCODE_EQUALS, SDL_SCANCODE_KP_PLUS), K1(SDL_GAMEPAD_BUTTON_START)},
    {"MINUS", "-", 11, K2(SDL_SCANCODE_MINUS, SDL_SCANCODE_KP_MINUS), K1(SDL_GAMEPAD_BUTTON_BACK)},
    {"LSTICK", "L STICK CLICK", 4, K1(SDL_SCANCODE_C), K1(SDL_GAMEPAD_BUTTON_LEFT_STICK)},
    {"RSTICK", "R STICK CLICK", 5, K1(SDL_SCANCODE_V), K1(SDL_GAMEPAD_BUTTON_RIGHT_STICK)},
    {"UP", "D-PAD UP", 13, K1(SDL_SCANCODE_UP), K1(SDL_GAMEPAD_BUTTON_DPAD_UP)},
    {"DOWN", "D-PAD DOWN", 15, K1(SDL_SCANCODE_DOWN), K1(SDL_GAMEPAD_BUTTON_DPAD_DOWN)},
    {"LEFT", "D-PAD LEFT", 12, K1(SDL_SCANCODE_LEFT), K1(SDL_GAMEPAD_BUTTON_DPAD_LEFT)},
    {"RIGHT", "D-PAD RIGHT", 14, K1(SDL_SCANCODE_RIGHT), K1(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)},
    {"LS_UP", "L STICK UP", 17, K1(SDL_SCANCODE_W), 0},
    {"LS_DOWN", "L STICK DOWN", 19, K1(SDL_SCANCODE_S), 0},
    {"LS_LEFT", "L STICK LEFT", 16, K1(SDL_SCANCODE_A), 0},
    {"LS_RIGHT", "L STICK RIGHT", 18, K1(SDL_SCANCODE_D), 0},
    {"RS_UP", "R STICK UP", 21, K1(SDL_SCANCODE_I), 0},
    {"RS_DOWN", "R STICK DOWN", 23, K1(SDL_SCANCODE_K), 0},
    {"RS_LEFT", "R STICK LEFT", 20, K1(SDL_SCANCODE_J), 0},
    {"RS_RIGHT", "R STICK RIGHT", 22, K1(SDL_SCANCODE_L), 0},
};
#define ACT_N (int)(sizeof acts / sizeof *acts)
_Static_assert(ACT_N == INPUT_ACTIONS, "input.h INPUT_ACTIONS is not the number of actions");
#define BUTTON_BITS 0xFFFFull   // the NpadButton bits of buttons; above them the stick directions

// The gamepad inputs' names in settings.ini, by SDL_GamepadButton (SDL's own strings name the face buttons by an Xbox
// pad's labels, which the Switch's swap), then the triggers.
static const char *const pad_names[BIND_PAD_CODES] = {
    [SDL_GAMEPAD_BUTTON_SOUTH] = "south", [SDL_GAMEPAD_BUTTON_EAST] = "east", [SDL_GAMEPAD_BUTTON_WEST] = "west",
    [SDL_GAMEPAD_BUTTON_NORTH] = "north", [SDL_GAMEPAD_BUTTON_BACK] = "back", [SDL_GAMEPAD_BUTTON_GUIDE] = "guide",
    [SDL_GAMEPAD_BUTTON_START] = "start", [SDL_GAMEPAD_BUTTON_LEFT_STICK] = "leftstick",
    [SDL_GAMEPAD_BUTTON_RIGHT_STICK] = "rightstick", [SDL_GAMEPAD_BUTTON_LEFT_SHOULDER] = "leftshoulder",
    [SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER] = "rightshoulder", [SDL_GAMEPAD_BUTTON_DPAD_UP] = "dpup",
    [SDL_GAMEPAD_BUTTON_DPAD_DOWN] = "dpdown", [SDL_GAMEPAD_BUTTON_DPAD_LEFT] = "dpleft",
    [SDL_GAMEPAD_BUTTON_DPAD_RIGHT] = "dpright", [SDL_GAMEPAD_BUTTON_MISC1] = "misc1",
    [SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1] = "rightpaddle1", [SDL_GAMEPAD_BUTTON_LEFT_PADDLE1] = "leftpaddle1",
    [SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2] = "rightpaddle2", [SDL_GAMEPAD_BUTTON_LEFT_PADDLE2] = "leftpaddle2",
    [SDL_GAMEPAD_BUTTON_TOUCHPAD] = "touchpad", [SDL_GAMEPAD_BUTTON_MISC2] = "misc2",
    [SDL_GAMEPAD_BUTTON_MISC3] = "misc3", [SDL_GAMEPAD_BUTTON_MISC4] = "misc4", [SDL_GAMEPAD_BUTTON_MISC5] = "misc5",
    [SDL_GAMEPAD_BUTTON_MISC6] = "misc6", [BIND_PAD_LTRIGGER] = "lefttrigger", [BIND_PAD_RTRIGGER] = "righttrigger",
};
_Static_assert(SDL_GAMEPAD_BUTTON_COUNT <= BIND_PAD_LTRIGGER, "SDL has more gamepad buttons than bindings reserve");
// As the menu shows them. The face buttons show the open gamepad's own labels when SDL knows them (face_label).
static const char *const pad_text[BIND_PAD_CODES] = {
    [SDL_GAMEPAD_BUTTON_SOUTH] = "FACE DOWN", [SDL_GAMEPAD_BUTTON_EAST] = "FACE RIGHT",
    [SDL_GAMEPAD_BUTTON_WEST] = "FACE LEFT", [SDL_GAMEPAD_BUTTON_NORTH] = "FACE UP", [SDL_GAMEPAD_BUTTON_BACK] = "BACK",
    [SDL_GAMEPAD_BUTTON_GUIDE] = "GUIDE", [SDL_GAMEPAD_BUTTON_START] = "START",
    [SDL_GAMEPAD_BUTTON_LEFT_STICK] = "L STICK", [SDL_GAMEPAD_BUTTON_RIGHT_STICK] = "R STICK",
    [SDL_GAMEPAD_BUTTON_LEFT_SHOULDER] = "L SHOULDER", [SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER] = "R SHOULDER",
    [SDL_GAMEPAD_BUTTON_DPAD_UP] = "D-PAD UP", [SDL_GAMEPAD_BUTTON_DPAD_DOWN] = "D-PAD DOWN",
    [SDL_GAMEPAD_BUTTON_DPAD_LEFT] = "D-PAD LEFT", [SDL_GAMEPAD_BUTTON_DPAD_RIGHT] = "D-PAD RIGHT",
    [SDL_GAMEPAD_BUTTON_MISC1] = "MISC", [SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1] = "R PADDLE 1",
    [SDL_GAMEPAD_BUTTON_LEFT_PADDLE1] = "L PADDLE 1", [SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2] = "R PADDLE 2",
    [SDL_GAMEPAD_BUTTON_LEFT_PADDLE2] = "L PADDLE 2", [SDL_GAMEPAD_BUTTON_TOUCHPAD] = "TOUCHPAD",
    [SDL_GAMEPAD_BUTTON_MISC2] = "MISC 2", [SDL_GAMEPAD_BUTTON_MISC3] = "MISC 3", [SDL_GAMEPAD_BUTTON_MISC4] = "MISC 4",
    [SDL_GAMEPAD_BUTTON_MISC5] = "MISC 5", [SDL_GAMEPAD_BUTTON_MISC6] = "MISC 6", [BIND_PAD_LTRIGGER] = "L TRIGGER",
    [BIND_PAD_RTRIGGER] = "R TRIGGER",
};
// The open gamepad's SDL_GamepadButtonLabel of each face button (south, east, west, north), 0 (unknown) without one:
// written by the window thread, read by the menu's paint on the present thread.
static volatile int32_t face_label[4];
// The open gamepad's SDL_GamepadType, SDL_GAMEPAD_TYPE_UNKNOWN (0) without one: written and read as face_label is.
static volatile int32_t pad_type;

// Keys whose SDL names hold a ',' (the list separator) or a '#' (settings.ini's comment) have names of our own there.
static const struct { SDL_Scancode sc; const char *name; } key_names[] = {
    {SDL_SCANCODE_COMMA, "Comma"}, {SDL_SCANCODE_NONUSHASH, "Hash"}, {SDL_SCANCODE_KP_COMMA, "Keypad Comma"},
    {SDL_SCANCODE_KP_HASH, "Keypad Hash"},
};

static const char *key_name(int sc) {
    for (size_t i = 0; i < sizeof key_names / sizeof *key_names; i++)
        if ((int)key_names[i].sc == sc) return key_names[i].name;
    return sc > 0 && sc < SDL_SCANCODE_COUNT ? SDL_GetScancodeName((SDL_Scancode)sc) : "";
}

static const char *code_name(int dev, int code) {
    if (dev == BIND_KEY) return key_name(code);
    return code >= 0 && code < BIND_PAD_CODES && pad_names[code] ? pad_names[code] : "";
}

// -1 when name is no key or gamepad input of dev
static int code_of(int dev, const char *name) {
    if (dev == BIND_PAD) {
        for (int i = 0; i < BIND_PAD_CODES; i++)
            if (pad_names[i] && !strcasecmp(pad_names[i], name)) return i;
        return -1;
    }
    for (size_t i = 0; i < sizeof key_names / sizeof *key_names; i++)
        if (!strcasecmp(key_names[i].name, name)) return key_names[i].sc;
    SDL_Scancode sc = SDL_GetScancodeFromName(name);
    return sc == SDL_SCANCODE_UNKNOWN ? -1 : (int)sc;
}

int input_action_count(void) { return ACT_N; }
const char *input_action_label(int a) { return a >= 0 && a < ACT_N ? acts[a].label : ""; }
int input_action_has_pad(int a) { return a >= 0 && a < ACT_N && acts[a].bit < 16; }
int32_t input_bind_default(int a, int dev) {
    return a < 0 || a >= ACT_N ? 0 : dev == BIND_KEY ? acts[a].key : acts[a].pad;
}

const char *input_bind_cfg(int a, int dev) {
    static char names[ACT_N][2][32];   // written once, the same text every time
    if (a < 0 || a >= ACT_N) return "";
    if (!names[a][dev][0])
        snprintf(names[a][dev], sizeof names[a][dev], "PLUCKOMP_%s_%s", dev == BIND_KEY ? "KEY" : "PAD", acts[a].name);
    return names[a][dev];
}

int input_bind_code_ok(int dev, int code) {
    if (dev == BIND_PAD)
        return code >= 0 && code < BIND_PAD_CODES && pad_names[code] && code != SDL_GAMEPAD_BUTTON_GUIDE;
    return code > 0 && code < SDL_SCANCODE_COUNT && code != SDL_SCANCODE_F1 && code != SDL_SCANCODE_F11 &&
           code != SDL_SCANCODE_ESCAPE && *key_name(code);
}

// A settings.ini value: "none", or names separated by commas. 0 and *ok = 0 when it does not parse.
static int32_t bind_parse(int dev, const char *v, int *ok) {
    *ok = 1;
    if (!strcasecmp(v, "none")) return 0;
    int32_t packed = 0;
    int n = 0;
    for (const char *p = v; *p;) {
        const char *e = p + strcspn(p, ",");
        while (p < e && isspace((unsigned char)*p)) p++;
        const char *t = e;
        while (t > p && isspace((unsigned char)t[-1])) t--;
        char name[48];
        int code = -1;
        if (t > p && t - p < (ptrdiff_t)sizeof name) {
            snprintf(name, sizeof name, "%.*s", (int)(t - p), p);
            code = code_of(dev, name);
        }
        if (code < 0 || n == BIND_MAX) {
            *ok = 0;
            return 0;
        }
        packed |= (int32_t)(code + 1) << (10 * n++);
        p = *e ? e + 1 : e;
    }
    if (!n) *ok = 0;
    return packed;
}

int32_t input_bind_get(int a, int dev) {
    if (a < 0 || a >= ACT_N || (dev == BIND_PAD && !input_action_has_pad(a))) return 0;
    const char *v = cfg_get(input_bind_cfg(a, dev));
    int ok = 0;
    int32_t packed = v ? bind_parse(dev, v, &ok) : 0;
    return ok ? packed : input_bind_default(a, dev);
}

static void bind_ini(int dev, int32_t packed, char *buf, size_t cap) {
    size_t len = 0;
    buf[0] = 0;
    for (int k = 0; k < BIND_MAX; k++) {
        int c = bind_code(packed, k);
        if (c >= 0 && len < cap)
            len += (size_t)snprintf(buf + len, cap - len, "%s%s", len ? ", " : "", code_name(dev, c));
    }
    if (!len) snprintf(buf, cap, "none");
}

static void upper(char *s) {
    for (; *s; s++)
        if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 'a' + 'A');
}

static const char *code_text(int dev, int code, char *buf, size_t cap) {
    if (dev == BIND_PAD && code >= SDL_GAMEPAD_BUTTON_SOUTH && code <= SDL_GAMEPAD_BUTTON_NORTH) {
        static const char *const labels[] = {
            [SDL_GAMEPAD_BUTTON_LABEL_A] = "A", [SDL_GAMEPAD_BUTTON_LABEL_B] = "B", [SDL_GAMEPAD_BUTTON_LABEL_X] = "X",
            [SDL_GAMEPAD_BUTTON_LABEL_Y] = "Y", [SDL_GAMEPAD_BUTTON_LABEL_CROSS] = "CROSS",
            [SDL_GAMEPAD_BUTTON_LABEL_CIRCLE] = "CIRCLE", [SDL_GAMEPAD_BUTTON_LABEL_SQUARE] = "SQUARE",
            [SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE] = "TRIANGLE",
        };
        int l = __atomic_load_n(&face_label[code], __ATOMIC_RELAXED);
        if (l > 0 && l < (int)(sizeof labels / sizeof *labels) && labels[l]) return labels[l];
    }
    if (dev == BIND_PAD) return code < BIND_PAD_CODES && pad_text[code] ? pad_text[code] : "?";
    snprintf(buf, cap, "%s", key_name(code));
    upper(buf);
    return buf;
}

const char *input_shoulder_text(void) {
    switch (__atomic_load_n(&pad_type, __ATOMIC_RELAXED)) {
    case SDL_GAMEPAD_TYPE_UNKNOWN: return "Q / E";
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5: return "L1/R1";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "L / R";
    default: return "LB/RB";   // Xbox pads, and SDL's standard layout, which is the Xbox one
    }
}

// The open gamepad's Switch button names, as the game's own hints show them, else the first key bound to action a.
const char *input_button_hint(int a, char *buf, size_t cap) {
    if (__atomic_load_n(&pad_type, __ATOMIC_RELAXED) != SDL_GAMEPAD_TYPE_UNKNOWN) return acts[a].name;
    int c = bind_code(input_bind_get(a, BIND_KEY), 0);
    snprintf(buf, cap, "%s", c > 0 ? SDL_GetScancodeName((SDL_Scancode)c) : acts[a].name);
    return buf;
}

void input_bind_text(int dev, int32_t packed, char *buf, size_t cap, int max_chars) {
    char t[BIND_MAX][48], tmp[48];
    int n = 0;
    for (int k = 0; k < BIND_MAX; k++) {
        int c = bind_code(packed, k);
        if (c >= 0) snprintf(t[n++], sizeof t[0], "%s", code_text(dev, c, tmp, sizeof tmp));
    }
    if (!n) snprintf(buf, cap, "NONE");
    else if (n == 1) snprintf(buf, cap, "%s", t[0]);
    else {
        snprintf(buf, cap, "%s / %s", t[0], t[1]);
        if ((int)strlen(buf) > max_chars) snprintf(buf, cap, "%s +1", t[0]);
    }
    if (max_chars >= 0 && (size_t)max_chars < cap && (int)strlen(buf) > max_chars) buf[max_chars] = 0;
}

void input_bind_value(int a, int dev, int32_t packed, char *v, size_t cap) {
    if (packed == input_bind_default(a, dev)) v[0] = 0;   // the line goes: the default applies again
    else bind_ini(dev, packed, v, cap);
}

// ---- the gamepad (written on the window thread)
static SDL_Gamepad *pad;   // set and cleared under rumble_lock too, which input_rumble reads it under
static PlatMutex rumble_lock = PLAT_MUTEX_INIT;
static void rumble_reset(void);
static SDL_JoystickID pad_id;
static volatile uint64_t pad_held;   // bit per SDL_GamepadButton held; the triggers are read from pad_axis
// Each gamepad input's NpadButton bits (input_apply_bindings): written on the window thread, read by input_poll.
static volatile uint64_t pad_act[BIND_PAD_CODES];
// Buttons that went down since the last input_poll (gamepad and keyboard): a tap that begins and ends between two of
// the game's polls (a key event pair can be milliseconds apart) still shows, for the next LATCH_POLLS polls; Pikmin 4
// reads the controller twice a frame.
#define LATCH_POLLS 2
static volatile uint64_t pressed;
static PlatMutex latch_lock = PLAT_MUTEX_INIT;
static uint64_t latch;      // latch_lock
static int latch_left;      // latch_lock: polls the latch still shows in
// The same presses for input_take_pressed (the PC Settings page's L and R), taken apart from the game's latch.
static volatile uint64_t page_pressed;
static volatile int32_t pad_axis[SDL_GAMEPAD_AXIS_COUNT];

static void pad_clear(void) {
    __atomic_store_n(&pad_held, 0, __ATOMIC_RELAXED);
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++) __atomic_store_n(&pad_axis[i], 0, __ATOMIC_RELAXED);
}

// The open gamepad's whole state, read again: after opening it and when the window gets the focus back.
static void pad_resync(void) {
    if (!pad) return pad_clear();
    uint64_t b = 0;
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
        if (SDL_GetGamepadButton(pad, (SDL_GamepadButton)i)) b |= 1ull << i;
    __atomic_store_n(&pad_held, b, __ATOMIC_RELAXED);
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++)
        __atomic_store_n(&pad_axis[i], SDL_GetGamepadAxis(pad, (SDL_GamepadAxis)i), __ATOMIC_RELAXED);
}

// The mouse camera is opt-in. Gather mouse deltas until the next present so both polls of a frame see
// the same deflection.
static SDL_Window *mouse_window;
static PlatMutex motion_lock = PLAT_MUTEX_INIT;
static struct {
    float dx, dy, mx, my;
    uint64_t frame_ns;
} motion;
static int mouse_enabled;
static int32_t motion_enabled;
static int32_t stick_pct = 100, mouse_pct = 100;

static int sensitivity(const char *name) {
    int v = cfg_int(name);
    return v < 10 ? 10 : v > 400 ? 400 : v;
}

static void camera_release(void) {
    if (mouse_window) SDL_SetWindowRelativeMouseMode(mouse_window, false);
    mouse_window = NULL;
    plat_mutex_lock(&motion_lock);
    memset(&motion, 0, sizeof motion);
    plat_mutex_unlock(&motion_lock);
}

static void camera_frame(uint64_t now) {
    plat_mutex_lock(&motion_lock);
    float dt = motion.frame_ns ? (float)(now - motion.frame_ns) / 1e9f : 1.f / 30;
    float speed = 1.f / (900.f * fmaxf(1.f / 240, fminf(dt, 0.1f)));
    motion.mx = motion.dx * speed;
    motion.my = motion.dy * speed;
    motion.dx = motion.dy = 0;
    motion.frame_ns = now;
    plat_mutex_unlock(&motion_lock);
}

static void camera_stick(int32_t *x, int32_t *y, uint64_t now) {
    float sx = *x / 32767.f, sy = *y / 32767.f;
    plat_mutex_lock(&motion_lock);
    if (motion.frame_ns && now - motion.frame_ns < 100000000ull) {
        sx += motion.mx * mouse_pct / 100;
        sy += motion.my * mouse_pct / 100;
    }
    plat_mutex_unlock(&motion_lock);
    float k = 32767.f / fmaxf(1, sqrtf(sx * sx + sy * sy));
    *x = (int32_t)lrintf(sx * k);
    *y = (int32_t)lrintf(sy * k);
}

void input_apply_camera(void) {
    camera_release();
    mouse_enabled = cfg_bool("PLUCKOMP_MOUSE_CAMERA");
    __atomic_store_n(&motion_enabled, mouse_enabled, __ATOMIC_RELAXED);
    __atomic_store_n(&stick_pct, sensitivity("PLUCKOMP_STICK_SENSITIVITY"), __ATOMIC_RELAXED);
    plat_mutex_lock(&motion_lock);
    mouse_pct = sensitivity("PLUCKOMP_MOUSE_SENSITIVITY");
    plat_mutex_unlock(&motion_lock);
}

static void pad_open(SDL_JoystickID id) {
    if (pad) return;
    SDL_Gamepad *g = SDL_OpenGamepad(id);
    if (!g) {
        rt_log("input: cannot open gamepad %u (%s)", (unsigned)id, SDL_GetError());
        return;
    }
    plat_mutex_lock(&rumble_lock);
    pad = g;
    rumble_reset();
    plat_mutex_unlock(&rumble_lock);
    pad_id = id;
    for (int i = 0; i < 4; i++)
        __atomic_store_n(&face_label[i], (int32_t)SDL_GetGamepadButtonLabel(pad, (SDL_GamepadButton)i),
                         __ATOMIC_RELAXED);
    __atomic_store_n(&pad_type, (int32_t)SDL_GetGamepadType(pad), __ATOMIC_RELAXED);
    rt_log("input: gamepad \"%s\" is the Pro Controller", SDL_GetGamepadName(pad));
    if (gfx_window_focused() || (cfg_bool("PLUCKOMP_BACKGROUND_INPUT") && cfg_bool("PLUCKOMP_ASSUME_FOCUS"))) pad_resync();
}

static void pad_close(SDL_JoystickID id) {
    if (!pad || id != pad_id) return;
    rt_log("input: gamepad \"%s\" disconnected", SDL_GetGamepadName(pad));
    plat_mutex_lock(&rumble_lock);
    SDL_CloseGamepad(pad);
    pad = NULL;
    rumble_reset();
    plat_mutex_unlock(&rumble_lock);
    pad_id = 0;
    for (int i = 0; i < 4; i++) __atomic_store_n(&face_label[i], 0, __ATOMIC_RELAXED);
    __atomic_store_n(&pad_type, SDL_GAMEPAD_TYPE_UNKNOWN, __ATOMIC_RELAXED);
    pad_clear();
    camera_release();
}

// Index 0 follows the first usable controller. Fall back while a preferred slot is missing, and
// re-evaluate on hotplug. A controller that disappears cannot leave a held axis behind.
void input_select_controller(void) {
    int n = 0, index = cfg_int("PLUCKOMP_CONTROLLER");
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    SDL_JoystickID preferred = ids && index > 0 && index <= n ? ids[index - 1] : 0;
    if (pad && preferred && preferred != pad_id) pad_close(pad_id);
    if (preferred && !pad) pad_open(preferred);
    for (int i = 0; ids && i < n && !pad; i++) pad_open(ids[i]);
    SDL_free(ids);
}

int input_selected_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: return e->gaxis.which == pad_id;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: return e->gbutton.which == pad_id;
    default: return 1;
    }
}

// The NpadButton bits of the gamepad inputs in held (a bit per code)
static uint64_t pad_bits(uint64_t held) {
    uint64_t b = 0;
    for (int i = 0; held; i++, held >>= 1)
        if (held & 1) b |= __atomic_load_n(&pad_act[i], __ATOMIC_RELAXED);
    return b;
}

// ---- rumble
// input_rumble comes from ov_hid.c on the SDK's vibration thread, about every 5 ms; SDL_RumbleGamepad may be called
// from any thread, and rumble_lock keeps the gamepad open meanwhile. Each rumble report is a USB or Bluetooth write,
// so a value goes out only when a motor's strength moved by more than RUMBLE_STEP since the last one sent, or to renew
// a running rumble every RUMBLE_RENEW_MS. Each lasts RUMBLE_MS, so the motors stop by themselves when the game stops
// sending (a load, a hang). While another window has the focus and Gamepad in background is off, the motors stay
// still, as the game hears no buttons then either.
#define RUMBLE_MS 250
#define RUMBLE_RENEW_MS 100
#define RUMBLE_STEP 512
#define RUMBLE_PCT_MAX 200
static float rumble_want[2];       // rumble_lock: the game's low and high band amplitudes, 0..1
static uint16_t rumble_sent[2];    // rumble_lock: the low and high frequency motors' strengths last sent
static uint64_t rumble_at;         // rumble_lock: when they were sent (plat_now_ms)
static int rumble_pct = 100;       // rumble_lock: PLUCKOMP_RUMBLE
static int rumble_muted;           // rumble_lock: the window lost the focus without Gamepad in background
static int rumble_failed;          // rumble_lock: the open gamepad has no rumble (logged once)

static uint16_t rumble_strength(float amp, int pct) {
    float a = amp * (float)pct / 100.0f;
    return a >= 1.0f ? 0xffff : a > 0.0f ? (uint16_t)(a * 65535.0f) : 0;
}

// rumble_lock held: sends the motors' strengths now when they changed enough, a running rumble is due for renewal,
// or force.
static void rumble_push(int force) {
    uint16_t v[2] = {0, 0};
    if (pad && !rumble_muted)
        for (int i = 0; i < 2; i++) v[i] = rumble_strength(rumble_want[i], rumble_pct);
    uint64_t now = plat_now_ms();
    int on = v[0] || v[1], was = rumble_sent[0] || rumble_sent[1];
    int moved = abs((int)v[0] - rumble_sent[0]) > RUMBLE_STEP || abs((int)v[1] - rumble_sent[1]) > RUMBLE_STEP;
    if (!force && !moved && (on ? now - rumble_at < RUMBLE_RENEW_MS : !was)) return;
    rumble_sent[0] = v[0], rumble_sent[1] = v[1];
    rumble_at = now;
    if (!pad || rumble_failed) return;
    if (!SDL_RumbleGamepad(pad, v[0], v[1], RUMBLE_MS)) {
        rumble_failed = 1;
        rt_log("input: gamepad \"%s\" cannot rumble (%s)", SDL_GetGamepadName(pad), SDL_GetError());
    } else if (on) {
        static int logged;
        if (!logged++) rt_log("input: first rumble, low %u high %u of 65535", v[0], v[1]);
    }
}

// rumble_lock held: a gamepad was opened or closed, so nothing has been sent to the one now open
static void rumble_reset(void) {
    rumble_sent[0] = rumble_sent[1] = 0;
    rumble_failed = 0;
}

void input_rumble(float low, float high) {
    plat_mutex_lock(&rumble_lock);
    rumble_want[0] = low;
    rumble_want[1] = high;
    rumble_push(0);
    plat_mutex_unlock(&rumble_lock);
}

void input_apply_rumble(void) {
    int pct = cfg_int("PLUCKOMP_RUMBLE");
    pct = pct < 0 ? 0 : pct > RUMBLE_PCT_MAX ? RUMBLE_PCT_MAX : pct;
    plat_mutex_lock(&rumble_lock);
    rumble_pct = pct;
    rumble_push(1);
    plat_mutex_unlock(&rumble_lock);
    rt_log("input: rumble %d%%", pct);
}

static void rumble_mute(int on) {
    plat_mutex_lock(&rumble_lock);
    rumble_muted = on;
    rumble_push(1);
    plat_mutex_unlock(&rumble_lock);
}

// ---- the keyboard (written on the window thread; the default map is in docs/building.md)
static uint8_t key_down[SDL_SCANCODE_COUNT];   // window thread only
static uint32_t key_act[SDL_SCANCODE_COUNT];   // window thread only: each key's NpadButton bits (input_apply_bindings)
static volatile uint64_t key_buttons;
static volatile int32_t key_stick[4];          // lx, ly, rx, ry

// A stick from its four direction bits (left, up, right, down from bit 0 of d)
static void key_axes(uint32_t d, int32_t *x, int32_t *y) {
    int dx = (int)(d >> 2 & 1) - (int)(d & 1), dy = (int)(d >> 1 & 1) - (int)(d >> 3 & 1);
    int32_t m = dx && dy ? KEY_DIAG : NPAD_STICK_MAX;
    *x = dx * m;
    *y = dy * m;
}

static void keys_publish(void) {
    uint32_t m = 0;
    for (int s = 0; s < SDL_SCANCODE_COUNT; s++)
        if (key_down[s]) m |= key_act[s];
    int32_t v[4];
    key_axes(m >> 16 & 15, &v[0], &v[1]);
    key_axes(m >> 20 & 15, &v[2], &v[3]);
    __atomic_store_n(&key_buttons, m & BUTTON_BITS, __ATOMIC_RELAXED);
    for (int i = 0; i < 4; i++) __atomic_store_n(&key_stick[i], v[i], __ATOMIC_RELAXED);
}

uint64_t input_event_buttons(const SDL_Event *e) {
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode > 0 && e->key.scancode < SDL_SCANCODE_COUNT)
        return key_act[e->key.scancode];
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e->gbutton.button < SDL_GAMEPAD_BUTTON_COUNT)
        return __atomic_load_n(&pad_act[e->gbutton.button], __ATOMIC_RELAXED);
    return 0;
}

void input_apply_bindings(void) {
    uint64_t pa[BIND_PAD_CODES] = {0};
    memset(key_act, 0, sizeof key_act);
    int changed = 0;
    for (int a = 0; a < ACT_N; a++)
        for (int dev = BIND_KEY; dev <= BIND_PAD; dev++) {
            if (dev == BIND_PAD && !input_action_has_pad(a)) continue;
            const char *v = cfg_get(input_bind_cfg(a, dev));
            int ok = 0;
            if (v) bind_parse(dev, v, &ok);
            if (v && !ok) rt_log("input: %s=%s is not a binding (key or gamepad names separated by commas, or none); "
                                 "the default stays", input_bind_cfg(a, dev), v);
            int32_t packed = input_bind_get(a, dev);
            changed += packed != input_bind_default(a, dev);
            for (int k = 0; k < BIND_MAX; k++) {
                int c = bind_code(packed, k);
                if (c < 0) continue;
                if (dev == BIND_KEY && c < SDL_SCANCODE_COUNT) key_act[c] |= 1u << acts[a].bit;
                if (dev == BIND_PAD && c < BIND_PAD_CODES) pa[c] |= 1ull << acts[a].bit;
            }
        }
    for (int i = 0; i < BIND_PAD_CODES; i++) __atomic_store_n(&pad_act[i], pa[i], __ATOMIC_RELAXED);
    keys_publish();
    rt_log("input: bindings in effect, %d changed from the defaults", changed);
}

// ---- SDL (window thread)
// PLUCKOMP_BACKGROUND_INPUT: 1 lets SDL deliver gamepad events while the window is in the background. SDL drops them
// there by default; its SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS may be set at any time, so the menu's Apply calls
// this too. The game hears the presses only while it runs out of focus, which PLUCKOMP_ASSUME_FOCUS=1 (the default)
// gives.
static volatile int32_t background;
void input_apply_background(void) {
    int on = cfg_bool("PLUCKOMP_BACKGROUND_INPUT") && cfg_bool("PLUCKOMP_ASSUME_FOCUS");
    plat_xchg32(&background, on);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, on ? "1" : "0");
    rt_log("input: gamepad %s while the window is in the background", on ? "read" : "ignored");
}

void input_sdl_init(void) {
    input_apply_bindings();
    input_apply_rumble();
    input_apply_sticks();
    input_apply_camera();
    input_apply_background();   // before the gamepad subsystem, for joystick back ends that read it once at init
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        rt_log("input: SDL gamepad init failed (%s); keyboard only", SDL_GetError());
        return;
    }
    // SDL_EVENT_GAMEPAD_ADDED follows for the gamepads already connected
    int n = 0;
    SDL_free(SDL_GetGamepads(&n));
    rt_log("input: SDL gamepads, %d connected; keyboard while the window has the focus", n);
}

void input_sdl_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED: input_select_controller(); break;
    case SDL_EVENT_GAMEPAD_REMOVED: pad_close(e->gdevice.which); input_select_controller(); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (mouse_enabled && e->button.button == SDL_BUTTON_RIGHT) {
            SDL_Window *win = SDL_GetWindowFromID(e->button.windowID);
            if (win && SDL_GetKeyboardFocus() == win && SDL_SetWindowRelativeMouseMode(win, true)) mouse_window = win;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e->button.button == SDL_BUTTON_RIGHT) camera_release();
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (mouse_window) {
            plat_mutex_lock(&motion_lock);
            motion.dx += e->motion.xrel;
            motion.dy -= e->motion.yrel;
            plat_mutex_unlock(&motion_lock);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (pad && e->gbutton.which == pad_id && e->gbutton.button < SDL_GAMEPAD_BUTTON_COUNT) {
            uint64_t bit = 1ull << e->gbutton.button;
            if (e->gbutton.down) {
                __atomic_or_fetch(&pad_held, bit, __ATOMIC_RELAXED);
                __atomic_or_fetch(&pressed, pad_bits(bit), __ATOMIC_RELAXED);
                __atomic_or_fetch(&page_pressed, pad_bits(bit), __ATOMIC_RELAXED);
            }
            else __atomic_and_fetch(&pad_held, ~bit, __ATOMIC_RELAXED);
        }
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (pad && e->gaxis.which == pad_id && e->gaxis.axis < SDL_GAMEPAD_AXIS_COUNT)
            __atomic_store_n(&pad_axis[e->gaxis.axis], e->gaxis.value, __ATOMIC_RELAXED);
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (e->key.repeat || e->key.scancode <= 0 || e->key.scancode >= SDL_SCANCODE_COUNT) break;
        key_down[e->key.scancode] = e->type == SDL_EVENT_KEY_DOWN;
        if (e->type == SDL_EVENT_KEY_DOWN) {
            __atomic_or_fetch(&pressed, key_act[e->key.scancode] & BUTTON_BITS, __ATOMIC_RELAXED);
            __atomic_or_fetch(&page_pressed, key_act[e->key.scancode] & BUTTON_BITS, __ATOMIC_RELAXED);
        }
        keys_publish();
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:   // the key-ups (and without background input the button releases) go elsewhere
        input_release(background);
        rumble_mute(!background);
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        pad_resync();
        rumble_mute(0);
        break;
    }
}

void input_release(int resync) {
    camera_release();
    plat_mutex_lock(&latch_lock);
    latch = latch_left = 0;
    __atomic_store_n(&pressed, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&page_pressed, 0, __ATOMIC_RELAXED);
    plat_mutex_unlock(&latch_lock);
    memset(key_down, 0, sizeof key_down);
    keys_publish();
    if (resync) pad_resync();
    else pad_clear();
}

// ---- the input script
typedef struct {
    uint64_t first, last, buttons;
    int timed, on;           // first and last are microseconds of frame_exact_us, not presents; on: under way
    int level;               // or, when not 0, presents since this level began (measure_age)
    int has_stick[2], key;   // key: KEY='s scancode, 0 for none
    int32_t stick[2][2];
    char *text, *shot;       // shot: SHOT='s name
} ScriptLine;
static ScriptLine *script;
static int script_n;
static volatile uint64_t frame;   // the game's latest present

static const struct { const char *name; uint64_t bit; } script_names[] = {
    {"A", NPAD_A}, {"B", NPAD_B}, {"X", NPAD_X}, {"Y", NPAD_Y}, {"L", NPAD_L}, {"R", NPAD_R}, {"ZL", NPAD_ZL},
    {"ZR", NPAD_ZR}, {"PLUS", NPAD_PLUS}, {"MINUS", NPAD_MINUS}, {"LSTICK", NPAD_STICK_L}, {"RSTICK", NPAD_STICK_R},
    {"UP", NPAD_UP}, {"DOWN", NPAD_DOWN}, {"LEFT", NPAD_LEFT}, {"RIGHT", NPAD_RIGHT},
};

// n is the present, us the game time of a run with PLUCKOMP_FPS_EXACT (frame_rate.c), -1 before it starts. The lines of
// a level need PLUCKOMP_MEASURE (measure.c).
static int script_active(const ScriptLine *l, uint64_t n, int64_t us) {
    if (l->level) {
        uint64_t age = measure_level() == l->level ? measure_age(l->level) : 0;
        return age >= l->first && age <= l->last;
    }
    if (l->timed) return us >= 0 && (uint64_t)us >= l->first && (uint64_t)us < l->last;
    return n >= l->first && n <= l->last;
}

static int32_t script_axis(double v) {
    if (v < -1) v = -1;
    if (v > 1) v = 1;
    return (int32_t)lrint(v * NPAD_STICK_MAX);
}

static void script_token(ScriptLine *l, const char *tok, const char *path, int ln) {
    for (size_t i = 0; i < sizeof script_names / sizeof *script_names; i++)
        if (!strcmp(tok, script_names[i].name)) {
            l->buttons |= script_names[i].bit;
            return;
        }
    double x, y;
    char end;
    if ((tok[0] == 'L' || tok[0] == 'R') && tok[1] == 'S' && tok[2] == '=' &&
        sscanf(tok + 3, "%lf,%lf%c", &x, &y, &end) == 2) {
        int s = tok[0] == 'R';
        l->has_stick[s] = 1;
        l->stick[s][0] = script_axis(x);
        l->stick[s][1] = script_axis(y);
        return;
    }
    if (!strncmp(tok, "KEY=", 4)) {
        l->key = SDL_GetScancodeFromName(tok + 4);
        if (l->key <= 0) rt_fatal("input: %s line %d: \"%s\" is not an SDL key name", path, ln, tok + 4);
        return;
    }
    if (!strncmp(tok, "SHOT=", 5) && tok[5]) {
        l->shot = strdup(tok + 5);
        return;
    }
    rt_fatal("input: %s line %d: unknown input \"%s\"", path, ln, tok);
}

void input_script_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) rt_fatal("input: cannot open the input script %s", path);
    char buf[512];
    int ln = 0, cap = 0;
    while (fgets(buf, sizeof buf, f)) {
        ln++;
        char *hash = strchr(buf, '#');
        if (hash) *hash = 0;
        buf[strcspn(buf, "\r\n")] = 0;
        char *p = buf + strspn(buf, " \t");
        if (!*p) continue;
        ScriptLine l = {0};
        char *end;
        if (*p == '@') {   // @FROM-TO: seconds of game time
            l.timed = 1;
            double from = strtod(p + 1, &end), to = *end == '-' ? strtod(end + 1, &end) : -1;
            if (from < 0 || to <= from) rt_fatal("input: %s line %d: expected @FROM-TO in seconds", path, ln);
            l.first = (uint64_t)llrint(from * 1e6), l.last = (uint64_t)llrint(to * 1e6);
        } else {
            l.first = strtoull(p, &end, 10);
            if (end == p || !l.first) rt_fatal("input: %s line %d: expected a present number from 1", path, ln);
            if (*end == '+') {   // LEVEL+FIRST[-LAST]: frames since a level began
                l.level = (int)l.first;
                p = end + 1;
                l.first = strtoull(p, &end, 10);
                if (end == p || !l.first) rt_fatal("input: %s line %d: expected a frame from 1", path, ln);
            }
            l.last = l.first;
            if (*end == '-') {
                p = end + 1;
                l.last = strtoull(p, &end, 10);
                if (end == p || l.last < l.first) rt_fatal("input: %s line %d: bad present range", path, ln);
            }
        }
        if (*end != ' ' && *end != '\t') rt_fatal("input: %s line %d: expected inputs after the presents", path, ln);
        l.text = strdup(end + strspn(end, " \t"));
        for (char *t = end + strspn(end, " \t"); *t; t += strspn(t, " \t")) {
            char *e = t + strcspn(t, " \t");
            char c = *e;
            *e = 0;
            script_token(&l, t, path, ln);
            if (!c) break;
            t = e + 1;
        }
        if (script_n == cap) {
            cap = cap ? cap * 2 : 16;
            script = realloc(script, (size_t)cap * sizeof *script);
            if (!script) rt_fatal("input: out of memory");
        }
        script[script_n++] = l;
    }
    fclose(f);
    rt_log("input: script %s, %d entries", path, script_n);
}

// A script key's press or release, queued for the window thread as SDL's own keyboard events are
static void script_key(int scancode, int down) {
    SDL_Event e = {.key = {.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP, .timestamp = SDL_GetTicksNS(),
                           .scancode = (SDL_Scancode)scancode, .down = down != 0}};
    e.key.key = SDL_GetKeyFromScancode(e.key.scancode, SDL_KMOD_NONE, false);
    if (!SDL_PushEvent(&e)) rt_log("input: script key %s not queued: %s", SDL_GetScancodeName(e.key.scancode), SDL_GetError());
}

static void script_shot(const ScriptLine *l) {
    const char *dir = cfg_get("PLUCKOMP_SHOTS_DIR");
    char path[1024];
    snprintf(path, sizeof path, "%s%s%s.png", dir ? dir : "", dir ? "/" : "", l->shot);
    if (gfx_present_shot_pending()) rt_log("input: script shot %s skipped: the last one is not saved yet", path);
    else gfx_present_shot(path);
}

void input_frame(uint64_t n) {
    if (__atomic_load_n(&motion_enabled, __ATOMIC_RELAXED)) camera_frame(plat_now_ns());
    __atomic_store_n(&frame, n, __ATOMIC_RELAXED);
    for (int i = 0; i < script_n; i++) {
        ScriptLine *l = &script[i];
        if (l->timed || l->level) {
            int on = script_active(l, n, frame_exact_us()), was = l->on;
            l->on = on;
            if (on && !was) {
                if (l->timed) rt_log("input: script at %.3f s, present %llu: %s", (double)frame_exact_us() / 1e6, (unsigned long long)n, l->text);
                else rt_log("input: script level %d frame %llu, present %llu: %s", l->level, (unsigned long long)measure_age(l->level), (unsigned long long)n, l->text);
                if (l->shot) script_shot(l);
            }
            if (l->key && on != was) script_key(l->key, on);
            continue;
        }
        if (l->first == n) rt_log("input: script present %llu: %s", (unsigned long long)n, l->text);
        if (l->key && l->first == n) script_key(l->key, 1);
        if (l->key && l->last + 1 == n) script_key(l->key, 0);
        if (l->shot && l->first == n) script_shot(l);
    }
}

// ---- the merged state
static void stick_dirs(int32_t x, int32_t y, uint64_t base, uint64_t *b) {
    if (x < -STICK_DIR_AT) *b |= base << 0;
    if (y > STICK_DIR_AT) *b |= base << 1;
    if (x > STICK_DIR_AT) *b |= base << 2;
    if (y < -STICK_DIR_AT) *b |= base << 3;
}

// SDL's axis pair (+y down, -32768..32767) to nn::hid's (+y up, within the circle of NPAD_STICK_MAX)
static void pad_stick(int ax, int ay, int32_t *x, int32_t *y) {
    float fx = __atomic_load_n(&pad_axis[ax], __ATOMIC_RELAXED) / 32767.0f;
    float fy = -__atomic_load_n(&pad_axis[ay], __ATOMIC_RELAXED) / 32767.0f;
    float m = sqrtf(fx * fx + fy * fy);
    float dead = __atomic_load_n(&dead_pct[ax == SDL_GAMEPAD_AXIS_RIGHTX], __ATOMIC_RELAXED) / 100.0f;
    if (m <= dead) {
        *x = *y = 0;
        return;
    }
    float k = (fminf(m, 1.0f) - dead) / (1.0f - dead) / m;
    *x = (int32_t)lrintf(fx * k * NPAD_STICK_MAX);
    *y = (int32_t)lrintf(fy * k * NPAD_STICK_MAX);
}

uint64_t input_take_pressed(uint64_t mask) {
    return __atomic_fetch_and(&page_pressed, ~mask, __ATOMIC_RELAXED) & mask;
}

void input_poll(InputState *out) {
    uint64_t held = __atomic_load_n(&pad_held, __ATOMIC_RELAXED);
    if (__atomic_load_n(&pad_axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER], __ATOMIC_RELAXED) > TRIGGER_DOWN)
        held |= 1ull << BIND_PAD_LTRIGGER;
    if (__atomic_load_n(&pad_axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER], __ATOMIC_RELAXED) > TRIGGER_DOWN)
        held |= 1ull << BIND_PAD_RTRIGGER;
    uint64_t b = pad_bits(held) | __atomic_load_n(&key_buttons, __ATOMIC_RELAXED);
    plat_mutex_lock(&latch_lock);
    uint64_t p = __atomic_exchange_n(&pressed, 0, __ATOMIC_RELAXED);
    if (p) latch |= p, latch_left = LATCH_POLLS;
    b |= latch;
    if (latch_left && !--latch_left) latch = 0;
    plat_mutex_unlock(&latch_lock);
    int32_t s[2][2];
    pad_stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, &s[0][0], &s[0][1]);
    pad_stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, &s[1][0], &s[1][1]);
    int pct = __atomic_load_n(&stick_pct, __ATOMIC_RELAXED);
    if (pct != 100) {
        s[1][0] = s[1][0] * pct / 100;
        s[1][1] = s[1][1] * pct / 100;
    }
    for (int i = 0; i < 2; i++)
        if (!s[i][0] && !s[i][1]) {   // the keyboard's when the gamepad's stick rests
            s[i][0] = __atomic_load_n(&key_stick[i * 2], __ATOMIC_RELAXED);
            s[i][1] = __atomic_load_n(&key_stick[i * 2 + 1], __ATOMIC_RELAXED);
        }
    if (pct != 100 || __atomic_load_n(&motion_enabled, __ATOMIC_RELAXED))
        camera_stick(&s[1][0], &s[1][1], plat_now_ns());
    int axes = __atomic_load_n(&invert_right, __ATOMIC_RELAXED);
    if (axes & 1) s[1][0] = -s[1][0];
    if (axes & 2) s[1][1] = -s[1][1];
    uint64_t n = __atomic_load_n(&frame, __ATOMIC_RELAXED);
    int64_t us = frame_exact_us();
    for (int i = 0; i < script_n; i++) {
        const ScriptLine *l = &script[i];
        if (!script_active(l, n, us)) continue;
        b |= l->buttons;
        for (int k = 0; k < 2; k++)
            if (l->has_stick[k]) s[k][0] = l->stick[k][0], s[k][1] = l->stick[k][1];
    }
    stick_dirs(s[0][0], s[0][1], NPAD_STICK_L_DIRS, &b);
    stick_dirs(s[1][0], s[1][1], NPAD_STICK_R_DIRS, &b);
    *out = (InputState){b, s[0][0], s[0][1], s[1][0], s[1][1]};
}
