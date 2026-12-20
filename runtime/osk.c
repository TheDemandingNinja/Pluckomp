// The software keyboard: a panel over the game picture where the player types the text nn::swkbd::ShowKeyboard asks
// for (swkbd.c; Pikmin 4 asks for the player's name). It stands in for the Switch's keyboard applet, which takes the
// screen until the player confirms or cancels: text_entry_run (swkbd.h) opens the panel and blocks the guest thread
// that called until then. The game keeps running and presenting behind it (it asks from a worker thread), and gets no
// input while the panel is open.
//
// The panel shows the game's prompt, the text field and a grid of keys: four rows of characters (a letters page and a
// symbols page) and two rows of actions (SHIFT, the page switch, SPACE, DEL; CANCEL, OK). The game's starting text is
// shown selected: the first character typed replaces it, DEL clears it. Only the printable ASCII characters the panel's
// font draws can be typed; characters the game disables (ShowKeyboardArg's disabled keys, digits only) are greyed out
// and refused, and the text stops at the game's longest length. OK stays grey until the text reaches the shortest.
//
// Input, all at once:
//   keyboard   typing enters text (SDL text input); Backspace deletes, Enter is OK, Escape is CANCEL, the arrow keys
//              move over the grid
//   mouse      hovering a key selects it, a left click presses it
//   gamepad    the d-pad or the left stick moves, A presses the key, B deletes, Y types a space, X is SHIFT, L or R
//              switches the page, + is OK, - is CANCEL (buttons by position, as input.c maps them: A is the east one)
// The key or button that closes the panel is eaten until it is let go, so the game does not see it; then input.c
// reads the gamepad again (input_release), as after the host's panels.
//
// Threads: the guest thread fills the state and waits on g_cv; the window thread (osk_sdl_event, and open_on_window
// through wsys_run) changes it and wakes the guest; the present paints it (osk_paint). g_lock guards all of it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "cfg.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "osk.h"
#include "swkbd.h"
#include "ui_paint.h"
#include "platform/platform.h"

