// The host's F1 panel, drawn over the game picture in the middle of the window, and the window thread's side of the
// PC Settings page made of the game's widgets.
//
// The quit panel (SCREEN_QUIT) opens with F1, and on a gamepad with Guide or Start and Back pressed together
// (pad_toggle). It has Resume, PC Settings and Quit game. Up / Down, Enter and Escape or the confirm and back buttons
// work it, and the mouse: hovering an item selects it, a click picks it. PC Settings is greyed out while the game's
// Settings page shows our rows (settings_page_is_open), as both would edit the same changes.
//
// Its PC Settings opens the host's own settings page (SCREEN_SETTINGS), the same settings as the page the game's
// Options open (settings_page.c), drawn by the host. L / R switch its tabs (settings_schema.c: Display, Graphics,
// Audio, Controls, Pluckomp, and Debug when settings.ini turns it on); Up / Down move between the rows and the Apply
// row under them, Left / Right change a value, A steps it forward or picks an action, B goes back to the quit panel.
// A changed value is only shown, in yellow, until Apply saves every changed value, shared by all tabs, to
// <profile>/settings.ini and puts them in effect (settings_model.c). Going back with changes asks whether to apply
// them, discard them or keep editing. A window mode or size change asks within 15 seconds whether to keep it
// (settings_apply). The Controls tab's Map controls row opens a page of its own binding keys and gamepad buttons to
// the Switch's buttons and stick directions (TAB_MAP); B there returns to the tab with its changes kept. Rows marked
// for the next start show "(restart)" once their applied value differs from the one the game started with.
// The page reads the game's own A, B, X, L, R and directions through input.c's bindings (input_event_buttons), and
// Enter, Escape, the arrows, Page Up / Page Down and Delete besides, so a rebinding cannot lock the keyboard out of
// it. The gamepad's left stick moves too. F1 on the page acts as B. The mouse works it as well (page_mouse): hovering
// selects a row, a click steps its value forward as A does, on "<" or ">" that way, and a right click steps it back;
// on Map controls a click on a cell waits for its new input (a click cancels) and a right click clears it. A click on
// a tab opens it, on a shoulder hint switches tab, the wheel scrolls a long tab, and Apply, the prompts' buttons and
// the button bar's hints take clicks; a right click anywhere else goes back.
//
// While the panel is open the game gets no keyboard or gamepad input: opening lets go of every key and button the
// game saw held (input_release), and closing reads the gamepad again, after the gamepad button that closed it is let
// go (drain_event). The game keeps running behind it. Opening and closing keep changes not applied, which the game's
// page may hold.
//
// The page made of the game's widgets runs on the game thread. What it asks for that has to run on the window thread
// comes here: Apply, its action rows and the answer to its display prompt (menu_check_display, once a present), and
// Map controls' capture of the next key or gamepad input (menu_page_capture, menu_sdl_event), which the game must not
// see.
//
// Threads: the window thread owns the state (menu_sdl_event); the present reads it from atomics and paints the panel
// on the CPU (menu_paint) with ui_paint.c, anti-aliased at the window's resolution, as a translucent card with round
// corners. gfx_present.c blends it over the game picture, which it dims while the panel is open. Values are read from
// cfg on each paint.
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

// ---- the quit panel
enum { ITEM_RESUME, ITEM_SETTINGS, ITEM_QUIT, ITEM_COUNT };
static const char *const item_text[ITEM_COUNT] = {"Resume", "PC Settings", "Quit game"};

// ---- state, written on the window thread
enum { SCREEN_QUIT, SCREEN_SETTINGS };
// The page's prompts: Apply / Discard / Keep editing on going back with changes, and a failed Apply's reason
enum { PROMPT_NONE, PROMPT_LEAVE, PROMPT_FAILED };
enum { LEAVE_APPLY, LEAVE_DISCARD, LEAVE_KEEP, LEAVE_COUNT };
// g_row: a row of the tab, or the tab's row count for the Apply row. g_scroll: the tab's first row shown; g_tab
// TAB_MAP is the Map controls page. g_col: that page's column, BIND_KEY or BIND_PAD. g_capture: 1 while a cell of it
// waits for its new key or button. g_prompt_sel: the leave prompt's button. g_leave_after: the leave prompt's Apply
// asked for a display preview; the page goes back to the quit panel once it is answered.
static volatile int32_t g_open, g_screen, g_sel, g_tab, g_row, g_scroll, g_col, g_capture, g_prompt, g_prompt_sel,
    g_leave_after;
static int stick_dir, stick_x;   // window thread: the left stick's last step on each axis (-1, 0, 1), one per push

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }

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
    if (r >= n) r = n - 1;   // the Apply row: the last rows stay in view
    if (r < sc) sc = r;
    if (r >= sc + vis) sc = r - vis + 1;
    if (sc > n - vis) sc = n - vis;
    st(&g_scroll, sc < 0 ? 0 : sc);
}

static void set_tab(int tab) {
    st(&g_tab, tab);
    st(&g_scroll, 0);
    st(&g_col, BIND_KEY);
    set_row(0);
}

// The gamepad button being handled, -1 outside it; and the one that closed the panel, eaten until it is let go
// (drain_event). Closing reads the gamepad again (input_release), and B pressed to back out or A on Resume would reach
// the game newly held; the reading waits for that button's release instead, as osk.c finish does for its panel.
// Window thread.
static int via_button = -1, drain_button = -1;

// Opens the panel at the quit panel, or closes it. Changes not applied stay: the host page asks about its own before
// it goes back, and the game's page may hold some while the panel is open over it.
static void set_open(int on) {
    if (on == ld(&g_open)) return;
    st(&g_capture, 0);
    st(&g_prompt, PROMPT_NONE);
    st(&g_leave_after, 0);
    st(&g_sel, ITEM_RESUME);
    st(&g_screen, SCREEN_QUIT);
    st(&g_open, on);
    stick_dir = stick_x = 0;
    drain_button = on ? -1 : via_button;
    if (drain_button < 0) input_release(!on);
    rt_log("menu: quit panel %s", on ? "opened" : "closed");
}

static void close_panel(void) { set_open(0); }

// The quit panel's PC Settings: the host page at its first tab; and back from it to the quit panel.
static void page_open(void) {
    st(&g_prompt, PROMPT_NONE);
    st(&g_leave_after, 0);
    set_tab(0);
    st(&g_screen, SCREEN_SETTINGS);
    rt_log("menu: PC Settings opened");
}

static void page_close(void) {
    st(&g_capture, 0);
    st(&g_prompt, PROMPT_NONE);
    st(&g_leave_after, 0);
    st(&g_screen, SCREEN_QUIT);
    st(&g_sel, ITEM_SETTINGS);
    rt_log("menu: PC Settings closed");
}

// 1 while the host page is on screen
static int on_page(void) { return ld(&g_open) && ld(&g_screen) == SCREEN_SETTINGS; }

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

// After Apply, or the display prompt's answer: a failed save shows its reason; the leave prompt's Apply closes the
// page once nothing is left to answer.
static void after_apply(void) {
    if (menu_previewing()) return;
    if (ld(&settings_save_failed)) {
        st(&g_leave_after, 0);
        st(&g_prompt, PROMPT_FAILED);
    } else if (ld(&g_leave_after)) {
        st(&g_leave_after, 0);
        page_close();
    }
}

