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
// The rows are settings_schema.c's and their values settings_model.c's; this file is the screen: input, drawing and
// where the cursor is.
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
#include "settings_model.h"
#include "platform/platform.h"
#include "ui_paint.h"

// ---- the main screen
enum { ITEM_RESUME, ITEM_SETTINGS, ITEM_QUIT, ITEM_COUNT };
static const char *const item_text[ITEM_COUNT] = {"RESUME", "SETTINGS", "QUIT GAME"};

// ---- state, written on the window thread
enum { SCREEN_MAIN, SCREEN_SETTINGS };
// g_row: a row of the tab, then the tab's row count for Apply and one more for Back. g_scroll: the tab's first row
// shown; g_tab TAB_MAP is the Map controls page. g_col: that page's column, BIND_KEY or BIND_PAD. g_capture: 1 while
// a cell of it waits for its new key or button.
static volatile int32_t g_open, g_screen, g_sel, g_tab, g_row, g_scroll, g_col, g_capture;
static int stick_dir, stick_x;   // window thread: the left stick's last step on each axis (-1, 0, 1), one per push

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }

// Drops every change not applied, and a binding capture in progress.
static void discard(void) {
    st(&g_capture, 0);
    settings_discard();
}

// The column a Map controls row has its cursor in: the keyboard's on a stick direction, which has no gamepad column.
static int bind_col(int a) { return input_action_has_pad(a) ? ld(&g_col) : BIND_KEY; }
// code becomes action a's only input on dev and leaves every other action's binding on dev.
static void bind_capture(int a, int dev, int code) {
    st(&g_capture, 0);
    settings_bind_capture(a, dev, code);
}

// The Map controls row under the cursor: its action, -1 elsewhere.
static int cur_action(void) {
    if (ld(&g_screen) != SCREEN_SETTINGS) return -1;
    const Tab *t = &settings_tabs[ld(&g_tab)];
    int r = ld(&g_row);
    return r < t->n && t->rows[r].bind ? t->rows[r].bind - 1 : -1;
}

static void bind_clear(void) {
    int a = cur_action();
    st(&settings_locked_binding, 0);
    if (a >= 0) settings_set_bind(a, bind_col(a), 0);
}

// ---- scrolling: the rows a tab shows and where
static int rows_vis(int tab) { return settings_tabs[tab].controls ? ROWS_MAX - 1 : ROWS_MAX; }   // Map controls: a header row
static int rows_top(int tab) { return settings_tabs[tab].controls ? 1 : 0; }   // in rows, under the header

// Selects row r of the current tab and scrolls it into view.
static void set_row(int r) {
    int tab = ld(&g_tab), vis = rows_vis(tab), sc = ld(&g_scroll), n = settings_tabs[tab].n;
    st(&g_row, r);
    if (r >= n) r = n - 1;   // Apply and Back: the last rows stay in view
    if (r < sc) sc = r;
    if (r >= sc + vis) sc = r - vis + 1;
    if (sc > n - vis) sc = n - vis;
    st(&g_scroll, sc < 0 ? 0 : sc);
}

static void scroll_by(int d) {
    int tab = ld(&g_tab), sc = ld(&g_scroll) + d, max = settings_tabs[tab].n - rows_vis(tab);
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

// Window thread: after Apply saved and put the values in effect, the game again gets no input held before.
void settings_after_commit(void) {
    if (ld(&g_open)) input_release(0);
}

static void reset_tab(void) { settings_reset_tab(ld(&g_tab)); }
void settings_ui_reset_tab(void) { reset_tab(); }

int menu_is_open(void) { return ld(&g_open); }
int menu_previewing(void) { return __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE) != 0; }

void menu_check_display(void) {
    uint64_t until = __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE);
    if (until && plat_now_ns() >= until) settings_preview_finish(0);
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
        int n = settings_tabs[ld(&g_tab)].n + 2;   // the rows, Apply and Back
        set_row((ld(&g_row) + d + n) % n);
    }
}

