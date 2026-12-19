// The host's quit panel, drawn over the game picture in the middle of the window, and the window thread's side of the
// PC Settings page.
//
// The quit panel opens with F1, and on a gamepad with Guide or Start and Back pressed together (pad_toggle). It has
// Resume and Quit game, and says where the settings are: in the game's Options, behind the PC Settings button
// game_settings.c adds there. Up / Down, Enter and Escape or the confirm and back buttons work it, and the mouse:
// hovering an item selects it, a click picks it. While it is open the game gets no keyboard or gamepad input: opening
// lets go of every key and button the game saw held (input_release), and closing reads the gamepad again, after the
// gamepad button that closed it is let go (drain_event). The game keeps running behind it.
//
// The PC Settings page is made of the game's own Settings widgets (settings_page.c) and runs on the game thread. What
// it asks for that has to run on the window thread comes here: Apply, its action rows and the answer to the display
// prompt (menu_check_display, once a present), and Map controls' capture of the next key or gamepad input
// (menu_page_capture, menu_sdl_event), which the game must not see.
//
// Threads: the window thread owns the state (menu_sdl_event); the present reads it from atomics and paints the panel
// on the CPU (menu_paint) with ui_paint.c's 5x7 font, scaled by whole pixels with the window's height. gfx_present.c
// copies it into the swapchain image after the game picture.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "cfg.h"
#include "debug.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "menu.h"
#include "menu_locale.h"
#include "settings_model.h"
#include "platform/platform.h"
#include "ui_paint.h"

// ---- the quit panel
enum { ITEM_RESUME, ITEM_QUIT, ITEM_COUNT };
static const char *const item_text[ITEM_COUNT] = {"Resume", "Quit game"};

// ---- state, written on the window thread
static volatile int32_t g_open, g_sel;
static int stick_dir;   // window thread: the left stick's last vertical step (-1, 0, 1), one per push

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }

// The gamepad button being handled, -1 outside it; and the one that closed the panel, eaten until it is let go
// (drain_event). Closing reads the gamepad again (input_release), and B pressed to back out or A on Resume would reach
// the game newly held; the reading waits for that button's release instead, as osk.c finish does for its panel.
// Window thread.
static int via_button = -1, drain_button = -1;

static void set_open(int on) {
    if (on == ld(&g_open)) return;
    st(&g_sel, ITEM_RESUME);
    st(&g_open, on);
    stick_dir = 0;
    drain_button = on ? -1 : via_button;
    if (drain_button < 0) input_release(!on);
    rt_log("menu: quit panel %s", on ? "opened" : "closed");
}

static void close_panel(void) { set_open(0); }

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

// Window thread: after Apply saved and put the values in effect, the game again gets no input held before.
void settings_after_commit(void) {
    if (ld(&g_open)) input_release(0);
}

int menu_is_open(void) { return ld(&g_open); }
int menu_previewing(void) { return __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE) != 0; }

// The action rows Restore defaults and Map controls (settings_schema.c). The page sends Restore defaults with its
// group, which menu_check_display resets, and opens Map controls itself (settings_page.c list_input); neither is
// called.
void settings_ui_reset_tab(void) {}
void settings_ui_map_open(void) {}

// Once a present: the display prompt timing out, and what the PC Settings page asked for on the game thread: Apply,
// the display prompt's answer (1 keep, 2 go back) and an action row (Restore defaults, a stepping row, Reset all
// bindings). The page is told when Apply or the answer is done.
void menu_check_display(void) {
    uint64_t until = __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE);
    if (until && plat_now_ns() >= until) {
        settings_preview_finish(0);
        settings_page_applied();
    }
    if (settings_page_take_apply()) {
        settings_apply();
        if (ld(&settings_save_failed)) rt_log("menu: PC Settings could not apply (%d)", (int)ld(&settings_save_failed));
        settings_page_applied();
    }
    int keep = settings_page_take_keep();
    if (keep) {
        if (menu_previewing()) settings_preview_finish(keep == 1);
        settings_page_applied();
    }
    int tab, row, d;
    if (settings_page_take_action(&tab, &row, &d) && tab < TAB_MAX && row < settings_tabs[tab].n) {
        const Action *a = settings_tabs[tab].rows[row].act;
        if (!a || a == &settings_map_act) return;
        if (a->pick == settings_ui_reset_tab) settings_reset_tab(tab);
        else if (d && a->step) a->step(d);
        else if (!d) a->pick();
    }
}