static void apply(void) {
    settings_apply();
    after_apply();
}

static void preview_finish(int keep) {
    settings_preview_finish(keep);
    after_apply();
}

void menu_check_display(void) {
    uint64_t until = __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE);
    if (until && plat_now_ns() >= until) {   // the host page's prompt, or else the game's page's, which is told
        if (on_page()) preview_finish(0);
        else {
            settings_preview_finish(0);
            settings_page_applied();
        }
    }
    // Apply on the PC Settings page made of the game's widgets (settings_page.c), which runs on the game thread, and its
    // display prompt's answer (1 keep, 2 go back); each tells the page when it is done.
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
        if (!a || a == &settings_map_act) return;   // Map controls: the page opens it itself
        if (a->pick == settings_ui_reset_tab) settings_reset_tab(tab);
        else if (d && a->step) a->step(d);
        else if (!d) a->pick();
    }
}

// ---- moving
static void move(int d) {
    if (ld(&g_screen) == SCREEN_QUIT) {   // PC Settings is skipped while greyed out
        int i = (ld(&g_sel) + d + ITEM_COUNT) % ITEM_COUNT;
        if (i == ITEM_SETTINGS && settings_page_is_open()) i = (i + d + ITEM_COUNT) % ITEM_COUNT;
        st(&g_sel, i);
    } else {
        int n = settings_tabs[ld(&g_tab)].n + 1;   // the rows and Apply
        set_row((ld(&g_row) + d + n) % n);
    }
}

static void switch_tab(int d) {
    if (ld(&g_screen) != SCREEN_SETTINGS || ld(&g_tab) == TAB_MAP) return;
    set_tab((ld(&g_tab) + d + settings_tab_count()) % settings_tab_count());
}

// The Controls tab's Map controls row: the page of bindings, at its first row. Changes on either wait for Apply.
static void map_open(void) { set_tab(TAB_MAP); }
void settings_ui_map_open(void) { map_open(); }

static void back(void) {
    if (ld(&g_screen) == SCREEN_SETTINGS && ld(&g_tab) == TAB_MAP) {   // back to the Controls tab, changes kept
        st(&g_tab, TAB_CONTROLS);
        st(&g_scroll, 0);
        set_row(MAP_ROW);
    } else if (ld(&g_screen) == SCREEN_SETTINGS && settings_any_pending()) {
        st(&g_prompt_sel, LEAVE_APPLY);
        st(&g_prompt, PROMPT_LEAVE);
    } else if (ld(&g_screen) == SCREEN_SETTINGS) {
        page_close();
    } else {
        close_panel();
    }
}

// Left / right on the page: d -1 or 1; wrap: A, which steps forward and goes round to the first value after the last.
static void change(int d, int wrap) {
    if (ld(&g_screen) != SCREEN_SETTINGS) return;
    int tab = ld(&g_tab), r = ld(&g_row), n = settings_tabs[tab].n, b = cur_action();
    if (r >= n) return;
    const Row *row = &settings_tabs[tab].rows[r];
    if (b >= 0) {
        if (wrap && !cfg_from_env(input_bind_cfg(b, bind_col(b)))) st(&g_capture, 1);
        else if (!wrap && input_action_has_pad(b)) st(&g_col, d < 0 ? BIND_KEY : BIND_PAD);
    } else if (row->act) {
        if (wrap) row->act->pick();
        else if (row->act->step) row->act->step(d);
    } else if (!settings_row_unused(row)) {
        settings_step(tab, r, d, wrap);
    }
}

static void pick(void) {
    if (ld(&g_screen) == SCREEN_SETTINGS) {
        if (ld(&g_row) == settings_tabs[ld(&g_tab)].n) apply();
        else change(1, 1);
        return;
    }
    switch (ld(&g_sel)) {
    case ITEM_RESUME: close_panel(); break;
    case ITEM_SETTINGS:
        if (!settings_page_is_open()) page_open();
        break;
    case ITEM_QUIT:
        rt_log("menu: quit game");
        gfx_window_closed();   // as closing the window: saves still being written finish first
        break;
    }
}

// ---- the page's prompts
static void prompt_pick(void) {
    int prompt = ld(&g_prompt);
    st(&g_prompt, PROMPT_NONE);
    if (prompt != PROMPT_LEAVE) return;
    switch (ld(&g_prompt_sel)) {
    case LEAVE_APPLY:
        st(&g_leave_after, 1);
        apply();
        break;
    case LEAVE_DISCARD:
        st(&g_capture, 0);
        settings_discard();
        page_close();
        break;
    default: break;
    }
}

// The input the panels act on
enum { IN_NONE, IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_OK, IN_BACK, IN_PREV, IN_NEXT, IN_CLEAR };

static void act(int in) {
    if (in == IN_NONE) return;
    if (ld(&g_prompt) != PROMPT_NONE) {
        if (in == IN_OK) prompt_pick();
        else if (in == IN_BACK) st(&g_prompt, PROMPT_NONE);
        else if (ld(&g_prompt) == PROMPT_LEAVE && (in == IN_LEFT || in == IN_RIGHT || in == IN_UP || in == IN_DOWN)) {
            int d = in == IN_LEFT || in == IN_UP ? -1 : 1;
            st(&g_prompt_sel, (ld(&g_prompt_sel) + d + LEAVE_COUNT) % LEAVE_COUNT);
        }
        return;
    }
    switch (in) {
    case IN_UP: move(-1); break;
    case IN_DOWN: move(1); break;
    case IN_LEFT: change(-1, 0); break;
    case IN_RIGHT: change(1, 0); break;
    case IN_OK: pick(); break;
    case IN_BACK: back(); break;
    case IN_PREV: switch_tab(-1); break;
    case IN_NEXT: switch_tab(1); break;
    case IN_CLEAR: bind_clear(); break;
    }
}

