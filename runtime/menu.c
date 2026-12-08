// The F1 menu: a panel in the middle of the window, drawn over the game picture. Its main screen has Resume, Settings
// and Quit game; Settings is a screen of tabs (Game, Display) whose rows change settings in <profile>/settings.ini
// through cfg_set (cfg.c). A changed value is only shown (in blue) until Apply saves every changed value and puts it in
// effect; Back, or closing the menu, drops values not applied. Each row says whether Apply puts it in effect at once
// or it is used at the next start. A row of the second kind whose applied value differs from the one the game started
// with shows RESTART beside its value, and the main screen says a restart is due (restart_due).
//
// With `debug_menu = 1` in settings.ini (debug_warp.c, set by hand only) a third tab, Debug, holds action rows: they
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
// Gamepad: the d-pad or the left stick moves and changes, A (the east button, as input.c maps it) picks or steps,
// B (south) goes back or closes, L / R switch tabs.
// Mouse: hovering an item selects it; a left click picks it, or on a row steps its value (on "<" back, elsewhere
// forward); a right click on a row steps back; a click on a tab opens it.
//
// The FPS overlay (PLUCKOMP_FPS_OVERLAY, a row of the Display tab) is drawn by the same code: a small panel in the window's
// top left corner with the game's presents per second and the mean frame time, open menu or not.
//
// Threads: the window thread owns the state (menu_sdl_event); the present reads it from atomics and paints the panel
// on the CPU (menu_paint) with ui_paint.c's 5x7 font, scaled by whole pixels with the window's height. gfx_present.c
// copies it into the swapchain image after the game picture. Values are read from cfg on each paint.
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
} Row;

