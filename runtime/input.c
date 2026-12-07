// Host input for the connected controller: an SDL3 gamepad, the keyboard and an input script, merged into one Switch
// npad state (input.h). ov_hid.c reads it in its GetNpadState overrides, on the game's threads.
//
// The gamepad and the keyboard come from the window's SDL events (gfx_window_sdl.c, window thread), which store them
// in atomics; input_poll reads those from any thread, so the window thread never waits on the game and the reverse.
// One gamepad is open at a time, the first SDL reports; when it goes the next one connected takes its place.
//
// The gamepad's face buttons go by position, as on a Switch controller: A is the east button, B south, X north, Y
// west, whatever the pad prints on them (an Xbox pad's B is the Switch's A). ZL and ZR are the triggers, pressed past
// TRIGGER_DOWN. Sticks get a radial dead zone (STICK_DEAD) and are rescaled beyond it to nn::hid's range; +y is up.
//
// The keyboard map is in docs/building.md (Input). Keys count only while the window has the focus: losing it lets go
// of every key, and of every gamepad button and stick too unless PLUCKOMP_BACKGROUND_INPUT=1 (the Game tab's Gamepad
// in background row) keeps the gamepad working while another window has the focus (issue 15). Regaining the focus
// reads the gamepad's state again. The keyboard stays the focused window's: reading it in the background would take a
// system-wide hook.
//
// The input script (--input-script FILE) is for headless runs: it presses buttons on given presents, so a run with
// --frames N is the same every time. One entry per line, '#' starts a comment:
//   FIRST[-LAST] NAME...    hold NAMEs from present FIRST through LAST (FIRST alone: that one present)
// NAMEs: A B X Y L R ZL ZR PLUS MINUS LSTICK RSTICK (the stick clicks) UP DOWN LEFT RIGHT (the d-pad), and
// LS=x,y / RS=x,y for a stick position, x and y in -1..1 (+y up). Overlapping entries add up; a stick position from the
// script wins over the gamepad's and the keyboard's.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"

#define STICK_DEAD 0.10f        // of full deflection
#define TRIGGER_DOWN 9830       // of SDL's 0..32767 trigger range, 30%
#define STICK_DIR_AT 16384      // a stick direction bit is set past half deflection on that axis
#define KEY_DIAG 23170          // NPAD_STICK_MAX / sqrt(2): two keys of a stick keep it on the circle

// ---- the gamepad (written on the window thread)
static SDL_Gamepad *pad;
static SDL_JoystickID pad_id;
static volatile uint64_t pad_buttons;
// Buttons that went down since the last input_poll (gamepad and keyboard): a tap that begins and ends between two of
// the game's polls (a key event pair can be milliseconds apart) still shows, for the next LATCH_POLLS polls; Pikmin 4
// reads the controller twice a frame.
#define LATCH_POLLS 2
static volatile uint64_t pressed;
static PlatMutex latch_lock = PLAT_MUTEX_INIT;
static uint64_t latch;      // latch_lock
static int latch_left;      // latch_lock: polls the latch still shows in
static volatile int32_t pad_axis[SDL_GAMEPAD_AXIS_COUNT];

static uint64_t pad_bit(int b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_EAST: return NPAD_A;
    case SDL_GAMEPAD_BUTTON_SOUTH: return NPAD_B;
    case SDL_GAMEPAD_BUTTON_NORTH: return NPAD_X;
    case SDL_GAMEPAD_BUTTON_WEST: return NPAD_Y;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return NPAD_STICK_L;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return NPAD_STICK_R;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return NPAD_L;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return NPAD_R;
    case SDL_GAMEPAD_BUTTON_START: return NPAD_PLUS;
    case SDL_GAMEPAD_BUTTON_BACK: return NPAD_MINUS;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return NPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return NPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return NPAD_RIGHT;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return NPAD_DOWN;
    }
    return 0;
}

static void pad_clear(void) {
    __atomic_store_n(&pad_buttons, 0, __ATOMIC_RELAXED);
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++) __atomic_store_n(&pad_axis[i], 0, __ATOMIC_RELAXED);
}

// The open gamepad's whole state, read again: after opening it and when the window gets the focus back.
static void pad_resync(void) {
    if (!pad) return pad_clear();
    uint64_t b = 0;
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
        if (SDL_GetGamepadButton(pad, (SDL_GamepadButton)i)) b |= pad_bit(i);
    __atomic_store_n(&pad_buttons, b, __ATOMIC_RELAXED);
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++)
        __atomic_store_n(&pad_axis[i], SDL_GetGamepadAxis(pad, (SDL_GamepadAxis)i), __ATOMIC_RELAXED);
}