// A key or gamepad button press as the panels read it: the Switch buttons it is bound to, B before A and the
// directions; the fixed keys after them.
static int input_of(const SDL_Event *e) {
    uint64_t b = input_event_buttons(e);
    if (b & NPAD_B) return IN_BACK;
    if (b & NPAD_A) return IN_OK;
    if (b & (NPAD_UP | (uint64_t)NPAD_STICK_L_DIRS << 1)) return IN_UP;
    if (b & (NPAD_DOWN | (uint64_t)NPAD_STICK_L_DIRS << 3)) return IN_DOWN;
    if (b & (NPAD_LEFT | (uint64_t)NPAD_STICK_L_DIRS)) return IN_LEFT;
    if (b & (NPAD_RIGHT | (uint64_t)NPAD_STICK_L_DIRS << 2)) return IN_RIGHT;
    if (b & NPAD_L) return IN_PREV;
    if (b & NPAD_R) return IN_NEXT;
    if (b & NPAD_X) return IN_CLEAR;
    if (e->type != SDL_EVENT_KEY_DOWN) return IN_NONE;
    switch (e->key.scancode) {
    case SDL_SCANCODE_UP: return IN_UP;
    case SDL_SCANCODE_DOWN: return IN_DOWN;
    case SDL_SCANCODE_LEFT: return IN_LEFT;
    case SDL_SCANCODE_RIGHT: return IN_RIGHT;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return IN_OK;
    case SDL_SCANCODE_ESCAPE: return IN_BACK;
    case SDL_SCANCODE_PAGEUP: return IN_PREV;
    case SDL_SCANCODE_PAGEDOWN: return IN_NEXT;
    case SDL_SCANCODE_DELETE: return IN_CLEAR;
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
// the game: it went to the game before the second came. On the PC Settings page the pair acts as B.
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

// F1: opens the quit panel, or closes it; on the PC Settings page it acts as B
static void quit_toggle(void) {
    if (ld(&g_capture)) st(&g_capture, 0);   // a Map controls cell waiting: F1 cancels it
    else if (!ld(&g_open)) set_open(1);
    else if (ld(&g_screen) == SCREEN_QUIT) close_panel();
    else act(IN_BACK);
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
    } else if (ld(&g_screen) == SCREEN_QUIT) {
        combo = COMBO_CLOSE;
    } else {   // the page: B, and the pair eaten until both are up
        combo = COMBO_OPENED;
        act(IN_BACK);
    }
    return 1;
}

static void mouse(const SDL_Event *e);

// While a Map controls cell waits for its input (g_capture, or g_page_capture for the page made of the game's widgets):
// the next key, for a keyboard cell, or gamepad button or trigger pressed past half way, for a gamepad cell, becomes
// its binding. Escape or an input of the other kind cancels, and on the host page a click; F11 still switches
// fullscreen. Inputs the panels keep
// (input_bind_code_ok) are ignored. The page's capture ends by letting go of every input the game saw held, as the
// A that started it was held then and its release was kept from the game.
static volatile int32_t g_page_capture;   // 1 + action * 2 + device while the page's capture waits
void menu_page_capture(int a, int dev) { st(&g_page_capture, a < 0 ? 0 : 1 + a * 2 + dev); }
int menu_page_capturing(void) { return ld(&g_page_capture); }

static void capture_end(volatile int32_t *flag, int a, int dev, int code) {
    st(flag, 0);
    if (code >= 0) settings_bind_capture(a, dev, code);
    if (flag == &g_page_capture) input_release(0);
}

static int capture_into(const SDL_Event *e, volatile int32_t *flag, int a, int dev) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) return 0;
        if (e->key.repeat) return 1;
        if (dev != BIND_KEY || e->key.scancode == SDL_SCANCODE_ESCAPE) capture_end(flag, a, dev, -1);
        else if (input_bind_code_ok(BIND_KEY, e->key.scancode)) capture_end(flag, a, BIND_KEY, e->key.scancode);
        return 1;
    case SDL_EVENT_KEY_UP: return e->key.scancode != SDL_SCANCODE_F11;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (dev != BIND_PAD) capture_end(flag, a, dev, -1);
        else if (input_bind_code_ok(BIND_PAD, e->gbutton.button)) capture_end(flag, a, BIND_PAD, e->gbutton.button);
        return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (dev == BIND_PAD && e->gaxis.value > 16384) {
            if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) capture_end(flag, a, BIND_PAD, BIND_PAD_LTRIGGER);
            if (e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) capture_end(flag, a, BIND_PAD, BIND_PAD_RTRIGGER);
        }
        return 1;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:   // a click cancels the host page's capture
        if (flag == &g_capture) st(flag, 0);
        return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        return 1;
    }
    return 0;
}

static int capture_event(const SDL_Event *e) {
    int a = cur_action();
    if (a < 0) {
        st(&g_capture, 0);
        return 0;
    }
    return capture_into(e, &g_capture, a, bind_col(a));
}

// A keyboard, gamepad or mouse event, which an open panel keeps from the game
static int is_input(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: case SDL_EVENT_GAMEPAD_AXIS_MOTION: case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_WHEEL:
        return 1;
    }
    return 0;
}

int menu_sdl_event(const SDL_Event *e) {
    // The host page's display prompt: A keeps the new display, B and F1 go back to the old one. The game's page asks in
    // the game's own dialog, which gets the keys.
    if (menu_previewing() && on_page()) {
        int in = e->type == SDL_EVENT_KEY_DOWN && e->key.repeat ? IN_NONE : input_of(e);
        if (in == IN_OK) preview_finish(1);
        else if (in == IN_BACK || (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F1))
            preview_finish(0);
        else if (e->type == SDL_EVENT_MOUSE_MOTION || e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) mouse(e);
        return is_input(e) && !(e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F11);
    }
    int pc = ld(&g_page_capture);
    if (pc && !ld(&g_open)) return capture_into(e, &g_page_capture, (pc - 1) / 2, (pc - 1) % 2);
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F1) {
        if (!e->key.repeat) quit_toggle();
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
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) stick(&stick_x, e->gaxis.value, IN_LEFT, IN_RIGHT);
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

// ---- the panels, in units of `scale` pixels (ui_paint.h), in the palette every host panel shares
#define ADV 4                           // a character's width on average, for text cut to a count of characters
#define REF_H UI_REF_H
#define MARGIN 8
#define TITLE_Y 7
#define HEAD_H 21                       // the title band
// quit panel
#define QUIT_W 212
#define ITEMS_Y (HEAD_H + 8)
#define ITEM_H 15
#define NOTE_Y (ITEMS_Y + ITEM_COUNT * ITEM_H + 6)
#define QUIT_H (NOTE_Y + 10 + 8)
// the PC Settings page
#define PAGE_W 372
#define TABS_Y (HEAD_H + 6)
#define TAB_H 13
#define HINT_W 24                       // the shoulder hints either side of the tabs
#define ROWS_Y (TABS_Y + TAB_H + 6)
#define ROW_H 14
#define APPLY_Y (ROWS_Y + ROWS_MAX * ROW_H + 3)
#define APPLY_W 150
#define DESC_Y (APPLY_Y + ITEM_H + 5)
#define DESC_LINES 4
#define DESC_LH 9
#define BAR_Y (DESC_Y + DESC_LINES * DESC_LH + 7)
#define BAR_H 13
#define PAGE_H (BAR_Y + BAR_H)
#define VALUE_W 190                     // the value column: "<", the text centred, ">"
#define VALUE_X (PAGE_W - MARGIN - VALUE_W - 4)
#define KEY_X 112                       // the Map controls page's keyboard and gamepad columns
#define KEY_W 124
#define PAD_X (KEY_X + KEY_W + 2)
#define PAD_W (PAGE_W - MARGIN - PAD_X)
// the prompts, over the middle of the page
#define BOX_W 260
#define BOX_H 74
#define BOX_X ((PAGE_W - BOX_W) / 2)
#define BOX_Y ((PAGE_H - BOX_H) / 2)
#define BOX_BTN_W 76
_Static_assert(PAGE_H <= REF_H, "the page fits the height a panel is laid out in");

static int panel_w(int screen) { return screen == SCREEN_SETTINGS ? PAGE_W : QUIT_W; }
static int panel_h(int screen) { return screen == SCREEN_SETTINGS ? PAGE_H : QUIT_H + (settings_any_restart_due() ? 10 : 0); }

static const char *T(const char *s) { return menu_ascii(menu_label(s)); }   // the panels' text is ASCII
static void text_c(const Canvas *cv, float x, float w, float y, const char *s, Rgb c) {
    ui_text_c(cv, x, w, y, s, c, UI_FONT_BODY);
}