// ---- the keys: COLS columns; rows 0-3 characters, row 4 SHIFT / page / SPACE / DEL, row 5 CANCEL / OK
#define COLS 10
#define ROWS 6
enum { K_CHAR, K_SHIFT, K_PAGE, K_SPACE, K_DEL, K_CANCEL, K_OK };
static const char *const pages[2][4] = {
    {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm,.'"},
    {"1234567890", "!?@#$%&*()", "+-=_/\\:;\"'", "[]<>~^,.`|"},
};
typedef struct { int kind, start, span; } Key;
static const Key action_rows[2][4] = {
    {{K_SHIFT, 0, 2}, {K_PAGE, 2, 2}, {K_SPACE, 4, 4}, {K_DEL, 8, 2}},
    {{K_CANCEL, 0, 5}, {K_OK, 5, 5}, {-1, 0, 0}, {-1, 0, 0}},
};

static Key key_at(int row, int col) {
    if (row < 4) return (Key){K_CHAR, col, 1};
    for (int i = 0; i < 4; i++) {
        const Key *k = &action_rows[row - 4][i];
        if (k->kind >= 0 && col >= k->start && col < k->start + k->span) return *k;
    }
    return action_rows[row - 4][0];
}

// ---- the panel, in units (ui_paint.h)
#define MARGIN 8
#define KEY_W 24
#define KEY_H 16
#define OSK_W (2 * MARGIN + COLS * KEY_W)
#define PROMPT_Y 8
#define LINE_H 10
#define FIELD_Y (PROMPT_Y + 2 * LINE_H + 2)
#define FIELD_H 15
#define COUNT_Y (FIELD_Y + FIELD_H + 3)
#define KEYS_Y (COUNT_Y + 11)
#define HINT_Y (KEYS_Y + ROWS * KEY_H + 4)
#define OSK_H (HINT_Y + LINE_H + 7 + 8)

// ---- state, under g_lock
static PlatMutex g_lock = PLAT_MUTEX_INIT;
static PlatCond g_cv = PLAT_COND_INIT;
static volatile int32_t g_open;          // 0 closed, 1 shown, 2 closed and eating the press that closed it
static SwkbdRequest g_req;
static uint16_t g_text[KB_LIMIT + 1];
static int g_len, g_fresh;               // g_fresh: the game's starting text, untouched (shown selected)
static int g_result;                     // 0 open, 1 OK, -1 cancelled
static int g_row, g_col, g_shift, g_page;
static int g_drain_button = -1, g_drain_key = -1;
static int stick_x, stick_y;             // window thread: the left stick's last step on each axis (-1, 0, 1)

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

// The character a key of the grid types now.
static char key_char(int row, int col) {
    char c = pages[g_page][row][col];
    if (g_shift && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return c;
}

static int can_type(char c) {
    return c >= 0x20 && c < 0x7f && ui_has_glyph(c) && swkbd_allowed((uint16_t)c, g_req.disabled, g_req.numeric);
}

static void type_char(char c) {
    if (!can_type(c)) return;
    if (g_fresh) g_len = 0, g_fresh = 0;
    if (g_len >= g_req.max_len) return;
    g_text[g_len++] = (uint16_t)c;
    if (g_shift == 1 && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) g_shift = 0;   // one letter, as on a phone
}

static void delete_char(void) {
    if (g_fresh) g_len = 0, g_fresh = 0;
    else if (g_len > 0) {
        g_len--;
        if (g_len > 0 && g_text[g_len] >= 0xdc00 && g_text[g_len] < 0xe000 && g_text[g_len - 1] >= 0xd800 &&
            g_text[g_len - 1] < 0xdc00)
            g_len--;   // a surrogate pair from the game's starting text goes whole
    }
    if (!g_len && !g_page) g_shift = 1;   // a new first letter is a capital
}

static int ok_allowed(void) { return (g_fresh || g_len) ? g_len >= g_req.min_len : g_req.min_len == 0; }

// Window thread, g_lock held: the answer goes to the guest thread. drain_key / drain_button: the key or button that
// closed the panel, eaten until it is let go (-1: none, as for a mouse click).
static void finish(int result, int drain_key, int drain_button) {
    if (result > 0 && !ok_allowed()) return;
    g_result = result;
    plat_cond_broadcast(&g_cv);
    wsys_text_input(0);
    g_drain_key = drain_key;
    g_drain_button = drain_button;
    if (drain_key < 0 && drain_button < 0) {
        st(&g_open, 0);
        input_release(1);
    } else {
        st(&g_open, 2);
    }
}

static void end_drain(void) {
    st(&g_open, 0);
    g_drain_key = g_drain_button = -1;
    input_release(1);
}

static void press(int drain_key, int drain_button) {
    Key k = key_at(g_row, g_col);
    switch (k.kind) {
    case K_CHAR: type_char(key_char(g_row, g_col)); break;
    case K_SHIFT: g_shift = !g_shift; break;
    case K_PAGE: g_page = !g_page; break;
    case K_SPACE: type_char(' '); break;
    case K_DEL: delete_char(); break;
    case K_CANCEL: finish(-1, drain_key, drain_button); break;
    case K_OK: finish(1, drain_key, drain_button); break;
    }
}

static void move(int dr, int dc) {
    if (dc) {
        Key k = key_at(g_row, g_col);
        int c = dc > 0 ? k.start + k.span : k.start - 1;
        g_col = key_at(g_row, (c + COLS) % COLS).start;
    }
    if (dr) g_row = (g_row + dr + ROWS) % ROWS;
}

// One step per push of the stick past half way; it has to come back near the middle before the next.
static void stick(int *last, int value, int horizontal) {
    int d = value > 16384 ? 1 : value < -16384 ? -1 : 0;
    if (d && d != *last) move(horizontal ? 0 : d, horizontal ? d : 0);
    if (d || (value > -8192 && value < 8192)) *last = d;
}

static void key_down(const SDL_KeyboardEvent *k) {
    switch (k->scancode) {
    case SDL_SCANCODE_BACKSPACE: delete_char(); break;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: if (!k->repeat) finish(1, k->scancode, -1); break;
    case SDL_SCANCODE_ESCAPE: if (!k->repeat) finish(-1, k->scancode, -1); break;
    case SDL_SCANCODE_UP: move(-1, 0); break;
    case SDL_SCANCODE_DOWN: move(1, 0); break;
    case SDL_SCANCODE_LEFT: move(0, -1); break;
    case SDL_SCANCODE_RIGHT: move(0, 1); break;
    default: break;
    }
}

static void button(int b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: move(-1, 0); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move(1, 0); break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: move(0, -1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: move(0, 1); break;
    case SDL_GAMEPAD_BUTTON_EAST: press(-1, b); break;
    case SDL_GAMEPAD_BUTTON_SOUTH: delete_char(); break;
    case SDL_GAMEPAD_BUTTON_WEST: type_char(' '); break;
    case SDL_GAMEPAD_BUTTON_NORTH: g_shift = !g_shift; break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: g_page = !g_page; break;
    case SDL_GAMEPAD_BUTTON_START: finish(1, -1, b); break;
    case SDL_GAMEPAD_BUTTON_BACK: finish(-1, -1, b); break;
    default: break;
    }
}

// The panel's scale in a window of sw x sh pixels (0: it does not fit), and its size in pixels
static float panel_px(int sw, int sh, int *w, int *h) { return ui_panel_size(OSK_W, OSK_H, sw, sh, w, h); }

// The key under window position (x, y) in window units, placed as gfx_present.c places the panel (the middle of the
// window's pixels). 0 when none.
static int hit(SDL_WindowID id, float x, float y, int *row, int *col) {
    SDL_Window *win = SDL_GetWindowFromID(id);
    int pw = 0, ph = 0;
    if (!win || !SDL_GetWindowSizeInPixels(win, &pw, &ph)) return 0;
    int mw, mh;
    float s = panel_px(pw, ph, &mw, &mh);
    if (!s) return 0;
    float d = SDL_GetWindowPixelDensity(win);
    if (!(d > 0)) d = 1;
    float u = (x * d - (float)((pw - mw) / 2)) / s - MARGIN, v = (y * d - (float)((ph - mh) / 2)) / s - KEYS_Y;
    if (u < 0 || v < 0 || u >= COLS * KEY_W || v >= ROWS * KEY_H) return 0;
    *row = (int)v / KEY_H;
    *col = (int)u / KEY_W;
    return 1;
}

static void mouse(const SDL_Event *e) {
    int click = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    if (e->type != SDL_EVENT_MOUSE_MOTION && !click) return;
    if (click && e->button.button != SDL_BUTTON_LEFT) return;
    int row, col;
    if (!hit(click ? e->button.windowID : e->motion.windowID, click ? e->button.x : e->motion.x,
             click ? e->button.y : e->motion.y, &row, &col))
        return;
    g_row = row;
    g_col = key_at(row, col).start;
    if (click) press(-1, -1);
}

int osk_is_open(void) { return ld(&g_open) != 0; }

int osk_sdl_event(const SDL_Event *e) {
    int open = ld(&g_open);
    if (!open) return 0;
    int took = 1;
    plat_mutex_lock(&g_lock);
    if (open == 2) {   // closed: eat the press that closed it, then let the game read the gamepad again
        switch (e->type) {
        case SDL_EVENT_KEY_UP: if (e->key.scancode == g_drain_key) end_drain(); break;
        case SDL_EVENT_GAMEPAD_BUTTON_UP: if (e->gbutton.button == g_drain_button) end_drain(); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: end_drain(); took = 0; break;
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_AXIS_MOTION: break;
        default: took = 0; break;
        }
        plat_mutex_unlock(&g_lock);
        return took;
    }
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) took = 0;   // fullscreen stays with the window
        else key_down(&e->key);
        break;
    case SDL_EVENT_KEY_UP: took = e->key.scancode != SDL_SCANCODE_F11; break;
    case SDL_EVENT_TEXT_INPUT:
        for (const char *p = e->text.text; p && *p; p++)
            if ((unsigned char)*p < 0x80) type_char(*p);   // others: not in the font
        break;
    case SDL_EVENT_TEXT_EDITING: break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: button(e->gbutton.button); break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP: break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:   // SDL's +y is down
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) stick(&stick_y, e->gaxis.value, 0);
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) stick(&stick_x, e->gaxis.value, 1);
        break;
    case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        mouse(e);
        break;
    default: took = 0; break;
    }
    plat_mutex_unlock(&g_lock);
    return took;
}