static void pad_open(SDL_JoystickID id) {
    if (pad) return;
    pad = SDL_OpenGamepad(id);
    if (!pad) {
        rt_log("input: cannot open gamepad %u (%s)", (unsigned)id, SDL_GetError());
        return;
    }
    pad_id = id;
    rt_log("input: gamepad \"%s\" is the Pro Controller", SDL_GetGamepadName(pad));
    pad_resync();
}

static void pad_close(SDL_JoystickID id) {
    if (!pad || id != pad_id) return;
    rt_log("input: gamepad \"%s\" disconnected", SDL_GetGamepadName(pad));
    SDL_CloseGamepad(pad);
    pad = NULL;
    pad_id = 0;
    pad_clear();
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);   // the next one connected takes its place
    for (int i = 0; ids && i < n && !pad; i++) pad_open(ids[i]);
    SDL_free(ids);
}

// ---- the keyboard (written on the window thread; map in docs/building.md)
static uint8_t key_down[SDL_SCANCODE_COUNT];   // window thread only
static volatile uint64_t key_buttons;
static volatile int32_t key_stick[4];          // lx, ly, rx, ry

static uint64_t key_bit(SDL_Scancode s) {
    switch (s) {
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_SPACE: return NPAD_A;
    case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_ESCAPE: return NPAD_B;
    case SDL_SCANCODE_X: return NPAD_X;
    case SDL_SCANCODE_Y: return NPAD_Y;
    case SDL_SCANCODE_Q: return NPAD_L;
    case SDL_SCANCODE_E: return NPAD_R;
    case SDL_SCANCODE_1: return NPAD_ZL;
    case SDL_SCANCODE_3: return NPAD_ZR;
    case SDL_SCANCODE_C: return NPAD_STICK_L;
    case SDL_SCANCODE_V: return NPAD_STICK_R;
    case SDL_SCANCODE_EQUALS: case SDL_SCANCODE_KP_PLUS: return NPAD_PLUS;
    case SDL_SCANCODE_MINUS: case SDL_SCANCODE_KP_MINUS: return NPAD_MINUS;
    case SDL_SCANCODE_LEFT: return NPAD_LEFT;
    case SDL_SCANCODE_UP: return NPAD_UP;
    case SDL_SCANCODE_RIGHT: return NPAD_RIGHT;
    case SDL_SCANCODE_DOWN: return NPAD_DOWN;
    default: return 0;
    }
}

static void key_axes(SDL_Scancode left, SDL_Scancode right, SDL_Scancode down, SDL_Scancode up, int32_t *x, int32_t *y) {
    int dx = key_down[right] - key_down[left], dy = key_down[up] - key_down[down];
    int32_t m = dx && dy ? KEY_DIAG : NPAD_STICK_MAX;
    *x = dx * m;
    *y = dy * m;
}

static void keys_publish(void) {
    uint64_t b = 0;
    for (int s = 0; s < SDL_SCANCODE_COUNT; s++)
        if (key_down[s]) b |= key_bit((SDL_Scancode)s);
    int32_t v[4];
    key_axes(SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_S, SDL_SCANCODE_W, &v[0], &v[1]);
    key_axes(SDL_SCANCODE_J, SDL_SCANCODE_L, SDL_SCANCODE_K, SDL_SCANCODE_I, &v[2], &v[3]);
    __atomic_store_n(&key_buttons, b, __ATOMIC_RELAXED);
    for (int i = 0; i < 4; i++) __atomic_store_n(&key_stick[i], v[i], __ATOMIC_RELAXED);
}

// ---- SDL (window thread)
// PLUCKOMP_BACKGROUND_INPUT: 1 lets SDL deliver gamepad events while the window is in the background. SDL drops them
// there by default; its SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS may be set at any time, so the menu's Apply calls
// this too. The game hears the presses only while it runs out of focus, which PLUCKOMP_ASSUME_FOCUS=1 (the default)
// gives.
static volatile int32_t background;
void input_apply_background(void) {
    int on = cfg_bool("PLUCKOMP_BACKGROUND_INPUT");
    plat_xchg32(&background, on);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, on ? "1" : "0");
    rt_log("input: gamepad %s while the window is in the background", on ? "read" : "ignored");
}