// The length of s's first line when lines are broken at spaces to fit w units
static int wrap_next(const char *s, float w) {
    int n = (int)strlen(s);
    if (ui_text_wn(s, n, UI_FONT_BODY) <= w) return n;
    int fit = 0, space = 0;   // the longest prefix that fits, and the last space within it
    while (fit < n && ui_text_wn(s, fit + 1, UI_FONT_BODY) <= w) {
        fit++;
        if (s[fit] == ' ') space = fit;
    }
    return space ? space : fit ? fit : 1;
}

// The lines s takes in w units, broken as text_wrap breaks them
static int wrap_lines(const char *s, int w) {
    int l = 0;
    for (; *s; l++) {
        s += wrap_next(s, (float)w);
        while (*s == ' ') s++;
    }
    return l;
}

// Up to `lines` lines of s, broken at spaces to fit w units, from (x, y).
static void text_wrap(const Canvas *cv, int x, int y, int w, int lines, const char *s, Rgb c) {
    for (int l = 0; l < lines && *s; l++, y += DESC_LH) {
        int n = wrap_next(s, (float)w);
        char line[256];
        snprintf(line, sizeof line, "%.*s", n < (int)sizeof line ? n : (int)sizeof line - 1, s);
        ui_text_at(cv, x, y, line, c);
        s += n;
        while (*s == ' ') s++;
    }
}

// The cursor: the item tinted with the accent and outlined in it
static void cursor(const Canvas *cv, int x, int y, int w, int h) {
    ui_round(cv, x, y, w, h, UI_RADIUS_S, UI_ACCENT, 0.16f);
    ui_round_line(cv, x, y, w, h, UI_RADIUS_S, 0.35f, UI_ACCENT, 0.85f);
}

// A button without the cursor: a faint raised surface, its edge in c when it asks for attention
static void button(const Canvas *cv, int x, int y, int w, int h, const Rgb *edge) {
    ui_round(cv, x, y, w, h, UI_RADIUS_S, UI_WHITE, 0.06f);
    if (edge) ui_round_line(cv, x, y, w, h, UI_RADIUS_S, 0.35f, *edge, 0.75f);
}

// A primary button with the cursor: filled with the accent
static void button_on(const Canvas *cv, int x, int y, int w, int h) {
    ui_round(cv, x, y, w, h, UI_RADIUS_S, UI_ACCENT, 1);
}

static void divider(const Canvas *cv, int x, int y, int w) { ui_round(cv, x, y, w, 0.35f, 0, UI_WHITE, 0.08f); }

// The panel's scale in a window of sw x sh pixels (0: it does not fit), and its size in pixels
static float panel_px(int screen, int sw, int sh, int *w, int *h) {
    return ui_panel_size(panel_w(screen), panel_h(screen), sw, sh, w, h);
}

static float panel_scale(int screen, int sw, int sh) {
    int w, h;
    return panel_px(screen, sw, sh, &w, &h);
}

// ---- the mouse
// Window position (x, y) in window units as panel units (*u, *v); 0 when no panel fits the window. The panel sits in
// the middle of the window's pixels as gfx_present.c draw_menu places it (the swapchain follows the window's size in
// pixels).
static int to_panel(SDL_Window *win, float x, float y, float *u, float *v) {
    int pw = 0, ph = 0, screen = ld(&g_screen);
    if (!win || !SDL_GetWindowSizeInPixels(win, &pw, &ph)) return 0;
    int mw, mh;
    float s = panel_px(screen, pw, ph, &mw, &mh);
    if (!s) return 0;
    float d = SDL_GetWindowPixelDensity(win);
    if (!(d > 0)) d = 1;
    *u = (x * d - (float)((pw - mw) / 2)) / s;
    *v = (y * d - (float)((ph - mh) / 2)) / s;
    return 1;
}

static int inside(float u, float v, int x, int y, int w, int h) { return u >= x && u < x + w && v >= y && v < y + h; }

// The prompt button of count under (u, v) as box_button places them, -1 for none
static int box_button_at(float u, float v, int count) {
    int gap = (BOX_W - count * BOX_BTN_W) / (count + 1);
    for (int i = 0; i < count; i++)
        if (inside(u, v, BOX_X + gap + i * (BOX_BTN_W + gap), BOX_Y + BOX_H - 19, BOX_BTN_W, ITEM_H - 3)) return i;
    return -1;
}

static int bar_hint_at(float u);   // the button bar's hint under u: IN_BACK, IN_OK or IN_NONE (painting, below)

// B or A from the button bar: on the display prompt Revert or Keep
static void bar_act(int in) {
    if (in == IN_NONE) return;
    if (menu_previewing()) preview_finish(in == IN_OK);
    else act(in);
}

// Moves the first row shown of a tab longer than the page by d, leaving the cursor where it is
static void scroll_rows(int d) {
    int tab = ld(&g_tab), max = settings_tabs[tab].n - rows_vis(tab), sc = ld(&g_scroll) + d;
    st(&g_scroll, sc < 0 ? 0 : sc > max ? max : sc);
}

static void page_mouse(const SDL_Event *e, float u, float v, int click, int right, int wheel) {
    if (v >= BAR_Y && v < BAR_Y + BAR_H) {
        if (click && !right) bar_act(bar_hint_at(u));
        return;
    }
    if (menu_previewing()) {   // Keep / Revert
        int i = box_button_at(u, v, 2);
        if (click && !right && i >= 0) preview_finish(i == 0);
        return;
    }
    if (ld(&g_prompt) == PROMPT_LEAVE) {   // hovering picks the button; a right click keeps editing
        int i = box_button_at(u, v, LEAVE_COUNT);
        if (i >= 0) st(&g_prompt_sel, i);
        if (click && right) st(&g_prompt, PROMPT_NONE);
        else if (click && i >= 0) prompt_pick();
        return;
    }
    if (ld(&g_prompt) == PROMPT_FAILED) {
        if (click && (right || box_button_at(u, v, 1) == 0)) st(&g_prompt, PROMPT_NONE);
        return;
    }
    int tab = ld(&g_tab);
    const Tab *t = &settings_tabs[tab];
    if (wheel) {
        if (t->n > rows_vis(tab) && e->wheel.y != 0) scroll_rows(e->wheel.y > 0 ? -1 : 1);
        return;
    }
    if (v >= TABS_Y && v < TABS_Y + TAB_H && !right) {   // the tabs, the shoulder hints, or Map controls' way back
        if (!click) return;
        if (tab == TAB_MAP) {
            if (u >= MARGIN && u < MARGIN + 2 + ui_text_w(T("Controls"))) back();
            return;
        }
        int count = settings_tab_count(), tw = (PAGE_W - 2 * MARGIN - 2 * HINT_W) / count, x0 = MARGIN + HINT_W;
        if (u >= MARGIN && u < x0) switch_tab(-1);
        else if (u >= x0 + count * tw && u < PAGE_W - MARGIN) switch_tab(1);
        else if (u >= x0 && u < x0 + count * tw && (int)((u - x0) / tw) != tab) set_tab((int)((u - x0) / tw));
        return;
    }
    int sc = ld(&g_scroll), vis = rows_vis(tab);
    for (int i = sc; i < t->n && i < sc + vis; i++) {
        if (!inside(u, v, MARGIN, ROWS_Y + (i - sc + rows_top(tab)) * ROW_H, PAGE_W - 2 * MARGIN, ROW_H - 2)) continue;
        const Row *r = &t->rows[i];
        st(&g_row, i);
        if (r->bind) {   // a Map controls cell: hovering picks its column, a click waits for its input, a right click clears
            int a = r->bind - 1;
            int col = u >= PAD_X && u < PAD_X + PAD_W ? BIND_PAD : u >= KEY_X && u < KEY_X + KEY_W ? BIND_KEY : -1;
            if (col == BIND_PAD && !input_action_has_pad(a)) col = -1;
            if (col >= 0) st(&g_col, col);
            if (click && col >= 0) {
                if (right) bind_clear();
                else if (!cfg_from_env(input_bind_cfg(a, col))) st(&g_capture, 1);
            }
            return;
        }
        if (!click) return;
        // "<" and ">" step without going round; elsewhere a click is A, which goes round (or picks an action)
        int minus = u >= VALUE_X && u < VALUE_X + 12, plus = u >= VALUE_X + VALUE_W - 12 && u < VALUE_X + VALUE_W;
        if (right || minus) change(-1, 0);
        else change(1, !plus);
        return;
    }
    if (inside(u, v, (PAGE_W - APPLY_W) / 2, APPLY_Y, APPLY_W, ITEM_H - 3)) {
        st(&g_row, t->n);
        if (click && !right) apply();
        return;
    }
    if (click && right) back();
}