// ---- opening, from the guest thread
static void open_on_window(void *arg) {
    (void)arg;
    plat_mutex_lock(&g_lock);
    stick_x = stick_y = 0;
    g_drain_key = g_drain_button = -1;
    st(&g_open, 1);
    input_release(0);   // the game sees every key and button it saw held let go
    wsys_text_input(1);
    plat_mutex_unlock(&g_lock);
}

int text_entry_run(const SwkbdRequest *req, uint16_t *out, size_t cap, size_t *n) {
    plat_mutex_lock(&g_lock);
    g_req = *req;
    g_len = 0;
    while (g_len < KB_LIMIT && req->initial[g_len]) g_text[g_len] = req->initial[g_len], g_len++;
    g_fresh = g_len > 0;
    g_shift = !g_len;
    g_page = 0;
    g_row = 1, g_col = 0;
    g_result = 0;
    plat_mutex_unlock(&g_lock);
    if (!wsys_run(open_on_window, NULL)) {   // no window (--null-gfx): the starting text, as typed at once
        size_t k = 0;
        while (k < cap && req->initial[k]) out[k] = req->initial[k], k++;
        *n = k;
        rt_log("swkbd: no window for the keyboard: the game's starting text is taken");
        return k > 0;
    }
    plat_mutex_lock(&g_lock);
    while (!g_result) plat_cond_wait(&g_cv, &g_lock);
    int ok = g_result > 0;
    *n = 0;
    if (ok) {
        *n = (size_t)g_len < cap ? (size_t)g_len : cap;
        memcpy(out, g_text, *n * 2);
    }
    plat_mutex_unlock(&g_lock);
    return ok;
}