static const Choice fps_choices[] = {
    {"30", "30 FPS (GAME)"}, {"40", "40 FPS"}, {"45", "45 FPS"}, {"60", "60 FPS"}, {"90", "90 FPS"},
    {"120", "120 FPS"}, {"144", "144 FPS"}, {"display", "DISPLAY"}, {"unlimited", "UNLIMITED"},
};
static const Choice mode_choices[] = {{"docked", "DOCKED"}, {"handheld", "HANDHELD"}};
static const Choice focus_choices[] = {{"1", "ON"}, {"0", "OFF"}};
static const Choice overlay_choices[] = {{"0", "OFF"}, {"1", "ON"}};
static const Choice resolution_choices[] = {
    {"1280x720", "1280 X 720"}, {"1366x768", "1366 X 768"}, {"1600x900", "1600 X 900"},
    {"1920x1080", "1920 X 1080"}, {"2560x1440", "2560 X 1440"}, {"3200x1800", "3200 X 1800"},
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

// The present mode is picked when the swapchain is made: the next present makes a new one.
static void apply_vsync(void) { gfx_window_mark_dirty(); }
#define N(a) (int)(sizeof a / sizeof *a)

static const Row game_rows[] = {
    {"PLUCKOMP_OPERATION_MODE", "CONSOLE MODE", mode_choices, N(mode_choices),
     "Whether the game runs as on a docked or a handheld console. Applies at the next start.", 1},
    {"PLUCKOMP_ASSUME_FOCUS", "RUN IN BACKGROUND", focus_choices, N(focus_choices),
     "On: the game keeps running when the window is in the background. Off pauses it, and a load paused that way "
     "may never finish. Applies at the next focus change.", 0},
    {"PLUCKOMP_BACKGROUND_INPUT", "GAMEPAD IN BACKGROUND", overlay_choices, N(overlay_choices),
     "On: the gamepad keeps controlling the game while another window has the focus, with Run in background on. "
     "The keyboard works only in the game's window. Takes effect on Apply.", 0, input_apply_background},
    {"PLUCKOMP_FPS_OVERLAY", "FPS OVERLAY", overlay_choices, N(overlay_choices),
     "Shows the game's frame rate and frame time in the top left corner, averaged over half a second. Takes "
     "effect on Apply.", 0},
};

static const Row display_rows[] = {
    {"PLUCKOMP_WINDOW_MODE", "WINDOW MODE", window_mode_choices, N(window_mode_choices),
     "Borderless: a window over the whole monitor. Fullscreen: the monitor is the game's alone, at the window "
     "size below. F11 switches too. Takes effect on Apply.", 0, wsys_apply_display},
    {"PLUCKOMP_GAME_ASPECT", "GAME ASPECT", game_aspect_choices, N(game_aspect_choices),
     "The shape the game renders at. 16:9 is the console's. 21:9 and 32:9 show more to the sides, for ultrawide "
     "monitors. Window: the window's shape. Applies at the next start.", 1},
    {"PLUCKOMP_ASPECT", "ASPECT RATIO", aspect_choices, N(aspect_choices),
     "Fit: the picture keeps its shape, with black bars in a window of another shape. Stretch: it fills the "
     "window. Takes effect on Apply.", 0},
    // The game renders at the window's size (gfx_res.c): a new size reaches it with the new swapchain
    {"PLUCKOMP_WINDOW_SIZE", "WINDOW SIZE", resolution_choices, N(resolution_choices),
     "The window's size, or the monitor's mode in fullscreen. The game, its menus and HUD render at it. "
     "Takes effect on Apply.", 0, wsys_apply_display},
    {"PLUCKOMP_DYNAMIC_RES", "DYNAMIC RESOLUTION", overlay_choices, N(overlay_choices),
     "On: when the GPU cannot keep the frame limit, the 3D resolution drops, to half at most, and rises again "
     "when it can. Takes effect on Apply.", 0, gfx_res_apply},
    {"PLUCKOMP_UPSCALER", "UPSCALER", upscaler_choices, N(upscaler_choices),
     "How the 3D scene is scaled up to the window. FSR 1: AMD's edge-aware upscale, sharper. FSR 3.1 "
     "(experimental): AMD's temporal upscale, which also smooths edges over frames; moving creatures can leave "
     "trails. DLSS (experimental): NVIDIA's, on RTX GPUs with nvngx_dlss.dll beside the game; FSR 1 stands in "
     "without them. Bilinear: the game's own, softer. Takes effect on Apply.", 0},
    {"PLUCKOMP_FSR_SHARPNESS", "FSR SHARPNESS", sharpness_choices, N(sharpness_choices),
     "How much FSR sharpens the upscaled 3D scene. 0 turns its sharpening pass off. Takes effect on Apply.", 0},
    {"PLUCKOMP_FPS_LIMIT", "FRAME LIMIT", fps_choices, N(fps_choices),
     "30 is the game's own fixed rate. Anything above 30 is experimental and glitchy. Display: the monitor's "
     "rate. Unlimited: no cap. Takes effect on Apply.", 0},
    {"PLUCKOMP_VK_PRESENT", "VSYNC", vsync_choices, N(vsync_choices),
     "Fast: no tearing or waiting, extra frames dropped. On: waits for the monitor. Off: no waiting, may tear. "
     "Takes effect on Apply.", 0, apply_vsync},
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

typedef struct { const char *name; const Row *rows; int n; } Tab;
static const Tab tabs[] = {
    {"GAME", game_rows, N(game_rows)}, {"DISPLAY", display_rows, N(display_rows)}, {"DEBUG", debug_rows, N(debug_rows)},
};
#define TAB_MAX N(tabs)
#define TAB_COUNT tab_count()
static int tab_count(void) { return TAB_MAX - !debug_menu_on(); }   // Debug, the last, only when turned on
#define ROWS_MAX 10                     // the most rows a tab has; the panel's height is fixed for every tab
_Static_assert(N(game_rows) <= ROWS_MAX && N(display_rows) <= ROWS_MAX && N(debug_rows) <= ROWS_MAX,
               "a tab has more rows than ROWS_MAX");

// ---- state, written on the window thread
enum { SCREEN_MAIN, SCREEN_SETTINGS };
// g_row: a row of the tab, then the tab's row count for Apply and one more for Back.
static volatile int32_t g_open, g_screen, g_sel, g_tab, g_row;
// The values changed and not applied: the choice's index plus one, 0 for none.
static volatile int32_t g_pending[TAB_MAX][ROWS_MAX];
// A row read only at the start (Row.restart): the value the game started with, kept by apply_all before it first
// saves another; NULL while none was applied. Written once on the window thread, read by the present's paint.
static const char *volatile g_start_value[TAB_MAX][ROWS_MAX];
static int stick_dir, stick_x;   // window thread: the left stick's last step on each axis (-1, 0, 1), one per push

static int ld(volatile int32_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static void st(volatile int32_t *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }

static void discard(void) {
    int n = 0;
    for (int t = 0; t < TAB_COUNT; t++)
        for (int r = 0; r < tabs[t].n; r++) n += __atomic_exchange_n(&g_pending[t][r], 0, __ATOMIC_RELAXED) != 0;
    if (n) rt_log("menu: %d changed setting%s not applied, dropped", n, n == 1 ? "" : "s");
}

// A restart is due for the row: it is read at the start and the value applied since differs from the one in use.
static int restart_due(int tab, int row) {
    const Row *r = &tabs[tab].rows[row];
    const char *v = __atomic_load_n(&g_start_value[tab][row], __ATOMIC_ACQUIRE);
    return r->restart && v && strcmp(v, cfg_value(r->key));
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
    return 0;
}

// The gamepad button being handled (button), -1 outside it; and the one that closed the menu, eaten until it is let go
// (drain_event). Closing reads the gamepad again (input_release), and B pressed to back out or A on Resume would reach
// the game newly held; the reading waits for that button's release instead, as osk.c finish does for its panel.
// Window thread.
static int via_button = -1, drain_button = -1;

static void set_open(int on) {
    if (on == ld(&g_open)) return;
    discard();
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
        snprintf(buf, cap, "%s", row_value(r));
        for (char *p = buf; *p; p++)
            if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
        return buf;
    }
    // VSync applied but the driver offers another mode: the one the swapchain got (pick_present_mode falls back to fifo)
    if (r->choices == vsync_choices && !strcmp(r->choices[i].value, cfg_value(r->key))) {
        const char *got = gfx_window_present_mode();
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
        double hz = gfx_window_refresh_hz();
        if (hz > 0) {
            snprintf(buf, cap, "DISPLAY (%.0f HZ)", frame_limit_hz() > 0 ? frame_limit_hz() : hz);
            return buf;
        }
    }
    return r->choices[i].name;
}

// Why a row has no effect with the values the menu shows (changes not yet applied included), NULL when it has one.
// Such a row is drawn dimmed and its value does not step: FSR sharpness with the bilinear upscaler or DLSS.
static const char *row_unused(const Row *r) {
    if (strcmp(r->key, "PLUCKOMP_FSR_SHARPNESS")) return NULL;
    const char *u = shown_value("PLUCKOMP_UPSCALER");
    return !strcmp(u, "game") ? "Not used: the upscaler is bilinear."
           : !strcmp(u, "dlss") ? "Not used: DLSS does not sharpen." : NULL;
}

// Steps the row's shown value by d, stopping at the ends; wrap: Enter and A go round to the first value after the
// last. The new value waits for Apply; stepping back to the value in use leaves nothing to apply.
static void step(int tab, int row, int d, int wrap) {
    const Row *r = &tabs[tab].rows[row];
    int i = shown_index(tab, row), j = i < 0 ? 0 : i + d;
    if (wrap) j = (j + r->n) % r->n;
    else if (j < 0 || j >= r->n) return;
    if (j == i) return;
    st(&g_pending[tab][row], j == row_index(r) ? 0 : j + 1);
}

// Saves every changed value, then runs each distinct apply hook once (the window mode and the resolution share one).
static void apply_all(void) {
    void (*hooks[TAB_MAX * ROWS_MAX])(void);
    int nh = 0, n = 0;
    for (int t = 0; t < TAB_COUNT; t++)
        for (int k = 0; k < tabs[t].n; k++) {
            int p = __atomic_exchange_n(&g_pending[t][k], 0, __ATOMIC_RELAXED);
            if (!p) continue;
            const Row *r = &tabs[t].rows[k];
            if (cfg_from_env(r->key)) rt_log("menu: %s is set in the environment, which wins over the menu", r->key);
            if (r->restart && !g_start_value[t][k]) {
                char *v = strdup(cfg_value(r->key));
                if (v) __atomic_store_n(&g_start_value[t][k], v, __ATOMIC_RELEASE);
            }
            cfg_set(r->key, r->choices[p - 1].value);
            if (r->restart) rt_log("menu: %s applies at the next start", r->key);
            n++;
            int seen = 0;
            for (int h = 0; h < nh; h++) seen |= hooks[h] == r->apply;
            if (r->apply && !seen) hooks[nh++] = r->apply;
        }
    if (n) rt_log("menu: applied %d setting%s", n, n == 1 ? "" : "s");
    for (int h = 0; h < nh; h++) hooks[h]();
}

// ---- moving
static void move(int d) {
    if (ld(&g_screen) == SCREEN_MAIN) {
        st(&g_sel, (ld(&g_sel) + d + ITEM_COUNT) % ITEM_COUNT);
    } else {
        int n = tabs[ld(&g_tab)].n + 2;   // the rows, Apply and Back
        st(&g_row, (ld(&g_row) + d + n) % n);
    }
}

static void switch_tab(int d) {
    if (ld(&g_screen) != SCREEN_SETTINGS) return;
    st(&g_tab, (ld(&g_tab) + d + TAB_COUNT) % TAB_COUNT);
    st(&g_row, 0);
}

static void back(void) {
    if (ld(&g_screen) == SCREEN_SETTINGS) {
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
    int tab = ld(&g_tab), r = ld(&g_row), n = tabs[tab].n;
    const Action *a = r < n ? tabs[tab].rows[r].act : NULL;
    if (a) {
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
        st(&g_row, 0);
        break;
    case ITEM_QUIT:
        rt_log("menu: quit game");
        gfx_window_closed();   // as closing the window: saves still being written finish first
        break;
    }
}

static void key(SDL_Scancode s) {
    switch (s) {
    case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: case SDL_SCANCODE_W: move(-1); break;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: case SDL_SCANCODE_S: move(1); break;
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_KP_4: case SDL_SCANCODE_A: change(-1, 0); break;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_KP_6: case SDL_SCANCODE_D: change(1, 0); break;
    case SDL_SCANCODE_Q: case SDL_SCANCODE_PAGEUP: switch_tab(-1); break;
    case SDL_SCANCODE_E: case SDL_SCANCODE_PAGEDOWN: switch_tab(1); break;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: pick(); break;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: back(); break;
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
    case SDL_GAMEPAD_BUTTON_EAST: pick(); break;
    case SDL_GAMEPAD_BUTTON_SOUTH: back(); break;
    default: break;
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

int menu_sdl_event(const SDL_Event *e) {
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F1) {
        if (!e->key.repeat) set_open(!ld(&g_open));
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_UP && e->key.scancode == SDL_SCANCODE_F1) return 1;
    if (drain_event(e)) return 1;
    if (pad_toggle(e)) return 1;
    if (!ld(&g_open)) return 0;
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) return 0;   // fullscreen stays with the window
        key(e->key.scancode);   // repeats too: a held arrow walks the list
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
#define SET_W 270
#define TABS_Y 22
#define TAB_H 12
#define TAB_W 60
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
#define VALUE_W 126                     // the value column: "<", the text centred, ">"

static int panel_w(int screen) { return screen == SCREEN_SETTINGS ? SET_W : MAIN_W; }
static int panel_h(int screen) { return screen == SCREEN_SETTINGS ? SET_H : MAIN_H + (any_restart_due() ? 10 : 0); }

static void text(const Canvas *cv, int y, const char *s, Rgb c) { ui_text_at(cv, (cv->pw - ui_text_w(s)) / 2, y, s, c); }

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
    if (s < 1) s = 1;
    while (s > 1 && (pw * s > sw || ph * s > sh)) s--;
    return pw * s <= sw && ph * s <= sh ? s : 0;
}

// ---- the mouse
typedef enum { HIT_NONE, HIT_ITEM, HIT_TAB, HIT_ROW, HIT_APPLY, HIT_BACK } HitKind;
typedef struct { HitKind kind; int index, minus, plus; } Hit;   // minus / plus: on a row's "<" / ">"

// What is under the mouse at window position (x, y) in window units. The panel sits in the middle of the window's
// pixels as gfx_present.c draw_menu places it (the swapchain follows the window's size in pixels).
static Hit hit_at(SDL_Window *win, float x, float y) {
    Hit h = {HIT_NONE, -1, 0, 0};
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
            if (v >= top && v < top + ITEM_H - 2) return (Hit){HIT_ITEM, i, 0, 0};
        }
        return h;
    }
    if (v >= TABS_Y && v < TABS_Y + TAB_H) {
        int i = (int)((u - MARGIN) / (TAB_W + 2));
        if (i >= 0 && i < TAB_COUNT && u - MARGIN - i * (TAB_W + 2) < TAB_W) return (Hit){HIT_TAB, i, 0, 0};
        return h;
    }
    const Tab *t = &tabs[ld(&g_tab)];
    for (int i = 0; i < t->n; i++) {
        float top = ROWS_Y + i * ROW_H;
        if (v >= top && v < top + ROW_H - 2)
            return (Hit){HIT_ROW, i, u >= W - MARGIN - VALUE_W && u < W - MARGIN - VALUE_W + 12,
                         u >= W - MARGIN - 12 && u < W - MARGIN};
    }
    if (v >= BACK_Y && v < BACK_Y + ITEM_H - 2) {
        if (u >= APPLY_X && u < APPLY_X + BACK_W) return (Hit){HIT_APPLY, 0, 0, 0};
        if (u >= BACK_X && u < BACK_X + BACK_W) return (Hit){HIT_BACK, 0, 0, 0};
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
        if (click && !right && h.index != ld(&g_tab)) {
            st(&g_tab, h.index);
            st(&g_row, 0);
        }
        break;
    case HIT_ROW:
        st(&g_row, h.index);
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
// PLUCKOMP_MENU_TEST=<present>: at that present the menu opens on its main screen, 10 presents later on the Settings
// screen at its first tab, and each tab after that 10 presents apart; the last present of each page saves the window
// image as menu-test-main.png, menu-test-<tab>.png in PLUCKOMP_MENU_TEST_DIR (default: the working directory). 30
// presents after the last page the menu closes. The game's input is left alone (no input_release), so a run with an input script keeps its clock.
void menu_test_frame(uint64_t n) {
    static uint64_t at = (uint64_t)-1;
    if (at == (uint64_t)-1) {
        const char *e = cfg_get("PLUCKOMP_MENU_TEST");
        at = e ? strtoull(e, NULL, 10) : 0;
        if (at) rt_log("menu: test hook: open at present %llu", (unsigned long long)at);
    }
    if (!at || n < at) return;
    uint64_t k = n - at, page = k / 10;
    if (page > (uint64_t)TAB_COUNT) {
        // The host's presents can trail the game's by a few at a high frame rate: the last shot is only taken at
        // the host present that follows the request, so the menu stays open a while longer.
        if (k == (TAB_COUNT + 4) * 10ull) {
            st(&g_open, 0);
            at = 0;
            rt_log("menu: test hook: closed");
        }
        return;
    }
    if (k % 10 == 0) {
        st(&g_screen, page ? SCREEN_SETTINGS : SCREEN_MAIN);
        st(&g_sel, ITEM_SETTINGS);
        st(&g_tab, page ? (int)page - 1 : 0);
        st(&g_row, 0);
        st(&g_open, 1);
    } else if (k % 10 == 9) {
        const char *dir = cfg_get("PLUCKOMP_MENU_TEST_DIR");
        char path[1024], name[32];
        if (page) {
            snprintf(name, sizeof name, "%s", tabs[page - 1].name);
            for (char *p = name; *p; p++) *p = (char)(*p >= 'A' && *p <= 'Z' ? *p - 'A' + 'a' : *p);
        } else {
            snprintf(name, sizeof name, "main");
        }
        snprintf(path, sizeof path, "%s%smenu-test-%s.png", dir ? dir : "", dir ? "/" : "", name);
        gfx_present_shot(path);
    }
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

static void paint_settings(const Canvas *cv) {
    int tab = ld(&g_tab), sel = ld(&g_row);
    const Tab *t = &tabs[tab];
    text(cv, TITLE_Y, "SETTINGS", C_TITLE);
    debug_mark(cv, SET_W);
    for (int i = 0; i < TAB_COUNT; i++) {
        int x = MARGIN + i * (TAB_W + 2);
        ui_fill(cv, x, TABS_Y, TAB_W, TAB_H, i == tab ? C_SEL : C_TAB);
        if (i == tab) ui_fill(cv, x, TABS_Y + TAB_H - 1, TAB_W, 1, C_BORDER);
        ui_text_at(cv, x + (TAB_W - ui_text_w(tabs[i].name)) / 2, TABS_Y + 3, tabs[i].name, i == tab ? C_TEXT : C_DIM);
    }
    if (TAB_COUNT > 1) ui_text_at(cv, SET_W - MARGIN - ui_text_w("Q / E"), TABS_Y + 3, "Q / E", C_DIM);
    ui_fill(cv, MARGIN, TABS_Y + TAB_H + 2, SET_W - 2 * MARGIN, 1, C_DIM);
    int vx = SET_W - MARGIN - VALUE_W;
    for (int i = 0; i < t->n; i++) {
        const Row *r = &t->rows[i];
        int y = ROWS_Y + i * ROW_H;
        if (i == sel) ui_fill(cv, MARGIN, y, SET_W - 2 * MARGIN, ROW_H - 2, C_SEL);
        int unused = !r->act && row_unused(r) != NULL;
        ui_text_at(cv, MARGIN + 4, y + 3, r->label, unused ? C_DIM : C_TEXT);
        char buf[48];
        if (r->act) {
            const char *v = r->act->text(buf, sizeof buf);
            ui_text_at(cv, vx + (VALUE_W - ui_text_w(v)) / 2, y + 3, v, C_TITLE);
            if (i == sel && r->act->step) {
                ui_text_at(cv, vx + 2, y + 3, "<", C_TEXT);
                ui_text_at(cv, vx + VALUE_W - 7, y + 3, ">", C_TEXT);
            }
            continue;
        }
        int idx = shown_index(tab, i), due = !ld(&g_pending[tab][i]) && restart_due(tab, i);
        const char *v = row_text(r, idx, buf, sizeof buf);
        char vbuf[64];
        if (due) snprintf(vbuf, sizeof vbuf, "%s (RESTART)", v), v = vbuf;
        Rgb vc = unused ? C_DIM : ld(&g_pending[tab][i]) ? C_PEND : cfg_from_env(r->key) || due ? C_WARN : C_TITLE;
        ui_text_at(cv, vx + (VALUE_W - ui_text_w(v)) / 2, y + 3, v, vc);
        if (i == sel && !unused) {
            ui_text_at(cv, vx + 2, y + 3, "<", idx > 0 || idx < 0 ? C_TEXT : C_DIM);
            ui_text_at(cv, vx + VALUE_W - 7, y + 3, ">", idx < r->n - 1 ? C_TEXT : C_DIM);
        }
    }
    ui_fill(cv, MARGIN, DESC_Y - 3, SET_W - 2 * MARGIN, 1, C_DIM);
    if (sel < t->n) {
        const Row *r = &t->rows[sel];
        if (!r->act && cfg_from_env(r->key)) {
            char note[160];
            snprintf(note, sizeof note, "%s is set in the environment, which wins over this menu.", r->key);
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, note, C_WARN);
        } else if (!r->act && !ld(&g_pending[tab][sel]) && restart_due(tab, sel)) {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                      "Restart required: this value is saved and the game uses it from its next start. Quit the "
                      "game and start it again.", C_WARN);
        } else if (!r->act && row_unused(r)) {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, row_unused(r), C_WARN);
        } else {
            text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES, r->desc, C_DIM);
        }
    } else if (sel == t->n) {
        text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                  "Saves the changed values (in blue) to settings.ini in the profile folder and puts them in effect. "
                  "Rows marked for the next start need a restart.", C_DIM);
    } else {
        text_wrap(cv, MARGIN + 4, DESC_Y + 2, SET_W - 2 * MARGIN - 8, DESC_LINES,
                  "Back to the main screen. Changed values not applied are dropped.", C_DIM);
    }
    int pending = any_pending();
    if (sel == t->n) ui_fill(cv, APPLY_X, BACK_Y, BACK_W, ITEM_H - 2, C_SEL);
    if (sel > t->n) ui_fill(cv, BACK_X, BACK_Y, BACK_W, ITEM_H - 2, C_SEL);
    ui_text_at(cv, APPLY_X + (BACK_W - ui_text_w("APPLY")) / 2, BACK_Y + 3, "APPLY", pending ? C_PEND : C_DIM);
    ui_text_at(cv, BACK_X + (BACK_W - ui_text_w("BACK")) / 2, BACK_Y + 3, "BACK", C_TEXT);
}

void menu_paint(uint8_t *dst, int w, int h, int bgra) {
    int W = panel_w(paint_screen), H = panel_h(paint_screen);
    Canvas cv = {dst, w, h, w / W, bgra, W};
    ui_fill(&cv, 0, 0, W, H, C_BORDER);
    ui_fill(&cv, 1, 1, W - 2, H - 2, C_BG);
    if (paint_screen == SCREEN_SETTINGS) paint_settings(&cv);
    else paint_main(&cv);
}