static void mouse(const SDL_Event *e) {
    int click = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN, wheel = e->type == SDL_EVENT_MOUSE_WHEEL;
    if (e->type != SDL_EVENT_MOUSE_MOTION && !click && !wheel) return;
    int right = click && e->button.button == SDL_BUTTON_RIGHT;
    if (click && e->button.button != SDL_BUTTON_LEFT && !right) return;
    float x = wheel ? e->wheel.mouse_x : click ? e->button.x : e->motion.x;
    float y = wheel ? e->wheel.mouse_y : click ? e->button.y : e->motion.y;
    SDL_WindowID id = wheel ? e->wheel.windowID : click ? e->button.windowID : e->motion.windowID;
    float u, v;
    if (!to_panel(SDL_GetWindowFromID(id), x, y, &u, &v)) return;
    if (ld(&g_screen) == SCREEN_SETTINGS) {
        page_mouse(e, u, v, click, right, wheel);
        return;
    }
    if (wheel || right || u < MARGIN || u >= QUIT_W - MARGIN) return;
    for (int i = 0; i < ITEM_COUNT; i++) {   // the quit panel: hovering selects an item, a click picks it
        if (v < ITEMS_Y + i * ITEM_H || v >= ITEMS_Y + i * ITEM_H + ITEM_H - 2) continue;
        if (i == ITEM_SETTINGS && settings_page_is_open()) return;   // greyed out
        st(&g_sel, i);
        if (click) pick();
        return;
    }
}

// ---- test hook
// PLUCKOMP_MENU_TEST=<present>: at that present the quit panel opens, then the PC Settings page at each tab in turn,
// the Map controls page and the leave prompt; each page's window image is saved as menu-test-quit.png,
// menu-test-<tab>.png and menu-test-leave.png in PLUCKOMP_MENU_TEST_DIR (default: the working directory). A page is
// shot once it is on screen: menu_paint counts the presents that record the panel (g_paints), and the shot is asked for after the
// second paint that began after the page was set (the first may have read the page before), so the present that
// takes it (the one after the request, gfx_present.c present_image) shows that page. The next page waits until the
// shot is saved and at least 10 game presents have passed, so slow presents (after a load, under gamescope) cannot
// shift the pages. 30 presents after the last shot the panel closes. The game's input is left alone (no
// input_release), so a run with an input script keeps its clock; nothing is staged or saved.
static volatile uint32_t g_paints;   // menu_paint: presents that recorded the panel, on the present thread

#define TEST_MIN_PRESENTS 10    // game presents a page stays at least
#define TEST_TIMEOUT 600        // game presents a page waits for its shot before the hook gives it up