// ---- painting, on the present thread
int osk_layout(int sw, int sh, int *w, int *h) {
    if (ld(&g_open) != 1) return 0;
    return panel_px(sw, sh, w, h) > 0;
}

// UTF-16 units as the font shows them: a character it lacks is '?', a surrogate pair one '?'.
static void shown(const uint16_t *t, int n, int stars, char *buf, size_t cap) {
    size_t o = 0;
    for (int i = 0; i < n && o + 1 < cap; i++) {
        uint16_t c = t[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) i++;
        buf[o++] = stars ? '*' : c < 0x80 && ui_has_glyph((char)c) ? (char)c : '?';
    }
    buf[o] = 0;
}

static void center(const Canvas *cv, float x, float w, float y, const char *s, Rgb c, int font) {
    ui_text_c(cv, x, w, y, s, c, font);
}

// The length of s's first line broken at a space to fit w units
static int wrap_next(const char *s, float w, int font) {
    int n = (int)strlen(s), fit = 0, space = 0;
    if (ui_text_wn(s, n, font) <= w) return n;
    while (fit < n && ui_text_wn(s, fit + 1, font) <= w) {
        fit++;
        if (s[fit] == ' ') space = fit;
    }
    return space ? space : fit ? fit : 1;
}

static void paint_prompt(const Canvas *cv) {
    char p[0x101];
    int n = 0;
    while (n < 0x100 && g_req.prompt[n]) n++;
    shown(g_req.prompt, n, 0, p, sizeof p);
    if (!p[0]) snprintf(p, sizeof p, "Enter text");
    const char *s = p;
    for (int l = 0; l < 2 && *s; l++) {   // two lines, broken at a space
        int k = wrap_next(s, OSK_W - 2 * MARGIN, UI_FONT_BOLD);
        char line[0x101];
        snprintf(line, sizeof line, "%.*s", k, s);
        center(cv, 0, OSK_W, PROMPT_Y + l * LINE_H, line, UI_TEXT, UI_FONT_BOLD);
        s += k;
        while (*s == ' ') s++;
    }
}