void input_sdl_init(void) {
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
    case SDL_EVENT_GAMEPAD_ADDED: pad_open(e->gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED: pad_close(e->gdevice.which); break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (pad && e->gbutton.which == pad_id) {
            uint64_t bit = pad_bit(e->gbutton.button);
            if (e->gbutton.down) {
                __atomic_or_fetch(&pad_buttons, bit, __ATOMIC_RELAXED);
                __atomic_or_fetch(&pressed, bit, __ATOMIC_RELAXED);
            }
            else __atomic_and_fetch(&pad_buttons, ~bit, __ATOMIC_RELAXED);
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
        if (e->type == SDL_EVENT_KEY_DOWN) __atomic_or_fetch(&pressed, key_bit(e->key.scancode), __ATOMIC_RELAXED);
        keys_publish();
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:   // the key-ups (and without background input the button releases) go elsewhere
        input_release(background);
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        pad_resync();
        break;
    }
}

void input_release(int resync) {
    memset(key_down, 0, sizeof key_down);
    keys_publish();
    if (resync) pad_resync();
    else pad_clear();
}

// ---- the input script
typedef struct { uint64_t first, last, buttons; int has_stick[2]; int32_t stick[2][2]; char *text; } ScriptLine;
static ScriptLine *script;
static int script_n;
static volatile uint64_t frame;   // the game's latest present

static const struct { const char *name; uint64_t bit; } script_names[] = {
    {"A", NPAD_A}, {"B", NPAD_B}, {"X", NPAD_X}, {"Y", NPAD_Y}, {"L", NPAD_L}, {"R", NPAD_R}, {"ZL", NPAD_ZL},
    {"ZR", NPAD_ZR}, {"PLUS", NPAD_PLUS}, {"MINUS", NPAD_MINUS}, {"LSTICK", NPAD_STICK_L}, {"RSTICK", NPAD_STICK_R},
    {"UP", NPAD_UP}, {"DOWN", NPAD_DOWN}, {"LEFT", NPAD_LEFT}, {"RIGHT", NPAD_RIGHT},
};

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
        l.first = strtoull(p, &end, 10);
        if (end == p || !l.first) rt_fatal("input: %s line %d: expected a present number from 1", path, ln);
        l.last = l.first;
        if (*end == '-') {
            p = end + 1;
            l.last = strtoull(p, &end, 10);
            if (end == p || l.last < l.first) rt_fatal("input: %s line %d: bad present range", path, ln);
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

void input_frame(uint64_t n) {
    __atomic_store_n(&frame, n, __ATOMIC_RELAXED);
    for (int i = 0; i < script_n; i++)
        if (script[i].first == n) rt_log("input: script present %llu: %s", (unsigned long long)n, script[i].text);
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
    if (m <= STICK_DEAD) {
        *x = *y = 0;
        return;
    }
    float k = (fminf(m, 1.0f) - STICK_DEAD) / (1.0f - STICK_DEAD) / m;
    *x = (int32_t)lrintf(fx * k * NPAD_STICK_MAX);
    *y = (int32_t)lrintf(fy * k * NPAD_STICK_MAX);
}

void input_poll(InputState *out) {
    uint64_t b = __atomic_load_n(&pad_buttons, __ATOMIC_RELAXED) | __atomic_load_n(&key_buttons, __ATOMIC_RELAXED);
    plat_mutex_lock(&latch_lock);
    uint64_t p = __atomic_exchange_n(&pressed, 0, __ATOMIC_RELAXED);
    if (p) latch |= p, latch_left = LATCH_POLLS;
    b |= latch;
    if (latch_left && !--latch_left) latch = 0;
    plat_mutex_unlock(&latch_lock);
    if (__atomic_load_n(&pad_axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER], __ATOMIC_RELAXED) > TRIGGER_DOWN) b |= NPAD_ZL;
    if (__atomic_load_n(&pad_axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER], __ATOMIC_RELAXED) > TRIGGER_DOWN) b |= NPAD_ZR;
    int32_t s[2][2];
    pad_stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, &s[0][0], &s[0][1]);
    pad_stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, &s[1][0], &s[1][1]);
    for (int i = 0; i < 2; i++)
        if (!s[i][0] && !s[i][1]) {   // the keyboard's when the gamepad's stick rests
            s[i][0] = __atomic_load_n(&key_stick[i * 2], __ATOMIC_RELAXED);
            s[i][1] = __atomic_load_n(&key_stick[i * 2 + 1], __ATOMIC_RELAXED);
        }
    uint64_t n = __atomic_load_n(&frame, __ATOMIC_RELAXED);
    for (int i = 0; i < script_n; i++) {
        const ScriptLine *l = &script[i];
        if (n < l->first || n > l->last) continue;
        b |= l->buttons;
        for (int k = 0; k < 2; k++)
            if (l->has_stick[k]) s[k][0] = l->stick[k][0], s[k][1] = l->stick[k][1];
    }
    stick_dirs(s[0][0], s[0][1], NPAD_STICK_L_DIRS, &b);
    stick_dirs(s[1][0], s[1][1], NPAD_STICK_R_DIRS, &b);
    *out = (InputState){b, s[0][0], s[0][1], s[1][0], s[1][1]};
}