static void test_shot_name(int page, int pages, char *name, size_t cap) {
    if (!page) snprintf(name, cap, "quit");
    else if (page == pages) snprintf(name, cap, "leave");
    else snprintf(name, cap, "%s", settings_tabs[page == pages - 1 ? TAB_MAP : page - 1].name);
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
    int pages = settings_tab_count() + 2;   // the quit panel is 0, then the tabs, Map controls and the leave prompt
    if (closing) {
        if (n >= closing) {
            st(&g_prompt, PROMPT_NONE);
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
    st(&g_screen, page ? SCREEN_SETTINGS : SCREEN_QUIT);
    st(&g_sel, ITEM_RESUME);
    st(&g_tab, page == 0 || page == pages ? 0 : page == pages - 1 ? TAB_MAP : page - 1);
    st(&g_row, 0);
    st(&g_scroll, 0);
    st(&g_prompt_sel, LEAVE_APPLY);
    st(&g_prompt, page == pages ? PROMPT_LEAVE : PROMPT_NONE);
    st(&g_open, 1);
    paints0 = __atomic_load_n(&g_paints, __ATOMIC_ACQUIRE);
    since = n;
    asked = 0;
}

// ---- painting
static int paint_screen;   // the present thread: the screen menu_layout sized, which menu_paint then draws

int menu_layout(int sw, int sh, int *w, int *h) {
    if (!ld(&g_open)) return 0;
    int screen = ld(&g_screen);
    if (!panel_px(screen, sw, sh, w, h)) return 0;
    paint_screen = screen;
    return 1;
}

// The title, at the left of the title band over a divider, with a DEBUG badge in its top right corner while
// settings.ini turns the Debug tab on
static void header(const Canvas *cv, int w, const char *title) {
    ui_text_ex(cv, MARGIN + 2, TITLE_Y, T(title), UI_TEXT, UI_FONT_TITLE);
    divider(cv, MARGIN, HEAD_H, w - 2 * MARGIN);
    if (debug_menu_on()) {
        float bw = ui_text_wf("DEBUG", UI_FONT_SMALL_BOLD) + 6;
        ui_round(cv, w - MARGIN - bw, TITLE_Y - 1, bw, 9, 4.5f, UI_WARN, 0.18f);
        ui_text_ex(cv, w - MARGIN - bw + 3, TITLE_Y, "DEBUG", UI_WARN, UI_FONT_SMALL_BOLD);
    }
}

static void paint_quit(const Canvas *cv) {
    int sel = ld(&g_sel);
    header(cv, QUIT_W, "Pluckomp");
    for (int i = 0; i < ITEM_COUNT; i++) {
        int y = ITEMS_Y + i * ITEM_H, grey = i == ITEM_SETTINGS && settings_page_is_open();
        if (i == sel) cursor(cv, MARGIN, y, QUIT_W - 2 * MARGIN, ITEM_H - 3);
        else button(cv, MARGIN, y, QUIT_W - 2 * MARGIN, ITEM_H - 3, NULL);
        ui_text_c(cv, MARGIN, QUIT_W - 2 * MARGIN, y + 2.5f, T(item_text[i]), grey ? UI_TEXT3 : UI_TEXT,
                  i == sel ? UI_FONT_BOLD : UI_FONT_BODY);
    }
    // Where else the settings are, or why PC Settings is greyed out
    ui_text_c(cv, 0, QUIT_W, NOTE_Y, T(settings_page_is_open() ? "PC Settings is open in Options" :
                                      "Also in Options > PC Settings"), UI_TEXT3, UI_FONT_SMALL);
    if (settings_any_restart_due()) ui_text_c(cv, 0, QUIT_W, NOTE_Y + 10, T("Restart to apply"), UI_WARN, UI_FONT_SMALL);
}

// Input names as input.c spells them ("RETURN / SPACE", "D-PAD UP") in title case ("Return / Space", "D-Pad Up"). A
// word of letters keeps only its first capital, unless it is one letter or two without a vowel, which name a button
// ("A", "L", "ZL", "ZR").
static void title_case(char *s) {
    for (char *w = s; *w;) {
        char *e = w;
        int letters = 1, vowel = 0;
        for (; *e && *e != ' ' && *e != '-' && *e != '/'; e++) {
            letters &= (*e >= 'A' && *e <= 'Z') || (*e >= 'a' && *e <= 'z');
            vowel |= strchr("AEIOUaeiou", *e) != NULL;
        }
        if (letters && (e - w > 2 || (e - w == 2 && vowel)))
            for (char *c = w + 1; c < e; c++) *c = (char)(*c >= 'A' && *c <= 'Z' ? *c - 'A' + 'a' : *c);
        w = *e ? e + 1 : e;
    }
}

// A Map controls row at y: the action, its keys, its gamepad inputs (a stick direction: the stick, dimmed). The cell
// with the cursor is outlined on the selected row.
static void paint_bind(const Canvas *cv, int a, int y, int selected) {
    char name[32];
    snprintf(name, sizeof name, "%s", input_action_label(a));
    title_case(name);
    ui_text_at(cv, MARGIN + 6, y + 2, name, UI_TEXT);
    int col = bind_col(a), capture = selected && ld(&g_capture);
    for (int d = BIND_KEY; d <= BIND_PAD; d++) {
        int x = d == BIND_KEY ? KEY_X : PAD_X, w = d == BIND_KEY ? KEY_W : PAD_W;
        char buf[64];
        const char *v = buf;
        Rgb c = UI_TEXT2;
        if (d == BIND_PAD && !input_action_has_pad(a)) {
            v = input_action_label(a)[0] == 'L' ? "L Stick" : "R Stick";
            c = UI_TEXT3;
        } else if (capture && d == col) {
            v = d == BIND_KEY ? "Press a key" : "Press a button";
            c = UI_ACCENT;
        } else {
            int32_t p = settings_shown_bind(a, d);
            input_bind_text(d, p, buf, sizeof buf, w / ADV);
            title_case(buf);
            c = ld(&settings_bind[a][d]) ? UI_CHANGED : cfg_from_env(input_bind_cfg(a, d)) ? UI_WARN :
                p ? (selected ? UI_TEXT : UI_TEXT2) : UI_TEXT3;
        }
        if (selected && d == col) ui_round(cv, x + 2, y + 1.5f, w - 4, ROW_H - 6, UI_RADIUS_S, UI_WHITE, 0.10f);
        ui_text_c(cv, x, w, y + 2, v, c, capture && d == col ? UI_FONT_BOLD : UI_FONT_BODY);
    }
}

// The help line of the Map controls row of action a
static const char *bind_desc(int a, char *buf, size_t cap) {
    char label[32];
    snprintf(label, sizeof label, "%s", input_action_label(a));
    title_case(label);
    int dev = bind_col(a);
    char ok[32], clear[32];
    if (ld(&g_capture)) {
        snprintf(buf, cap, dev == BIND_KEY ? "Press the key for %s. Escape cancels."
                                           : "Press the gamepad button or trigger for %s. Escape cancels.", label);
    } else if (ld(&settings_locked_binding) == 1 + a * 2 + dev) {
        snprintf(buf, cap, "That input is locked to another action by an environment variable. Choose a different input.");
    } else if (cfg_from_env(input_bind_cfg(a, dev))) {
        snprintf(buf, cap, "%s is set in the environment, which wins over this page.", input_bind_cfg(a, dev));
    } else {
        snprintf(buf, cap, "Left / Right pick a column. %s, then press the new key or button. %s or Delete clears.%s",
                 input_button_hint(INPUT_ACT_A, ok, sizeof ok), input_button_hint(INPUT_ACT_X, clear, sizeof clear),
                 input_action_has_pad(a) ? "" : " The gamepad's stick always works.");
    }
    return buf;
}

// A row's help line: an environment override, a restart due, the reason it has no effect, else its description
static void row_help(const Canvas *cv, int tab, int sel, const Row *r) {
    int x = MARGIN + 4, w = PAGE_W - 2 * MARGIN - 8;
    const char *unused = r->act ? NULL : settings_row_unused(r);
    if (!r->act && cfg_from_env(r->key)) {
        char note[160];
        snprintf(note, sizeof note, "%s is set in the environment, which wins over this page.", r->key);
        text_wrap(cv, x, DESC_Y, w, DESC_LINES, note, UI_WARN);
    } else if (!r->act && !ld(&settings_pending[tab][sel]) && settings_restart_due(tab, sel)) {
        text_wrap(cv, x, DESC_Y, w, DESC_LINES, menu_spanish() ?
                  "Guardado. El juego usa este valor desde su proximo inicio: sal del juego y vuelve a abrirlo." :
                  "Saved. The game uses this value from its next start: quit the game and start it again.", UI_WARN);
    } else if (unused) {
        text_wrap(cv, x, DESC_Y, w, DESC_LINES, unused, UI_WARN);
    } else {
        text_wrap(cv, x, DESC_Y, w, DESC_LINES, r->act ? r->desc : menu_ascii(menu_help(r->key, r->desc)), UI_TEXT2);
    }
}

// The button bar's hints for what is on the page: B's, A's, and whether the tab switch shows
static void bar_texts(const char **ok_text, const char **back_text, int *tabs) {
    *tabs = 0;
    if (menu_previewing()) *ok_text = "Keep", *back_text = "Revert";
    else if (ld(&g_prompt) == PROMPT_LEAVE) *ok_text = "Confirm", *back_text = "Keep editing";
    else if (ld(&g_prompt) == PROMPT_FAILED) *ok_text = "OK", *back_text = "Back";
    else {
        *ok_text = "Confirm", *back_text = "Back";
        *tabs = ld(&g_tab) != TAB_MAP && settings_tab_count() > 1;
    }
}

// The bar's text into line, and the units its B part (*back_w) and its B and A parts (*ok_end) take from its start
static void bar_line(char *line, size_t cap, int *back_w, int *ok_end) {
    const char *ok_text, *back_text;
    int tabs;
    char a[32], b[32], part[96];
    bar_texts(&ok_text, &back_text, &tabs);
    snprintf(part, sizeof part, "%s %s", input_button_hint(INPUT_ACT_B, b, sizeof b), T(back_text));
    *back_w = ui_text_w(part);
    int n = snprintf(line, cap, "%s   %s %s", part, input_button_hint(INPUT_ACT_A, a, sizeof a), T(ok_text));
    *ok_end = ui_text_w(line);
    if (tabs && n > 0 && n < (int)cap) snprintf(line + n, cap - n, "   %s %s", input_shoulder_text(), T("Tab"));
}

static void hint_bar(const Canvas *cv) {
    char line[160];
    int back_w, ok_end;
    bar_line(line, sizeof line, &back_w, &ok_end);
    divider(cv, MARGIN, BAR_Y - 2, PAGE_W - 2 * MARGIN);
    ui_text_at(cv, PAGE_W - MARGIN - ui_text_w(line), BAR_Y + 2, line, UI_TEXT2);
}

static int bar_hint_at(float u) {
    char line[160];
    int back_w, ok_end;
    bar_line(line, sizeof line, &back_w, &ok_end);
    float x = u - (PAGE_W - MARGIN - ui_text_w(line)), gap = ui_text_wf("  ", UI_FONT_BODY);
    return x >= 0 && x < back_w ? IN_BACK : x >= back_w + gap && x < ok_end ? IN_OK : IN_NONE;
}

// A prompt's card over the page, the page behind it dimmed
static void box(const Canvas *cv, const char *title) {
    ui_round(cv, 0, 0, PAGE_W, PAGE_H, UI_RADIUS, UI_BLACK, 0.45f);
    ui_round(cv, BOX_X, BOX_Y, BOX_W, BOX_H, UI_RADIUS, UI_CARD_HI, 1);
    ui_round_line(cv, BOX_X, BOX_Y, BOX_W, BOX_H, UI_RADIUS, 0.35f, UI_WHITE, 0.10f);
    ui_text_c(cv, BOX_X, BOX_W, BOX_Y + 6, T(title), UI_TEXT, UI_FONT_BOLD);
    divider(cv, BOX_X + 8, BOX_Y + 19, BOX_W - 16);
}

static void box_button(const Canvas *cv, int i, int count, const char *s, int selected) {
    int gap = (BOX_W - count * BOX_BTN_W) / (count + 1), x = BOX_X + gap + i * (BOX_BTN_W + gap), y = BOX_Y + BOX_H - 19;
    if (selected) button_on(cv, x, y, BOX_BTN_W, ITEM_H - 3);
    else button(cv, x, y, BOX_BTN_W, ITEM_H - 3, NULL);
    ui_text_c(cv, x, BOX_BTN_W, y + 2.5f, T(s), selected ? UI_ON_ACCENT : UI_TEXT, selected ? UI_FONT_BOLD : UI_FONT_BODY);
}

// The display prompt, the leave prompt or a failed Apply, over the page
static void paint_prompt(const Canvas *cv) {
    char line[96];
    uint64_t until = __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE);
    if (until) {
        uint64_t now = plat_now_ns();
        unsigned left = until > now ? (unsigned)((until - now + 999999999) / 1000000000) : 0;
        box(cv, "Keep display settings?");
        snprintf(line, sizeof line, menu_spanish() ? "Se restaura en %u segundos" : "Reverting in %u seconds", left);
        text_c(cv, BOX_X, BOX_W, BOX_Y + 27, line, UI_CHANGED);
        box_button(cv, 0, 2, "Keep", 1);
        box_button(cv, 1, 2, "Revert", 0);
    } else if (ld(&g_prompt) == PROMPT_LEAVE) {
        int n = settings_pending_count();
        box(cv, "Apply your changes?");
        snprintf(line, sizeof line, menu_spanish() ? "%d %s sin aplicar" : "%d %s not applied", n,
                 menu_spanish() ? (n == 1 ? "cambio" : "cambios") : (n == 1 ? "change" : "changes"));
        text_c(cv, BOX_X, BOX_W, BOX_Y + 27, line, UI_TEXT2);
        static const char *const leave_text[LEAVE_COUNT] = {"Apply", "Discard", "Keep editing"};
        for (int i = 0; i < LEAVE_COUNT; i++) box_button(cv, i, LEAVE_COUNT, leave_text[i], i == ld(&g_prompt_sel));
    } else {
        box(cv, "Could not apply");
        text_wrap(cv, BOX_X + 8, BOX_Y + 24, BOX_W - 16, 3, ld(&settings_save_failed) == 2 ?
                  "The window could not switch modes. Try another mode or size. Your changes are still waiting." :
                  "Could not save settings.ini. Check the profile folder and its permissions, then apply again. "
                  "Your changes are still waiting.", UI_WARN);
        box_button(cv, 0, 1, "OK", 1);
    }
}

// A key or button name in a key cap, centred in w at x
static void keycap(const Canvas *cv, float x, float w, float y, const char *s) {
    if (!*s) return;
    float tw = ui_text_wf(s, UI_FONT_SMALL_BOLD), cw = tw + 6 < 10 ? 10 : tw + 6;
    ui_round(cv, x + (w - cw) / 2, y, cw, 10, 2, UI_WHITE, 0.10f);
    ui_text_c(cv, x, w, y + 1.5f, s, UI_TEXT2, UI_FONT_SMALL_BOLD);
}

// The tabs between the shoulder buttons' hints ("L" and "R", "Q" and "E", ...), or on the Map controls page the way
// back
static void tab_bar(const Canvas *cv, int tab) {
    if (tab == TAB_MAP) {
        float x = MARGIN + 2;
        ui_text_at(cv, x, TABS_Y + 3, T("Controls"), UI_TEXT2);
        x += ui_text_wf(T("Controls"), UI_FONT_BODY) + 3;
        ui_text_at(cv, x, TABS_Y + 3, ">", UI_TEXT3);
        x += ui_text_wf(">", UI_FONT_BODY) + 3;
        ui_text_ex(cv, x, TABS_Y + 3, T("Map controls"), UI_TEXT, UI_FONT_BOLD);
        return;
    }
    int count = settings_tab_count(), tw = (PAGE_W - 2 * MARGIN - 2 * HINT_W) / count;
    const char *hint = input_shoulder_text(), *slash = strchr(hint, '/');
    char left[8] = "", right[8] = "";
    if (slash) {
        int n = (int)(slash - hint);
        while (n > 0 && hint[n - 1] == ' ') n--;
        snprintf(left, sizeof left, "%.*s", n, hint);
        snprintf(right, sizeof right, "%s", slash + 1 + strspn(slash + 1, " "));
    }
    keycap(cv, MARGIN, HINT_W, TABS_Y + 1.5f, left);
    keycap(cv, PAGE_W - MARGIN - HINT_W, HINT_W, TABS_Y + 1.5f, right);
    for (int i = 0; i < count; i++) {
        int x = MARGIN + HINT_W + i * tw;
        const char *name = T(settings_tabs[i].name);
        if (i == tab) {   // the open tab: bold, a pill of the accent under it
            float w = ui_text_wf(name, UI_FONT_BOLD);
            ui_round(cv, x + (tw - w) / 2, TABS_Y + TAB_H - 1.5f, w, 1.1f, 0.55f, UI_ACCENT, 1);
        }
        ui_text_c(cv, x, tw, TABS_Y + 3, name, i == tab ? UI_TEXT : UI_TEXT2, i == tab ? UI_FONT_BOLD : UI_FONT_BODY);
    }
}

static void paint_row(const Canvas *cv, int tab, int i, int y, int on) {
    const Row *r = &settings_tabs[tab].rows[i];
    if (on) cursor(cv, MARGIN + 2, y, PAGE_W - 2 * MARGIN - 4, ROW_H - 3);
    if (r->bind) {
        paint_bind(cv, r->bind - 1, y, on);
        return;
    }
    int unused = !r->act && settings_row_unused(r) != NULL;
    ui_text_at(cv, MARGIN + 6, y + 2, T(r->label), unused ? UI_TEXT3 : UI_TEXT);
    char buf[48];
    if (r->act) {
        const char *v = T(r->act->text(buf, sizeof buf));
        text_c(cv, VALUE_X, VALUE_W, y + 2, v, r->act == &settings_map_act ? UI_TEXT3 : on ? UI_TEXT : UI_TEXT2);   // Open is a hint
        if (on && r->act->step) {
            ui_text_at(cv, VALUE_X + 2, y + 2, "<", UI_TEXT);
            ui_text_at(cv, VALUE_X + VALUE_W - 6, y + 2, ">", UI_TEXT);
        }
        return;
    }
    int idx = settings_shown_index(tab, i), due = !ld(&settings_pending[tab][i]) && settings_restart_due(tab, i);
    char lbuf[128];   // the value in Spanish, with its live state (menu_value)
    const char *v = menu_ascii(menu_value(settings_row_text(r, idx, buf, sizeof buf), lbuf, sizeof lbuf));
    char vbuf[64];
    if (due) snprintf(vbuf, sizeof vbuf, "%.21s (%s)", v, menu_spanish() ? "reiniciar" : "restart"), v = vbuf;
    Rgb vc = ld(&settings_pending[tab][i]) ? UI_CHANGED : cfg_from_env(r->key) || due ? UI_WARN : unused ? UI_TEXT3 :
             on ? UI_TEXT : UI_TEXT2;
    text_c(cv, VALUE_X, VALUE_W, y + 2, v, vc);
    if (on && !unused) {
        ui_text_at(cv, VALUE_X + 2, y + 2, "<", idx > 0 || idx < 0 ? UI_TEXT : UI_TEXT3);
        ui_text_at(cv, VALUE_X + VALUE_W - 6, y + 2, ">", idx < r->n - 1 ? UI_TEXT : UI_TEXT3);
    }
}

static void paint_settings(const Canvas *cv) {
    int tab = ld(&g_tab), sel = ld(&g_row), prompt = ld(&g_prompt) || menu_previewing();
    const Tab *t = &settings_tabs[tab];
    header(cv, PAGE_W, tab == TAB_MAP ? "Map controls" : "PC Settings");
    tab_bar(cv, tab);
    divider(cv, MARGIN, TABS_Y + TAB_H + 1, PAGE_W - 2 * MARGIN);
    int sc = ld(&g_scroll), vis = rows_vis(tab);
    if (t->controls) {
        ui_text_c(cv, KEY_X, KEY_W, ROWS_Y + 2, T("Keyboard"), UI_TEXT3, UI_FONT_SMALL_BOLD);
        ui_text_c(cv, PAD_X, PAD_W, ROWS_Y + 2, T("Gamepad"), UI_TEXT3, UI_FONT_SMALL_BOLD);
    }
    if (t->n > vis) {   // the scroll bar, in the right margin
        int top = ROWS_Y + rows_top(tab) * ROW_H, h = vis * ROW_H - 3;
        ui_round(cv, PAGE_W - MARGIN + 3, top, 1.4f, h, 0.7f, UI_WHITE, 0.06f);
        ui_round(cv, PAGE_W - MARGIN + 3, top + (float)h * sc / t->n, 1.4f, (float)h * vis / t->n, 0.7f, UI_WHITE, 0.30f);
    }
    for (int i = sc; i < t->n && i < sc + vis; i++)
        paint_row(cv, tab, i, ROWS_Y + (i - sc + rows_top(tab)) * ROW_H, i == sel && !prompt);
    // Apply (N changes), shared by every tab
    int pending = settings_pending_count(), ax = (PAGE_W - APPLY_W) / 2, on = sel == t->n && !prompt;
    char apply_text[48];
    if (!pending) snprintf(apply_text, sizeof apply_text, "%s", T("Apply"));
    else if (menu_spanish()) snprintf(apply_text, sizeof apply_text, "Aplicar (%d %s)", pending, pending == 1 ? "cambio" : "cambios");
    else snprintf(apply_text, sizeof apply_text, "Apply (%d change%s)", pending, pending == 1 ? "" : "s");
    if (on) button_on(cv, ax, APPLY_Y, APPLY_W, ITEM_H - 3);
    else button(cv, ax, APPLY_Y, APPLY_W, ITEM_H - 3, pending ? &UI_CHANGED : NULL);
    ui_text_c(cv, ax, APPLY_W, APPLY_Y + 2.5f, apply_text, on ? UI_ON_ACCENT : pending ? UI_CHANGED : UI_TEXT3,
              on || pending ? UI_FONT_BOLD : UI_FONT_BODY);
    // the help line
    divider(cv, MARGIN, DESC_Y - 4, PAGE_W - 2 * MARGIN);
    if (sel < t->n && t->rows[sel].bind) {
        char d[320];
        int a = t->rows[sel].bind - 1;
        text_wrap(cv, MARGIN + 4, DESC_Y, PAGE_W - 2 * MARGIN - 8, DESC_LINES, bind_desc(a, d, sizeof d),
                  ld(&g_capture) ? UI_ACCENT : cfg_from_env(input_bind_cfg(a, bind_col(a))) ? UI_WARN : UI_TEXT2);
    } else if (sel < t->n) {
        row_help(cv, tab, sel, &t->rows[sel]);
    } else {
        text_wrap(cv, MARGIN + 4, DESC_Y, PAGE_W - 2 * MARGIN - 8, DESC_LINES, menu_spanish() ?
                  "Guarda los valores cambiados (en amarillo) de todas las pestanas en settings.ini y los aplica." :
                  "Saves the changed values (in yellow) of every tab to settings.ini in the profile folder and puts "
                  "them in effect. Rows marked for the next start need a restart.", UI_TEXT2);
    }
    if (prompt) paint_prompt(cv);
    hint_bar(cv);   // over a prompt's dimming: it names the prompt's buttons
}

void menu_paint(uint8_t *dst, int w, int h, int bgra) {
    int W = panel_w(paint_screen), H = panel_h(paint_screen);
    Canvas cv = {dst, w, h, (float)w / (float)W, bgra, W};
    ui_clear(&cv);
    ui_round(&cv, 0, 0, W, H, UI_RADIUS, UI_CARD, UI_CARD_ALPHA);
    ui_round_line(&cv, 0, 0, W, H, UI_RADIUS, 0.35f, UI_WHITE, 0.10f);
    if (paint_screen == SCREEN_SETTINGS) paint_settings(&cv);
    else paint_quit(&cv);
    // the test hook's sign that the page is on screen: the recording without pixels (gfx_present.c stage_panel) comes
    // once every present, the painting itself only when the page changed
    if (!dst) __atomic_fetch_add(&g_paints, 1, __ATOMIC_RELEASE);
}