// ---- the quit panel's input
static void pick(void) {
    switch (ld(&g_sel)) {
    case ITEM_RESUME: close_panel(); break;
    case ITEM_QUIT:
        rt_log("menu: quit game");
        gfx_window_closed();   // as closing the window: saves still being written finish first
        break;
    }
}

enum { IN_NONE, IN_UP, IN_DOWN, IN_OK, IN_BACK };

static void act(int in) {
    switch (in) {
    case IN_UP: case IN_DOWN: st(&g_sel, (ld(&g_sel) + (in == IN_UP ? -1 : 1) + ITEM_COUNT) % ITEM_COUNT); break;
    case IN_OK: pick(); break;
    case IN_BACK: close_panel(); break;
    }
}

// A key or gamepad button press as the panel reads it: the Switch buttons it is bound to (input_event_buttons), B
// before A and the directions; Enter, Escape and the arrows besides, so a rebinding cannot lock the keyboard out.
static int input_of(const SDL_Event *e) {
    uint64_t b = input_event_buttons(e);
    if (b & NPAD_B) return IN_BACK;
    if (b & NPAD_A) return IN_OK;
    if (b & (NPAD_UP | (uint64_t)NPAD_STICK_L_DIRS << 1)) return IN_UP;
    if (b & (NPAD_DOWN | (uint64_t)NPAD_STICK_L_DIRS << 3)) return IN_DOWN;
    if (e->type != SDL_EVENT_KEY_DOWN) return IN_NONE;
    switch (e->key.scancode) {
    case SDL_SCANCODE_UP: return IN_UP;
    case SDL_SCANCODE_DOWN: return IN_DOWN;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return IN_OK;
    case SDL_SCANCODE_ESCAPE: return IN_BACK;
    default: return IN_NONE;
    }
}

// One step per push of the stick past half way; it has to come back near the middle before the next.
static void stick(int *last, int value, int minus, int plus) {
    int d = value > 16384 ? 1 : value < -16384 ? -1 : 0;
    if (d && d != *last) act(d > 0 ? plus : minus);
    if (d || (value > -8192 && value < 8192)) *last = d;
}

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
    if (combo == COMBO_CLOSE) close_panel();
    combo = COMBO_IDLE;
}

// F1: opens the quit panel, or closes it
static void quit_toggle(void) { set_open(!ld(&g_open)); }

// 1 when the event was the gamepad's F1 or part of it and goes no further
static int pad_toggle(const SDL_Event *e) {
    if (e->type == SDL_EVENT_GAMEPAD_REMOVED) {   // its button releases never come
        combo_done();
        return 0;
    }
    if (e->type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && e->type != SDL_EVENT_GAMEPAD_BUTTON_UP) return 0;
    int b = e->gbutton.button, down = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    if (b == SDL_GAMEPAD_BUTTON_GUIDE) {
        if (down) quit_toggle();
        return 1;
    }
    if (b != SDL_GAMEPAD_BUTTON_START && b != SDL_GAMEPAD_BUTTON_BACK) return 0;
    SDL_JoystickID w = e->gbutton.which;
    if (combo != COMBO_IDLE) {
        if (down) return 1;
        if (!pad_held(w, SDL_GAMEPAD_BUTTON_START) && !pad_held(w, SDL_GAMEPAD_BUTTON_BACK)) combo_done();
        return 0;   // a release goes on as any other: to input.c once the panel is closed (F1 may have closed it)
    }
    // SDL updates the button state when it queues the event, so both pressed in one poll show held at the first
    // event; the pair then acts once, there.
    if (!down || !pad_held(w, b == SDL_GAMEPAD_BUTTON_START ? SDL_GAMEPAD_BUTTON_BACK : SDL_GAMEPAD_BUTTON_START))
        return 0;
    if (!ld(&g_open)) {
        combo = COMBO_OPENED;
        set_open(1);
    } else combo = COMBO_CLOSE;
    return 1;
}