static void switch_tab(int d) {
    if (ld(&g_screen) != SCREEN_SETTINGS || ld(&g_tab) == TAB_MAP) return;
    st(&g_tab, (ld(&g_tab) + d + settings_tab_count()) % settings_tab_count());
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
void settings_ui_map_open(void) { map_open(); }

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
    int tab = ld(&g_tab), r = ld(&g_row), n = settings_tabs[tab].n, b = cur_action();
    const Action *a = r < n ? settings_tabs[tab].rows[r].act : NULL;
    if (b >= 0) {
        if (wrap && !cfg_from_env(input_bind_cfg(b, bind_col(b)))) st(&g_capture, 1);
        else if (!wrap && input_action_has_pad(b)) st(&g_col, d < 0 ? BIND_KEY : BIND_PAD);
    } else if (a) {
        if (wrap) a->pick();
        else if (a->step) a->step(d);
    } else if (r < n) {
        if (!settings_row_unused(&settings_tabs[tab].rows[r])) settings_step(tab, r, d, wrap);
    }
    else if (!wrap) st(&g_row, d < 0 ? n : n + 1);
}

static void pick(void) {
    if (ld(&g_screen) == SCREEN_SETTINGS) {
        int r = ld(&g_row), n = settings_tabs[ld(&g_tab)].n;
        if (r == n) settings_apply();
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
        r < settings_tabs[t].n && settings_tabs[t].rows[r].choices == fps_choices && !settings_row_unused(&settings_tabs[t].rows[r])) {
        uint64_t now = plat_now_ns();
        if (now - last_digit > 1500000000ull || number >= 100) number = 0;
        last_digit = now;
        number = number * 10 + (s == SDL_SCANCODE_0 ? 0 : s - SDL_SCANCODE_1 + 1);
        if (number >= 30 && number <= 240) {
            int i = number - 30;
            st(&settings_pending[t][r], i == settings_row_index(&settings_tabs[t].rows[r]) ? 0 : i + 1);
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
            if (k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER) settings_preview_finish(1);
            else if (k == SDL_SCANCODE_ESCAPE || k == SDL_SCANCODE_F1) settings_preview_finish(0);
        } else if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            if (e->gbutton.button == menu_confirm()) settings_preview_finish(1);
            else if (e->gbutton.button == menu_cancel()) settings_preview_finish(0);
        } else if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if (e->button.button == SDL_BUTTON_LEFT || e->button.button == SDL_BUTTON_RIGHT)
                settings_preview_finish(e->button.button == SDL_BUTTON_LEFT);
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
static int panel_h(int screen) { return screen == SCREEN_SETTINGS ? SET_H : MAIN_H + (settings_any_restart_due() ? 10 : 0); }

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
        if (i >= 0 && i < settings_tab_count() && u - MARGIN - i * (TAB_W + 2) < TAB_W) return (Hit){HIT_TAB, i, 0, 0, -1};
        return h;
    }
    int tab = ld(&g_tab), sc = ld(&g_scroll);
    const Tab *t = &settings_tabs[tab];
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
        if (wheel && settings_tabs[ld(&g_tab)].n > rows_vis(ld(&g_tab))) {
            int before = ld(&g_scroll);
            if (e->wheel.y != 0) scroll_by(e->wheel.y > 0 ? -1 : 1);
            st(&g_row, h.index + ld(&g_scroll) - before);
            break;
        }
        if (settings_tabs[ld(&g_tab)].rows[h.index].bind) {   // a Map controls row: a click binds the cell, a right click clears it
            if (h.col >= 0) st(&g_col, h.col);
            if (click && h.col >= 0) {
                if (right) bind_clear();
                else if (!cfg_from_env(input_bind_cfg(settings_tabs[ld(&g_tab)].rows[h.index].bind - 1, h.col))) st(&g_capture, 1);
            }
            break;
        }
        // a click on "<" or ">" steps without wrapping round (on an action row it does not pick)
        if (click) change(right || h.minus ? -1 : 1, !right && !h.minus && !h.plus);
        if (wheel && e->wheel.y != 0) change(e->wheel.y > 0 ? 1 : -1, 0);
        break;
    case HIT_APPLY:
        st(&g_row, settings_tabs[ld(&g_tab)].n);
        if (click && !right) settings_apply();
        break;
    case HIT_BACK:
        st(&g_row, settings_tabs[ld(&g_tab)].n + 1);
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
    snprintf(name, cap, "%s", settings_tabs[page == pages ? TAB_MAP : page - 1].name);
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
    int pages = settings_tab_count() + 1;   // the settings_tabs and Map controls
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
    if (settings_any_restart_due()) text(cv, FOOT_Y + 10, "RESTART TO APPLY", C_WARN);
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
            int32_t p = settings_shown_bind(a, d);
            input_bind_text(d, p, buf, sizeof buf, (w + 1) / ADV);   // n characters take n * ADV - 1 units
            c = ld(&settings_bind[a][d]) ? C_PEND : cfg_from_env(input_bind_cfg(a, d)) ? C_WARN : p ? C_TITLE : C_DIM;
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
    } else if (ld(&settings_locked_binding) == 1 + a * 2 + dev) {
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
    const Tab *t = &settings_tabs[tab];
    text(cv, TITLE_Y, tab == TAB_MAP ? "MAP CONTROLS" : "SETTINGS", C_TITLE);
    if (ld(&settings_save_failed)) ui_text_at(cv, MARGIN, TITLE_Y, menu_label("SAVE FAILED"), C_WARN);
    else if (settings_any_pending()) ui_text_at(cv, MARGIN, TITLE_Y, menu_label("UNSAVED"), C_PEND);
    debug_mark(cv, SET_W);
    for (int i = 0; i < settings_tab_count() && tab != TAB_MAP; i++) {
        int x = MARGIN + i * (TAB_W + 2);
        ui_fill(cv, x, TABS_Y, TAB_W, TAB_H, i == tab ? C_SEL : C_TAB);
        if (i == tab) ui_fill(cv, x, TABS_Y + TAB_H - 1, TAB_W, 1, C_BORDER);
        ui_text_at(cv, x + (TAB_W - ui_text_w(menu_label(settings_tabs[i].name))) / 2, TABS_Y + 3, menu_label(settings_tabs[i].name), i == tab ? C_TEXT : C_DIM);
    }
    if (tab == TAB_MAP) ui_text_at(cv, MARGIN, TABS_Y + 3, "CONTROLS >", C_DIM);
    else if (settings_tab_count() > 1) {   // the connected gamepad's shoulder buttons, Q / E without one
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
        int unused = !r->act && settings_row_unused(r) != NULL;
        ui_text_at(cv, MARGIN + 4, y + 3, menu_label(r->label), unused ? C_DIM : C_TEXT);
        char buf[48];
        if (r->act) {
            const char *v = menu_label(r->act->text(buf, sizeof buf));
            // Map controls' OPEN is a hint, not a value: dimmed
            ui_text_at(cv, vx + (VALUE_W - ui_text_w(v)) / 2, y + 3, v, r->act == &settings_map_act ? C_DIM : C_TITLE);
            if (i == sel && r->act->step) {
                ui_text_at(cv, vx + 2, y + 3, "<", C_TEXT);
                ui_text_at(cv, vx + VALUE_W - 7, y + 3, ">", C_TEXT);
            }
            continue;
        }
        int idx = settings_shown_index(tab, i), due = !ld(&settings_pending[tab][i]) && settings_restart_due(tab, i);
        const char *v = menu_label(settings_row_text(r, idx, buf, sizeof buf));
        char vbuf[64];
        if (due) snprintf(vbuf, sizeof vbuf, "%.21s (%s)", v, menu_spanish() ? "REINICIAR" : "RESTART"), v = vbuf;
        Rgb vc = ld(&settings_pending[tab][i]) ? C_PEND : cfg_from_env(r->key) || due ? C_WARN : unused ? C_DIM : C_TITLE;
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
        const char *unused = r->act ? NULL : settings_row_unused(r);
        if (!r->act && cfg_from_env(r->key)) {
            char note[160];
            snprintf(note, sizeof note, "%s is set in the environment, which wins over this menu.", r->key);
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, note, C_WARN);
        } else if (!r->act && !ld(&settings_pending[tab][sel]) && settings_restart_due(tab, sel)) {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                      "Restart required: this value is saved and the game uses it from its next start. Quit the "
                      "game and start it again.", C_WARN);
        } else if (unused) {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, unused, C_WARN);
        } else {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                      r->act ? r->desc : menu_help(r->key, r->desc), C_DIM);
        }
    } else if (sel == t->n && ld(&settings_save_failed)) {
        text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                  ld(&settings_save_failed) == 2 ? "The window could not switch modes. Try another mode or resolution. Your changes are still pending." :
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
    int pending = settings_any_pending();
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
    uint64_t until = __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE);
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