// The text field: a sunken box outlined in the accent, the text's end shown when it is longer than the box
static void paint_field(const Canvas *cv) {
    int x = MARGIN, w = OSK_W - 2 * MARGIN;
    ui_round(cv, x, FIELD_Y, w, FIELD_H, UI_RADIUS_S, UI_BLACK, 0.35f);
    ui_round_line(cv, x, FIELD_Y, w, FIELD_H, UI_RADIUS_S, 0.4f, UI_ACCENT, 0.9f);
    char t[KB_LIMIT + 1];
    shown(g_text, g_len, g_req.password, t, sizeof t);
    const char *v = t;
    float room = (float)(w - 10);   // a place kept for the cursor
    while (*v && ui_text_wf(v, UI_FONT_BODY) > room) v++;
    float tx = x + 4, ty = FIELD_Y + 4;
    if (g_fresh && *v) ui_round(cv, tx - 1, ty - 1, ui_text_wf(v, UI_FONT_BODY) + 2, 9, 1, UI_ACCENT, 0.35f);
    ui_text_at(cv, tx, ty, v, UI_TEXT);
    if (!g_fresh && g_len < g_req.max_len) ui_round(cv, tx + ui_text_wf(v, UI_FONT_BODY) + 0.5f, ty, 0.6f, 7, 0.3f, UI_ACCENT, 1);
    char count[32];
    snprintf(count, sizeof count, "%d/%d", g_len, g_req.max_len);
    ui_text_ex(cv, OSK_W - MARGIN - ui_text_wf(count, UI_FONT_SMALL), COUNT_Y, count, UI_TEXT3, UI_FONT_SMALL);
    if (g_req.min_len > 1 && !ok_allowed()) {
        char need[48];
        snprintf(need, sizeof need, "At least %d characters", g_req.min_len);
        ui_text_ex(cv, MARGIN, COUNT_Y, need, UI_WARN, UI_FONT_SMALL);
    }
}

// The keys: rounded caps, the one under the cursor tinted and outlined in the accent, OK filled with it once allowed
static void paint_keys(const Canvas *cv) {
    Key sel = key_at(g_row, g_col);
    for (int row = 0; row < ROWS; row++)
        for (int col = 0; col < COLS;) {
            Key k = key_at(row, col);
            float x = MARGIN + k.start * KEY_W + 1, y = KEYS_Y + row * KEY_H + 1, w = k.span * KEY_W - 2, h = KEY_H - 2;
            int on = row == g_row && k.start == sel.start;
            int lit = (k.kind == K_SHIFT && g_shift) || (k.kind == K_PAGE && g_page);
            int primary = k.kind == K_OK && ok_allowed();
            if (primary) ui_round(cv, x, y, w, h, UI_RADIUS_S, UI_ACCENT, on ? 1 : 0.8f);
            else ui_round(cv, x, y, w, h, UI_RADIUS_S, on ? UI_ACCENT : UI_WHITE, on ? 0.18f : 0.07f);
            if (on) ui_round_line(cv, x, y, w, h, UI_RADIUS_S, 0.4f, primary ? UI_WHITE : UI_ACCENT, 0.9f);
            char label[8] = "";
            Rgb c = UI_TEXT;
            int font = UI_FONT_BODY;
            switch (k.kind) {
            case K_CHAR:
                label[0] = key_char(row, col);
                if (!can_type(label[0])) c = UI_TEXT3;
                break;
            case K_SHIFT: snprintf(label, sizeof label, "Shift"); c = lit ? UI_INFO : UI_TEXT2; font = UI_FONT_SMALL_BOLD; break;
            case K_PAGE: snprintf(label, sizeof label, g_page ? "ABC" : "#+="); c = lit ? UI_INFO : UI_TEXT2; font = UI_FONT_SMALL_BOLD; break;
            case K_SPACE: snprintf(label, sizeof label, "Space"); c = UI_TEXT2; font = UI_FONT_SMALL_BOLD; break;
            case K_DEL: snprintf(label, sizeof label, "Delete"); c = UI_TEXT2; font = UI_FONT_SMALL_BOLD; break;
            case K_CANCEL: snprintf(label, sizeof label, "Cancel"); c = UI_TEXT2; font = UI_FONT_BOLD; break;
            case K_OK: snprintf(label, sizeof label, "OK"); c = primary ? UI_ON_ACCENT : UI_TEXT3; font = UI_FONT_BOLD; break;
            }
            center(cv, x, w, y + (h - 7) / 2, label, c, font);
            col = k.start + k.span;
        }
}