static void mouse(const SDL_Event *e);

// While Map controls waits for an input (g_page_capture): the next key, for a keyboard cell, or gamepad button or
// trigger pressed past half way, for a gamepad cell, becomes its binding. Escape or an input of the other kind cancels;
// F11 still switches fullscreen. Inputs the host keeps (input_bind_code_ok) are ignored. The capture ends by letting
// go of every input the game saw held, as the A that started it was held then and its release was kept from the game.
static volatile int32_t g_page_capture;   // 1 + action * 2 + device while the capture waits
void menu_page_capture(int a, int dev) { st(&g_page_capture, a < 0 ? 0 : 1 + a * 2 + dev); }
int menu_page_capturing(void) { return ld(&g_page_capture); }

static void capture_end(int a, int dev, int code) {
    st(&g_page_capture, 0);
    if (code >= 0) settings_bind_capture(a, dev, code);
    input_release(0);
}

static int capture_event(const SDL_Event *e, int a, int dev) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) return 0;
        if (e->key.repeat) return 1;
        if (dev != BIND_KEY || e->key.scancode == SDL_SCANCODE_ESCAPE) capture_end(a, dev, -1);
        else if (input_bind_code_ok(BIND_KEY, e->key.scancode)) capture_end(a, BIND_KEY, e->key.scancode);
        return 1;
    case SDL_EVENT_KEY_UP: return e->key.scancode != SDL_SCANCODE_F11;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (dev != BIND_PAD) capture_end(a, dev, -1);
        else if (input_bind_code_ok(BIND_PAD, e->gbutton.button)) capture_end(a, BIND_PAD, e->gbutton.button);
        return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (dev == BIND_PAD && e->gaxis.value > 16384) {
            if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) capture_end(a, BIND_PAD, BIND_PAD_LTRIGGER);
            if (e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) capture_end(a, BIND_PAD, BIND_PAD_RTRIGGER);
        }
        return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        return 1;
    }
    return 0;
}

int menu_sdl_event(const SDL_Event *e) {
    int pc = ld(&g_page_capture);
    if (pc && !ld(&g_open)) return capture_event(e, (pc - 1) / 2, (pc - 1) % 2);
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F1) {
        if (!e->key.repeat) quit_toggle();
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_UP && e->key.scancode == SDL_SCANCODE_F1) return 1;
    if (drain_event(e)) return 1;
    if (pad_toggle(e)) return 1;
    if (!ld(&g_open)) return 0;
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) return 0;   // fullscreen stays with the window
        act(input_of(e));   // a held arrow walks the list
        return 1;
    case SDL_EVENT_KEY_UP: return e->key.scancode != SDL_SCANCODE_F11;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        via_button = e->gbutton.button;
        act(input_of(e));
        via_button = -1;
        return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_UP: return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:   // SDL's +y is down
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) stick(&stick_dir, e->gaxis.value, IN_UP, IN_DOWN);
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

// ---- the panel, in units of `scale` pixels, in the colours of the game's Options screens
static const Rgb P_BG = {27, 43, 55}, P_HEAD = {20, 33, 43}, P_LINE = {64, 150, 176}, P_CYAN = {96, 216, 242},
                 P_TEXT = {226, 240, 246}, P_DIM = {112, 140, 154}, P_SEL = {42, 116, 142}, P_GOLD = {246, 186, 36},
                 P_WARN = {255, 152, 84};
#define REF_H UI_REF_H
#define MARGIN 8
#define TITLE_Y 7
#define HEAD_H 21                       // the title band
#define QUIT_W 212
#define ITEMS_Y (HEAD_H + 8)
#define ITEM_H 15
#define NOTE_Y (ITEMS_Y + ITEM_COUNT * ITEM_H + 6)
#define QUIT_H (NOTE_Y + 10 + 8)

static int panel_h(void) { return QUIT_H + (settings_any_restart_due() ? 10 : 0); }

static const char *T(const char *s) { return menu_ascii(menu_label(s)); }   // the panel font is ASCII
static void text_c(const Canvas *cv, int x, int w, int y, const char *s, Rgb c) {
    ui_text_at(cv, x + (w - ui_text_w(s)) / 2, y, s, c);
}

// The cursor: the item filled, with the game's gold corner brackets top left and bottom right
static void cursor(const Canvas *cv, int x, int y, int w, int h) {
    ui_fill(cv, x, y, w, h, P_SEL);
    ui_fill(cv, x - 2, y - 2, 6, 1, P_GOLD);
    ui_fill(cv, x - 2, y - 2, 1, 5, P_GOLD);
    ui_fill(cv, x + w - 4, y + h + 1, 6, 1, P_GOLD);
    ui_fill(cv, x + w + 1, y + h - 3, 1, 5, P_GOLD);
}

static void outline(const Canvas *cv, int x, int y, int w, int h, Rgb c) {
    ui_fill(cv, x, y, w, 1, c);
    ui_fill(cv, x, y + h - 1, w, 1, c);
    ui_fill(cv, x, y, 1, h, c);
    ui_fill(cv, x + w - 1, y, 1, h, c);
}

static int panel_scale(int sw, int sh) {
    int pw = QUIT_W, ph = panel_h(), s = sh / REF_H;
    if (s < 1) s = 1;
    while (s > 1 && (pw * s > sw || ph * s > sh)) s--;
    return pw * s <= sw && ph * s <= sh ? s : 0;
}

// ---- the mouse
// The item under the mouse at window position (x, y) in window units, -1 for none. The panel sits in the middle of
// the window's pixels as gfx_present.c draw_menu places it (the swapchain follows the window's size in pixels).
static int item_at(SDL_Window *win, float x, float y) {
    int pw = 0, ph = 0;
    if (!win || !SDL_GetWindowSizeInPixels(win, &pw, &ph)) return -1;
    int s = panel_scale(pw, ph);
    if (!s) return -1;
    float d = SDL_GetWindowPixelDensity(win);
    if (!(d > 0)) d = 1;
    int W = QUIT_W, H = panel_h();
    float u = (x * d - (pw - W * s) / 2) / s, v = (y * d - (ph - H * s) / 2) / s;   // in panel units
    if (u < MARGIN || u >= W - MARGIN) return -1;
    for (int i = 0; i < ITEM_COUNT; i++) {
        float top = ITEMS_Y + i * ITEM_H;
        if (v >= top && v < top + ITEM_H - 2) return i;
    }
    return -1;
}

static void mouse(const SDL_Event *e) {
    int click = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    if (e->type != SDL_EVENT_MOUSE_MOTION && !click) return;
    if (click && e->button.button != SDL_BUTTON_LEFT) return;
    int i = item_at(SDL_GetWindowFromID(click ? e->button.windowID : e->motion.windowID),
                    click ? e->button.x : e->motion.x, click ? e->button.y : e->motion.y);
    if (i < 0) return;
    st(&g_sel, i);
    if (click) pick();
}

// ---- test hook
// PLUCKOMP_MENU_TEST=<present>: at that present the quit panel opens, and once it is on screen its window image is
// saved as menu-test-quit.png in PLUCKOMP_MENU_TEST_DIR (default: the working directory). menu_paint counts the panels
// it paints (g_paints), and the shot is asked for after the second paint that began after the panel opened (the first
// may have begun before), so the present that takes it (the one after the request, gfx_present.c present_image) shows
// it. 30 presents after the shot is saved, or after TEST_TIMEOUT presents without it, the panel closes. The game's
// input is left alone (no input_release), so a run with an input script keeps its clock. The PC Settings page is the
// game's own widgets, which an input script with SHOT= lines shoots (tests/input/pc_settings.txt).
static volatile uint32_t g_paints;   // menu_paint: panels painted by the present thread