void osk_paint(uint8_t *dst, int w, int h, int bgra) {
    Canvas cv = {dst, w, h, (float)w / OSK_W, bgra, OSK_W};
    ui_clear(&cv);
    ui_round(&cv, 0, 0, OSK_W, OSK_H, UI_RADIUS, UI_CARD, UI_CARD_ALPHA);
    ui_round_line(&cv, 0, 0, OSK_W, OSK_H, UI_RADIUS, 0.35f, UI_WHITE, 0.10f);
    plat_mutex_lock(&g_lock);
    paint_prompt(&cv);
    paint_field(&cv);
    paint_keys(&cv);
    plat_mutex_unlock(&g_lock);
    center(&cv, 0, OSK_W, HINT_Y, "A Press   B Delete   Y Space   X Shift", UI_TEXT3, UI_FONT_SMALL);
    center(&cv, 0, OSK_W, HINT_Y + LINE_H, "L / R Symbols   + OK   - Cancel", UI_TEXT3, UI_FONT_SMALL);
}

// ---- test hook
// PLUCKOMP_OSK_TEST=<present>: at that present a host thread opens the keyboard as the game would to name the player
// (the prompt, "Local" as the starting text, at most 10 characters, '@' disabled) and logs the answer, so the panel
// can be tried without reaching the game's own name entry. The game's input is blocked meanwhile, as for the game.
static void test_main(void *arg) {
    (void)arg;
    static SwkbdRequest r;
    static uint16_t out[KB_LIMIT + 1];
    const char *prompt = "Enter your name.", *initial = "Local";
    for (int i = 0; prompt[i]; i++) r.prompt[i] = (uint16_t)prompt[i];
    for (int i = 0; initial[i]; i++) r.initial[i] = (uint16_t)initial[i];
    r.max_len = 10;
    r.disabled = 1u << 2;
    size_t n = 0;
    int ok = text_entry_run(&r, out, KB_LIMIT, &n);
    char t[KB_LIMIT + 1];
    shown(out, (int)n, 0, t, sizeof t);
    rt_log("osk: test hook: %s%s%s", ok ? "OK \"" : "cancelled", ok ? t : "", ok ? "\"" : "");
}

void osk_test_frame(uint64_t n) {
    static uint64_t at = (uint64_t)-1;
    if (at == (uint64_t)-1) {
        const char *e = cfg_get("PLUCKOMP_OSK_TEST");
        at = e ? strtoull(e, NULL, 10) : 0;
        if (at) rt_log("osk: test hook: open at present %llu", (unsigned long long)at);
    }
    if (!at || n != at) return;
    if (!plat_thread_spawn(test_main, NULL, "osk-test", 0)) rt_log("osk: test hook: no thread");
}