#define TEST_TIMEOUT 600        // game presents the panel waits for its shot before the hook gives it up

void menu_test_frame(uint64_t n) {
    static uint64_t at = (uint64_t)-1, since, closing;   // since: the present the panel opened
    static int asked;
    static uint32_t paints0;
    if (at == (uint64_t)-1) {
        const char *e = cfg_get("PLUCKOMP_MENU_TEST");
        at = e ? strtoull(e, NULL, 10) : 0;
        if (at) rt_log("menu: test hook: open at present %llu", (unsigned long long)at);
    }
    if (!at || n < at) return;
    if (closing) {
        if (n >= closing) {
            st(&g_open, 0);
            at = 0;
            rt_log("menu: test hook: closed");
        }
        return;
    }
    if (!since) {
        st(&g_sel, ITEM_RESUME);
        st(&g_open, 1);
        paints0 = __atomic_load_n(&g_paints, __ATOMIC_ACQUIRE);
        since = n;
        return;
    }
    uint32_t painted = __atomic_load_n(&g_paints, __ATOMIC_ACQUIRE) - paints0;
    if (!asked && painted >= 2) {
        const char *dir = cfg_get("PLUCKOMP_MENU_TEST_DIR");
        char path[1024];
        snprintf(path, sizeof path, "%s%smenu-test-quit.png", dir ? dir : "", dir ? "/" : "");
        gfx_present_shot(path);
        asked = 1;
    }
    int saved = asked && !gfx_present_shot_pending();
    if (!saved && n - since < TEST_TIMEOUT) return;
    if (!saved) rt_log("menu: test hook: panel not shot in %d presents (%u painted)", TEST_TIMEOUT, painted);
    closing = n + 30;
}

// ---- painting
int menu_layout(int sw, int sh, int *w, int *h) {
    if (!ld(&g_open)) return 0;
    int s = panel_scale(sw, sh);
    if (!s) return 0;
    *w = QUIT_W * s;
    *h = panel_h() * s;
    return 1;
}

// The title band, with the DEBUG mark in its top right corner while settings.ini turns the Debug tab on
static void header(const Canvas *cv, int w, const char *title) {
    ui_fill(cv, 1, 1, w - 2, HEAD_H - 1, P_HEAD);
    ui_fill(cv, 1, HEAD_H, w - 2, 1, P_LINE);
    text_c(cv, 0, w, TITLE_Y, T(title), P_CYAN);
    if (debug_menu_on()) ui_text_at(cv, w - 6 - ui_text_w("DEBUG"), TITLE_Y, "DEBUG", P_WARN);
}

static void paint_quit(const Canvas *cv) {
    int sel = ld(&g_sel);
    header(cv, QUIT_W, "Pluckomp");
    for (int i = 0; i < ITEM_COUNT; i++) {
        int y = ITEMS_Y + i * ITEM_H;
        if (i == sel) cursor(cv, MARGIN + 4, y, QUIT_W - 2 * MARGIN - 8, ITEM_H - 3);
        else outline(cv, MARGIN + 4, y, QUIT_W - 2 * MARGIN - 8, ITEM_H - 3, P_LINE);
        text_c(cv, 0, QUIT_W, y + 3, T(item_text[i]), i == sel ? P_TEXT : P_CYAN);
    }
    text_c(cv, 0, QUIT_W, NOTE_Y, T("Settings: Options > PC Settings"), P_DIM);
    if (settings_any_restart_due()) text_c(cv, 0, QUIT_W, NOTE_Y + 10, T("Restart to apply"), P_WARN);
}

void menu_paint(uint8_t *dst, int w, int h, int bgra) {
    int W = QUIT_W, H = h / (w / W);
    Canvas cv = {dst, w, h, w / W, bgra, W, 1};
    ui_fill(&cv, 0, 0, W, H, P_LINE);
    ui_fill(&cv, 1, 1, W - 2, H - 2, P_BG);
    paint_quit(&cv);
    __atomic_fetch_add(&g_paints, 1, __ATOMIC_RELEASE);   // the test hook's sign that the panel is on screen
}
