// The launcher's window: the garden art (art.c), a sidebar with Play and the pages, and four pages: Home (what the
// launcher is doing: ready, the running task's progress and log, an error), Game files (the three file choices and
// Install), Mods (the player's mods, their order and switches, mods.c) and Settings (the game's PC settings by tab, prefs.c, and a Launcher tab with NVIDIA DLSS, Safe display and
// Reset). The mouse, the keyboard and a gamepad all work it. Also a headless mode for scripts and tests:
//
//   Pluckomp.exe (Pluckomp on Linux)               the window
//   Pluckomp.exe --do TASK                         start that task in the window: install, update, check, play, dlss
//   Pluckomp.exe --headless --do TASK              no window; the exit code says how it went (log: logs/)
//   ... -- ARGS                                    with play: extra arguments for the game
//   --shot FILE.bmp [--shot-after MS]              save the window once to a BMP (for docs and checks)
//   --page home|files|mods|settings [--tab N]           open that page (and Settings tab, 0 Display .. 5 Launcher) at start
//   --settings                                     the same as --page settings --tab 5 (the Launcher tab)
//   --preview-install [STEP]                       show made-up install progress from STEP (1-8); nothing runs
//   --after PID                                    wait up to 15 s for that process to end first (relaunch)
#include "launcher.h"
#include "../../runtime/settings_ini.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 1280
#define H 720

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_bg;
static int g_bg_file;   // the background is background.png from the launcher's folder
static const char *g_shot;
static Uint64 g_shot_at;

// ---- colours: deep leaf-green glass over the garden, a sunny yellow for what to press, the flowers' colours for
// the file kinds.
static const SDL_Color C_TEXT = {246, 250, 238, 255}, C_DIM = {184, 214, 190, 255}, C_FAINT = {128, 166, 140, 255},
                       C_LEAF = {146, 222, 82, 255}, C_LEAF_DARK = {18, 46, 24, 255}, C_GOLD = {255, 210, 63, 255},
                       C_GOLD_TOP = {255, 224, 110, 255}, C_GOLD_BOT = {248, 184, 34, 255},
                       C_GOLD_INK = {52, 36, 4, 255}, C_RED = {238, 84, 70, 255}, C_BLUE = {86, 146, 240, 255},
                       C_AMBER = {255, 196, 92, 255}, C_LINE = {255, 255, 255, 26};

static SDL_Color alpha(SDL_Color c, int a) { return (SDL_Color){c.r, c.g, c.b, (Uint8)a}; }

// ---- input: the mouse, and the keyboard and gamepad as moves between focusable controls

static float g_mx = -1, g_my = -1;
static int g_click, g_rclick, g_moved;
enum { NAV_UP, NAV_DOWN, NAV_LEFT, NAV_RIGHT, NAV_OK, NAV_BACK, NAV_TAB_PREV, NAV_TAB_NEXT };
static int g_nav[16], g_nav_n;
static int g_kb;             // the last input was the keyboard or a gamepad: draw the focus ring
static int g_focus;          // the focused control, by its order this frame
static int g_fcount, g_fcount_last;
static int g_activate, g_step;   // this frame: OK on the focused control; Left / Right on it
static int g_digit = -2;         // a digit typed this frame (-1 Backspace), for the frame limit

static int hit(SDL_FRect r) { return g_mx >= r.x && g_mx < r.x + r.w && g_my >= r.y && g_my < r.y + r.h; }

// A focusable control's number this frame; the mouse moving over it focuses it.
static int focus_id(SDL_FRect r) {
    int id = g_fcount++;
    if (g_moved && hit(r)) g_focus = id, g_kb = 0;
    return id;
}

// ---- modal dialogs, drawn in the window

enum { MODAL_NONE, MODAL_DLSS, MODAL_RESET, MODAL_LEAVE, MODAL_QUIT, MODAL_RESULT };
static struct {
    int what;
    char title[96], text[700];
    const char *btn[3];
    int n, primary, cancel, focus;
} g_modal;
static int g_quit;

static void modal(int what, const char *title, const char *text, const char *b0, const char *b1, const char *b2,
                  int primary, int cancel) {
    g_modal.what = what;
    str_copy(g_modal.title, sizeof g_modal.title, title);
    str_copy(g_modal.text, sizeof g_modal.text, text);
    g_modal.btn[0] = b0, g_modal.btn[1] = b1, g_modal.btn[2] = b2;
    g_modal.n = b2 ? 3 : b1 ? 2 : 1;
    g_modal.primary = primary, g_modal.cancel = cancel, g_modal.focus = primary;
}

// ---- toast: a short line that says what just happened

static char g_toast[160];
static Uint64 g_toast_until;
static int g_toast_bad;
static void toast(int bad, const char *msg) {
    str_copy(g_toast, sizeof g_toast, msg);
    g_toast_until = SDL_GetTicks() + 3500;
    g_toast_bad = bad;
}

// An update check was asked for in the sidebar and its answer is not shown yet. Home shows the answer itself (its
// notice line, or the error) and Game files shows an error; elsewhere a toast says it (check_answer).
static int g_check_asked;

// ---- widgets

enum { BTN_PRIMARY, BTN_GLASS, BTN_GHOST, BTN_DANGER };

static void card(SDL_FRect r, float radius) {
    draw_shadow(r, radius, 26, 10, (SDL_Color){0, 12, 6, 110});
    draw_rrect_grad(r, radius, (SDL_Color){18, 48, 40, 222}, (SDL_Color){10, 30, 26, 234});
    draw_rrect_line(r, radius, 1, (SDL_Color){255, 255, 255, 24});
}

static void focus_ring(SDL_FRect r, float radius) {
    draw_rrect_line((SDL_FRect){r.x - 4, r.y - 4, r.w + 8, r.h + 8}, radius + 4, 2.5f, C_GOLD);
}

// A button; returns 1 when pressed (a click, or OK while focused).
static int button(SDL_FRect r, const char *label, int icon, int style, int enabled) {
    int id = focus_id(r);
    int focused = id == g_focus, hover = enabled && hit(r);
    float rad = r.h / 2 < 14 ? r.h / 2 : 14;
    if (style == BTN_PRIMARY) {
        if (enabled) {
            draw_shadow(r, rad, 10, 4, (SDL_Color){60, 40, 0, hover ? 120 : 80});
            SDL_Color top = hover ? (SDL_Color){255, 234, 140, 255} : C_GOLD_TOP;
            draw_rrect_grad(r, rad, top, C_GOLD_BOT);
            draw_rrect_line(r, rad, 1, (SDL_Color){255, 248, 210, 120});
        } else draw_rrect(r, rad, (SDL_Color){255, 255, 255, 22});
    } else if (style == BTN_GLASS || style == BTN_DANGER) {
        SDL_Color fill = style == BTN_DANGER ? (SDL_Color){238, 84, 70, (Uint8)(hover ? 70 : 38)}
                                             : (SDL_Color){255, 255, 255, (Uint8)(hover ? 40 : 20)};
        if (!enabled) fill = (SDL_Color){255, 255, 255, 10};
        draw_rrect(r, rad, fill);
        draw_rrect_line(r, rad, 1, (SDL_Color){255, 255, 255, (Uint8)(enabled ? 34 : 14)});
    } else if (hover) draw_rrect(r, rad, (SDL_Color){255, 255, 255, 26});
    if (focused && g_kb && enabled) focus_ring(r, rad);
    SDL_Color ink = !enabled ? alpha(C_FAINT, 200) : style == BTN_PRIMARY ? C_GOLD_INK
                    : style == BTN_DANGER ? (SDL_Color){255, 200, 190, 255} : C_TEXT;
    float size = r.h >= 50 ? 20 : 17, tw = text_width(size, label), iw = icon >= 0 ? size + 8 : 0;
    float x = r.x + (r.w - tw - iw) / 2;
    if (icon >= 0) draw_icon(icon, x + size / 2, r.y + r.h / 2, size, ink);
    text_draw(x + iw, text_base(r.y + r.h / 2, size), size, ink, label);
    int pressed = enabled && ((g_click && hover) || (focused && g_activate));
    if (pressed && focused) g_activate = 0;
    return pressed;
}

// ---- file choices

typedef enum { PICK_BASE, PICK_UPDATE, PICK_KEYS } Pick;
static SDL_AtomicInt g_scan;   // the files changed: look into them when no task runs (tasks.c scan_files)

static void SDLCALL picked(void *ud, const char *const *files, int filter) {
    (void)filter;
    if (!files || !files[0]) return;
    Pick what = (Pick)(intptr_t)ud;
    SDL_LockMutex(g_status.mu);
    if (what == PICK_BASE) str_copy(g_settings.base, PATH_CAP, files[0]);
    else if (what == PICK_KEYS) str_copy(g_settings.keys, PATH_CAP, files[0]);
    else {
        g_settings.update_count = 0;
        for (int i = 0; files[i] && i < MAX_UPDATES; i++) str_copy(g_settings.updates[g_settings.update_count++], PATH_CAP, files[i]);
    }
    if (settings_save(&g_settings, g_settings_path)) launcher_log("cannot write %s", g_settings_path);
    g_status.files = FILES_UNKNOWN, g_status.files_text[0] = 0;
    SDL_UnlockMutex(g_status.mu);
    SDL_SetAtomicInt(&g_scan, 1);
}

static void choose(Pick what) {
    static const SDL_DialogFileFilter game[] = {{"Switch game (NSP, XCI)", "nsp;xci"}, {"All files", "*"}};
    static const SDL_DialogFileFilter upd[] = {{"Switch update (NSP, XCI)", "nsp;xci"}, {"All files", "*"}};
    static const SDL_DialogFileFilter keys[] = {{"Keys (prod.keys)", "keys;txt"}, {"All files", "*"}};
    const SDL_DialogFileFilter *f = what == PICK_BASE ? game : what == PICK_UPDATE ? upd : keys;
    SDL_ShowOpenFileDialog(picked, (void *)(intptr_t)what, g_win, f, 2, NULL, what == PICK_UPDATE);
}

// ---- launcher settings: NVIDIA DLSS, Safe display, Reset

static int g_ngx;   // the driver has NVIDIA's NGX core: DLSS can run on this PC

static void set_dlss(const char *v) {
    SDL_LockMutex(g_status.mu);
    str_copy(g_settings.dlss, sizeof g_settings.dlss, v);
    if (settings_save(&g_settings, g_settings_path)) launcher_log("cannot write %s", g_settings_path);
    SDL_UnlockMutex(g_status.mu);
    launcher_log("DLSS: %s", v);
}

// The Download button asks first: what will be fetched, from where and under whose license; it downloads only on a
// yes (tasks.c do_dlss). The yes is kept in launcher.toml, so an install or update that finds the DLL gone fetches it
// again (tasks.c ensure_dlss).
static void ask_dlss(void) {
    modal(MODAL_DLSS, "Download NVIDIA DLSS?",
          "The launcher fetches nvngx_dlss.dll " DLSS_VERSION " (56 MB) from NVIDIA's own repository, "
          "github.com/NVIDIA/DLSS, checks its SHA-256 and puts it in game/. Pluckomp does not ship it; NVIDIA's RTX "
          "SDK license applies to it.",
          "Download", "Read the license", "Cancel", 0, 2);
}

// Safe display: a 1280x720 window at 30 FPS with the plainest graphics, for when the game shows nothing. Turning it
// on keeps the values it replaces in profile/safe-display.ini; turning it off puts back each of those whose setting
// still has its safe value, so a setting changed in the meantime keeps its new value. It is on while that file is
// there. Other profile lines, bindings and comments stay (runtime/settings_ini.h ini_edit).
static const CfgEdit SAFE[] = {
    {"PLUCKOMP_WINDOW_MODE", "windowed"}, {"PLUCKOMP_WINDOW_SIZE", "1280x720"}, {"PLUCKOMP_FPS_LIMIT", "30"},
    {"PLUCKOMP_VK_PRESENT", "fifo"},      {"PLUCKOMP_GAME_ASPECT", "16:9"},     {"PLUCKOMP_ASPECT", "fit"},
    {"PLUCKOMP_SCENE_SCALE", "100"},      {"PLUCKOMP_UPSCALER", "game"},        {"PLUCKOMP_DYNAMIC_RES", "0"},
    {"PLUCKOMP_BRIGHTNESS", "100"},       {"PLUCKOMP_SATURATION", "100"},
};
#define SAFE_N (int)(sizeof SAFE / sizeof *SAFE)

static void safe_backup_path(char *out, size_t cap) { path_join(out, cap, g_dir, "profile/safe-display.ini"); }

static int safe_display_on(void) {
    char path[PATH_CAP];
    safe_backup_path(path, sizeof path);
    return file_exists(path);
}

// Writes edits into profile/settings.ini; 1 when it did.
static int edit_settings(const CfgEdit *edits, int n) {
    char folder[PATH_CAP], path[PATH_CAP];
    path_join(folder, sizeof folder, g_dir, "profile");
    path_join(path, sizeof path, folder, "settings.ini");
    if (mkdirs(folder)) return 0;
    size_t len = 0;
    char *old = read_file(path, &len);
    if ((!old && file_exists(path)) || (old && memchr(old, 0, len))) {
        free(old);
        return 0;
    }
    char *out = ini_edit(old, len, edits, n, &len);
    int ok = out && !write_file_atomic(path, out, len);
    free(out);
    free(old);
    return ok;
}

// 1 when Safe display is now as asked.
static int set_safe_display(int on) {
    char backup[PATH_CAP];
    safe_backup_path(backup, sizeof backup);
    prefs_load();
    if (on) {
        // The backup holds one `PLUCKOMP_NAME = value` line per safe setting; an empty value means it was not set.
        char text[2048];
        size_t len = (size_t)snprintf(text, sizeof text, "# Settings Safe display replaced; the launcher puts them back when it is turned off.\n");
        for (int i = 0; i < SAFE_N; i++) {
            const char *v = prefs_file_value(SAFE[i].name);
            len += (size_t)snprintf(text + len, sizeof text - len, "%s = %s\n", SAFE[i].name, v ? v : "");
        }
        if (write_file_atomic(backup, text, len)) return 0;
        if (!edit_settings(SAFE, SAFE_N)) {
            SDL_RemovePath(backup);
            return 0;
        }
        return 1;
    }
    size_t len = 0;
    char *text = read_file(backup, &len);
    static char vals[SAFE_N][64];
    CfgEdit edits[SAFE_N];
    int n = 0;
    for (char *line = text, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *eq = strstr(line, " = ");
        if (line[0] == '#' || !eq) continue;
        *eq = 0;
        for (int i = 0; i < SAFE_N; i++) {
            if (strcmp(line, SAFE[i].name)) continue;
            const char *now = prefs_file_value(SAFE[i].name);
            if (!now || strcmp(now, SAFE[i].value)) break;   // changed since: the new value stays
            str_copy(vals[n], sizeof vals[n], eq + 3);
            vals[n][strcspn(vals[n], "\r")] = 0;
            edits[n] = (CfgEdit){SAFE[i].name, vals[n]};
            n++;
            break;
        }
    }
    free(text);
    if (n && !edit_settings(edits, n)) return 0;
    SDL_RemovePath(backup);
    return 1;
}

// A switch, as on a phone; *k eases its knob to its side.
static void draw_switch(SDL_FRect r, int on, int enabled, int hover, float *k) {
    float want = on ? 1.f : 0.f;
    *k += (want - *k) * 0.3f;
    if (SDL_fabsf(want - *k) < 0.01f) *k = want;
    SDL_Color off_c = {255, 255, 255, (Uint8)(hover ? 46 : 30)};
    SDL_Color on_top = {176, 236, 104, 255}, on_bot = {112, 196, 60, 255};
    if (!enabled) off_c.a = 14, on_top.a = on_bot.a = 90;
    if (*k > 0.5f) draw_rrect_grad(r, r.h / 2, on_top, on_bot);
    else draw_rrect(r, r.h / 2, off_c);
    draw_rrect_line(r, r.h / 2, 1, (SDL_Color){255, 255, 255, (Uint8)(enabled ? 40 : 16)});
    float rad = r.h / 2 - 4, cx = r.x + 4 + rad + *k * (r.w - 8 - 2 * rad), cy = r.y + r.h / 2;
    draw_shadow((SDL_FRect){cx - rad, cy - rad, rad * 2, rad * 2}, rad, 6, 2, (SDL_Color){0, 20, 0, 90});
    draw_circle(cx, cy, rad, enabled ? (SDL_Color){255, 255, 255, 255} : (SDL_Color){200, 210, 200, 160});
    if (*k > 0.5f) draw_icon(ICON_CHECK, cx, cy, rad * 0.95f, C_LEAF_DARK);
}

// The same as a control: returns 1 when flipped (a click, OK, or left / right towards the other side).
static int toggle(SDL_FRect r, int on, int enabled) {
    int id = focus_id(r);
    int focused = id == g_focus, hover = enabled && hit(r);
    static float knob_at[64];   // indexed by focus id
    draw_switch(r, on, enabled, hover, &knob_at[id & 63]);
    if (focused && g_kb && enabled) focus_ring(r, r.h / 2);
    int flip = enabled && ((g_click && hover) || (focused && g_activate) ||
                           (focused && ((g_step > 0 && !on) || (g_step < 0 && on))));
    if (focused && flip) g_activate = 0, g_step = 0;
    return flip;
}

// Reset game settings (after the dialog's yes): removes every setting from profile/settings.ini (the PC Settings
// page's, the launcher's and bindings) and keeps comments and other lines (runtime/settings_ini.h ini_reset). 1 when
// it reset, -1 when the file could not be read or written; *count is the number removed.
static int reset_game_settings(int *count) {
    char path[PATH_CAP];
    *count = 0;
    path_join(path, sizeof path, g_dir, "profile/settings.ini");
    if (!file_exists(path)) return 1;
    size_t len = 0;
    char *old = read_file(path, &len);
    if (!old || memchr(old, 0, len)) {
        free(old);
        return -1;
    }
    char *out = ini_reset(old, len, count, &len);
    int ok = out && (!*count || !write_file_atomic(path, out, len));
    free(out);
    free(old);
    return ok ? 1 : -1;
}

// ---- pages

enum { PAGE_HOME, PAGE_FILES, PAGE_MODS, PAGE_SETTINGS };
static int g_page = PAGE_HOME, g_leave_to = -1;
static int g_tab;   // the Settings tab: 0 .. prefs_tabs() - 1, then the Launcher tab
#define TAB_LAUNCHER prefs_tabs()
#define SIDEBAR_FOCUS 7   // Play and the six sidebar items come first in the focus order

static void go(int page) {
    if (page == g_page) return;
    if (g_page == PAGE_SETTINGS && prefs_pending_count()) {
        g_leave_to = page;
        char msg[200];
        snprintf(msg, sizeof msg, "You changed %d setting%s. Apply saves them for the next time you play.",
                 prefs_pending_count(), prefs_pending_count() == 1 ? "" : "s");
        modal(MODAL_LEAVE, "Apply your changes?", msg, "Apply", "Discard", "Keep editing", 0, 2);
        return;
    }
    if (page == PAGE_SETTINGS) prefs_load();
    if (page == PAGE_MODS) mods_refresh();
    prefs_typing_done();
    g_page = page;
    g_focus = page != PAGE_HOME ? SIDEBAR_FOCUS : g_focus < SIDEBAR_FOCUS ? g_focus : 0;
}

static void set_tab(int t) {
    int n = prefs_tabs() + 1;
    g_tab = (t + n) % n;
    prefs_typing_done();
    g_focus = SIDEBAR_FOCUS;
}

// ---- the sidebar

static void logo(float x, float y) {
    draw_shadow((SDL_FRect){x, y, 56, 56}, 28, 10, 3, (SDL_Color){0, 20, 0, 90});
    draw_rrect_grad((SDL_FRect){x, y, 56, 56}, 28, (SDL_Color){176, 236, 104, 255}, (SDL_Color){78, 166, 52, 255});
    draw_icon(ICON_SPROUT, x + 28, y + 27, 36, (SDL_Color){255, 255, 250, 255});
    text_draw(x + 72, text_base(y + 22, 40), 40, C_TEXT, "Pluckomp");
    text_draw(x + 73, text_base(y + 50, 15), 15, C_DIM, "Pikmin 4 on PC, recompiled");
}

// A sidebar item: a page or an action. Returns 1 when chosen.
static int nav_item(float y, float h, const char *label, int icon, int selected, int enabled, const char *badge) {
    SDL_FRect r = {44, y, 320, h};
    int id = focus_id(r), focused = id == g_focus, hover = enabled && hit(r);
    if (selected) {
        draw_rrect(r, 14, (SDL_Color){146, 222, 82, 42});
        draw_rrect((SDL_FRect){r.x + 6, r.y + 12, 4, r.h - 24}, 2, C_LEAF);
    } else if (hover) draw_rrect(r, 14, (SDL_Color){255, 255, 255, 22});
    if (focused && g_kb && enabled) focus_ring(r, 14);
    SDL_Color ink = !enabled ? C_FAINT : selected ? C_TEXT : (SDL_Color){224, 238, 226, 255};
    draw_icon(icon, r.x + 36, r.y + h / 2, 22, selected ? C_LEAF : ink);
    text_draw(r.x + 62, text_base(r.y + h / 2, 18), 18, ink, label);
    if (badge) {
        float bw = text_width(13, badge) + 18;
        SDL_FRect b = {r.x + r.w - bw - 14, r.y + (h - 24) / 2, bw, 24};
        draw_rrect(b, 12, C_GOLD);
        text_center(b.x + bw / 2, b.y + 12, 13, C_GOLD_INK, badge);
    }
    int chosen = enabled && ((g_click && hover) || (focused && g_activate));
    if (chosen && focused) g_activate = 0;
    return chosen;
}

static int files_chosen(const Settings *se) { return se->base[0] && se->keys[0]; }

static void sidebar(const Status *st, const Settings *se) {
    SDL_FRect p = {24, 24, 360, 672};
    card(p, 26);
    logo(48, 50);
    char ver[96];
    snprintf(ver, sizeof ver, "Version %s", g_version);
    float vw = text_width(13, ver) + 22;
    draw_rrect((SDL_FRect){48, 128, vw, 26}, 13, (SDL_Color){255, 255, 255, 18});
    text_center(48 + vw / 2, 141, 13, C_DIM, ver);
    draw_rect((SDL_FRect){48, 172, 312, 1}, C_LINE);

    int busy = st->running != TASK_NONE, installed = tasks_installed();
    // Play: the main button. Before an install it installs (or leads to the file choices).
    SDL_FRect pr = {44, 192, 320, 64};
    const char *label = st->running == TASK_PLAY ? "Playing" : busy ? "Working..." : installed ? "Play"
                        : files_chosen(se) ? "Install" : "Set up the game";
    int icon = installed || busy ? ICON_PLAY : files_chosen(se) ? ICON_DOWNLOAD : ICON_SPROUT;
    if (button(pr, label, icon, BTN_PRIMARY, !busy)) {
        if (installed) task_start(TASK_PLAY);
        else if (files_chosen(se)) task_start(TASK_INSTALL);
        else go(PAGE_FILES);
    }
    if (st->running == TASK_PLAY) {   // a slow pulse while the game runs
        float t = 0.5f + 0.5f * sinf((float)SDL_GetTicks() / 400.0f);
        draw_rrect_line((SDL_FRect){pr.x - 3, pr.y - 3, pr.w + 6, pr.h + 6}, 17, 2, alpha(C_LEAF, (int)(80 + 120 * t)));
    }

    float y = 276;
    if (nav_item(y, 50, "Home", ICON_SPROUT, g_page == PAGE_HOME, 1, NULL)) go(PAGE_HOME);
    y += 56;
    char need[48];
    snprintf(need, sizeof need, "%s needed", st->target);
    if (nav_item(y, 50, "Game files", ICON_CART, g_page == PAGE_FILES, 1,
                 st->outdated ? need : files_chosen(se) || installed ? NULL : "Start here"))
        go(PAGE_FILES);
    y += 56;
    if (nav_item(y, 50, "Mods", ICON_LAYERS, g_page == PAGE_MODS, 1, NULL)) go(PAGE_MODS);
    y += 56;
    if (nav_item(y, 50, "Settings", ICON_GEAR, g_page == PAGE_SETTINGS, 1, NULL)) go(PAGE_SETTINGS);
    y += 56;
    char ul[64];
    snprintf(ul, sizeof ul, "%s", st->update_available ? "Update" : st->running == TASK_CHECK ? "Checking..." : "Check for updates");
    if (nav_item(y, 50, ul, st->update_available ? ICON_DOWNLOAD : ICON_REFRESH, 0, !busy,
                 st->update_available ? st->latest : NULL))
        g_check_asked = !task_start(st->update_available ? TASK_UPDATE : TASK_CHECK) && !st->update_available;
    y += 56;
    if (nav_item(y, 50, "Open folder", ICON_FOLDER, 0, 1, NULL)) plat_open_folder(g_dir);

    text_wrap(48, 650, 312, 13, 18, C_FAINT,
              "A fan-made recompilation. It builds from your own copy of Pikmin 4, and nothing leaves this PC.", 2, 1);
}

// ---- the task's state: ready, progress and log, an error, a notice

static void dismiss_error(void) {
    SDL_LockMutex(g_status.mu);
    g_status.failed = 0;
    g_status.error[0] = 0;
    SDL_UnlockMutex(g_status.mu);
}

// Draws the running task's progress (and the end of its log) or its error in r; returns the height used.
static float status_block(SDL_FRect r, const Status *st, int measure_only, int show_log) {
    int busy = st->running != TASK_NONE;
    float y = r.y;
    if (st->failed) {
        int n = text_wrap(0, 0, r.w - 70, 15, 21, C_TEXT, st->error, 7, 0);
        float h = 64 + 21.0f * (float)n + 52;
        if (measure_only) return h;
        SDL_FRect b = {r.x, y, r.w, h};
        draw_rrect(b, 18, (SDL_Color){120, 30, 24, 150});
        draw_rrect_line(b, 18, 1, (SDL_Color){255, 140, 120, 70});
        draw_circle(b.x + 30, b.y + 30, 16, C_RED);
        draw_icon(ICON_ALERT, b.x + 30, b.y + 30, 22, (SDL_Color){255, 240, 236, 255});
        text_draw(b.x + 56, text_base(b.y + 30, 20), 20, C_TEXT, "Something went wrong");
        text_wrap(b.x + 56, b.y + 66, r.w - 70, 15, 21, (SDL_Color){255, 226, 218, 255}, st->error, 7, 1);
        float by = b.y + h - 46;
        if (button((SDL_FRect){b.x + 56, by, 170, 36}, "Open logs", ICON_FOLDER, BTN_GLASS, 1)) {
            char logs[PATH_CAP];
            path_join(logs, sizeof logs, g_dir, "logs");
            plat_open_folder(logs);
        }
        if (button((SDL_FRect){b.x + 236, by, 120, 36}, "Dismiss", -1, BTN_GHOST, 1)) dismiss_error();
        return h;
    }
    if (!busy) return 0;
    int lines = show_log ? 5 : 0;
    float h = 92 + (lines ? 14.0f + 19.0f * (float)lines : 0);
    if (measure_only) return h;
    char head[220];
    if (st->step_n > 1) snprintf(head, sizeof head, "Step %d of %d", st->step_i, st->step_n);
    else snprintf(head, sizeof head, "%s", st->running == TASK_PLAY ? "The game is running" : "Working");
    text_draw(r.x, text_base(y + 12, 14), 14, C_LEAF, head);
    char fit[256];
    text_draw(r.x, text_base(y + 38, 22), 22, C_TEXT, text_fit(22, st->step, r.w - 80, 0, fit, sizeof fit));
    if (st->frac >= 0) {
        char pc[16];
        snprintf(pc, sizeof pc, "%d%%", (int)(st->frac * 100 + 0.5f));
        text_right(r.x + r.w, y + 38, 20, C_GOLD, pc);
    }
    SDL_FRect bar = {r.x, y + 62, r.w, 12};
    draw_rrect(bar, 6, (SDL_Color){0, 0, 0, 90});
    if (st->frac < 0) {   // unknown: a sliding segment
        float t = (float)(SDL_GetTicks() % 1600) / 1600.0f, sw = 160;
        draw_rrect_grad((SDL_FRect){bar.x + t * (bar.w - sw), bar.y, sw, bar.h}, 6, (SDL_Color){190, 240, 120, 255},
                        (SDL_Color){96, 186, 60, 255});
    } else if (st->frac > 0)
        draw_rrect_grad((SDL_FRect){bar.x, bar.y, fmaxf(bar.w * st->frac, 12), bar.h}, 6, (SDL_Color){190, 240, 120, 255},
                        (SDL_Color){96, 186, 60, 255});
    if (lines) {
        SDL_FRect lg = {r.x, y + 88, r.w, 14 + 19.0f * (float)lines};
        draw_rrect(lg, 12, (SDL_Color){0, 0, 0, 70});
        float ly = lg.y + 22;
        for (int i = st->line_count - lines; i < st->line_count; i++, ly += 19) {
            if (i < 0) continue;
            text_draw(lg.x + 14, ly, 13, C_FAINT,
                      text_fit(13, st->lines[(st->line_head + i) % LOG_LINES], lg.w - 28, 0, fit, sizeof fit));
        }
    }
    return h;
}

// Home while the installed game is of a version Pluckomp no longer supports: what changed, and the one next step,
// which is to choose the new update or, once the files hold it, to install it.
static void outdated_card(SDL_FRect r, const Status *st) {
    char s[400];
    int ready = st->files == FILES_RIGHT;
    draw_circle(r.x + 30, r.y + 30, 30, alpha(C_GOLD, 46));
    draw_icon(ICON_LAYERS, r.x + 30, r.y + 30, 30, C_GOLD);
    float x = r.x + 78, w = r.w - 78;
    snprintf(s, sizeof s, "Pluckomp now supports only Pikmin 4 %s", st->target);
    text_draw(x, text_base(r.y + 16, 26), 26, C_TEXT, s);
    snprintf(s, sizeof s,
             "Your %s game still plays, but it gets no more fixes. %s The new game replaces the old one, and your saves "
             "and settings are kept.",
             st->game, ready ? "Your files are ready: install takes 20 to 30 minutes."
                             : "Dump the new update from your console and choose its file here.");
    text_wrap(x, r.y + 50, w, 15, 21, C_DIM, s, 3, 1);
    float by = r.y + 100;
    snprintf(s, sizeof s, ready ? "Install %s" : "Choose the %s update", st->target);
    float bw = ready ? 200 : 280;
    if (button((SDL_FRect){x, by, bw, 48}, s, ready ? ICON_DOWNLOAD : ICON_CART, BTN_PRIMARY, st->running == TASK_NONE)) {
        if (ready) task_start(TASK_INSTALL);
        else {
            // Without the build tools nothing looks into the file here: the Game files page can install it regardless.
            if (!tasks_can_scan()) go(PAGE_FILES);
            choose(PICK_UPDATE);
        }
    }
    if (button((SDL_FRect){x + bw + 12, by, 150, 48}, "Game files", -1, BTN_GLASS, 1)) go(PAGE_FILES);
    if (st->files_text[0]) {
        SDL_Color c = ready ? C_LEAF : C_AMBER;
        char fit[256];
        draw_icon(ready ? ICON_CHECK : ICON_ALERT, x + 10, by + 68, 16, c);
        text_draw(x + 26, text_base(by + 68, 15), 15, c, text_fit(15, st->files_text, w - 26, 0, fit, sizeof fit));
    }
}

static void page_home(const Status *st, const Settings *se) {
    int busy = st->running != TASK_NONE && st->running != TASK_SCAN, installed = tasks_installed();
    // A card at the foot of the page, sized to what it says.
    const float x = 408, w = 848, pad = 28;
    SDL_FRect inner = {x + pad, 0, w - 2 * pad, 0};
    float body = busy || st->failed ? status_block(inner, st, 1, 1) : st->outdated ? (st->files_text[0] ? 178 : 148) : 72;
    float notice = st->notice[0] && !st->failed ? 34 : 0;
    float h = body + notice + 2 * pad;
    SDL_FRect c = {x, 696 - h, w, h};
    card(c, 26);
    inner.y = c.y + pad;
    if (busy || st->failed) status_block(inner, st, 0, 1);
    else if (st->outdated) outdated_card((SDL_FRect){inner.x, inner.y, inner.w, body}, st);
    else {
        float cy = inner.y + 36;
        int ready = installed;
        draw_circle(inner.x + 30, cy, 30, ready ? alpha(C_LEAF, 50) : alpha(C_GOLD, 46));
        draw_icon(ready ? ICON_CHECK : ICON_SPROUT, inner.x + 30, cy, 30, ready ? C_LEAF : C_GOLD);
        text_draw(inner.x + 78, text_base(cy - 13, 26), 26, C_TEXT, ready ? "Ready to play" : "Let's get you set up");
        char sub[200];
        if (ready)
            snprintf(sub, sizeof sub, "Version %s with Pikmin 4 %s. Your saves are kept in profile/.", g_version, st->game);
        else snprintf(sub, sizeof sub, "%s", files_chosen(se) ? "Your files are chosen. Installing takes 20 to 30 minutes."
                                                              : "Choose your Pikmin 4 files and your console's keys, then install.");
        text_draw(inner.x + 78, text_base(cy + 16, 15), 15, C_DIM, text_fit(15, sub, inner.w - 300, 0, (char[256]){0}, 256));
        SDL_FRect b = {inner.x + inner.w - 200, cy - 24, 200, 48};
        if (!ready && button(b, files_chosen(se) ? "Review files" : "Choose files", ICON_CART, BTN_GLASS, 1)) go(PAGE_FILES);
        if (ready && button(b, "Settings", ICON_GEAR, BTN_GLASS, 1)) go(PAGE_SETTINGS);
    }
    if (notice) {
        float ny = c.y + c.h - pad - 12;
        draw_icon(ICON_CHECK, inner.x + 10, ny, 18, C_LEAF);
        char fit[600];
        text_draw(inner.x + 28, text_base(ny, 15), 15, C_LEAF, text_fit(15, st->notice, inner.w - 30, 0, fit, sizeof fit));
    }
}

static void page_files(const Status *st, const Settings *se) {
    SDL_FRect c = {408, 24, 848, 672};
    card(c, 26);
    int busy = st->running != TASK_NONE && st->running != TASK_SCAN, installed = tasks_installed();
    float x = c.x + 32, w = c.w - 64;
    text_draw(x, text_base(c.y + 46, 30), 30, C_TEXT, "Game files");
    text_draw(x, text_base(c.y + 80, 15), 15, C_DIM,
              "Pluckomp builds the game from your own dump. Your files and keys never leave this PC.");

    char upd[PATH_CAP * 2] = "";
    for (int i = 0; i < se->update_count; i++) {
        size_t k = strlen(upd);
        snprintf(upd + k, sizeof upd - k, "%s%s", i ? " + " : "", se->updates[i]);
    }
    char update[48];
    snprintf(update, sizeof update, "Update %s", st->target);
    // Beside the update, what the chosen files hold once they were looked into.
    const char *labels[3] = {"Base game", update, "Keys"};
    const char *hints[3] = {"NSP or XCI, from your cartridge or the eShop",
                            st->files_text[0] ? st->files_text : "The only version supported. Not needed if merged in",
                            "prod.keys, dumped from your own console"};
    int wrong = st->files == FILES_WRONG || st->files == FILES_UNREADABLE;
    static const int icons[3] = {ICON_CART, ICON_LAYERS, ICON_KEY};
    const SDL_Color tints[3] = {C_RED, C_BLUE, C_GOLD};
    const char *vals[3] = {se->base, upd, se->keys};
    float y = c.y + 110;
    for (int i = 0; i < 3; i++, y += 92) {
        SDL_FRect row = {x, y, w, 80};
        draw_rrect(row, 18, (SDL_Color){255, 255, 255, 12});
        draw_rrect_line(row, 18, 1, (SDL_Color){255, 255, 255, 16});
        float cy = y + 40;
        draw_circle(x + 40, cy, 24, alpha(tints[i], 60));
        draw_icon(icons[i], x + 40, cy, 26, tints[i]);
        if (i == PICK_UPDATE && wrong) {
            draw_circle(x + 58, cy + 17, 10, C_AMBER);
            draw_icon(ICON_ALERT, x + 58, cy + 17, 13, C_GOLD_INK);
        } else if (vals[i][0]) {
            draw_circle(x + 58, cy + 17, 10, C_LEAF);
            draw_icon(ICON_CHECK, x + 58, cy + 17, 13, C_LEAF_DARK);
        }
        text_draw(x + 80, text_base(y + 22, 18), 18, C_TEXT, labels[i]);
        float lw = text_width(18, labels[i]);
        char fit[PATH_CAP];
        SDL_Color hc = i != PICK_UPDATE || !st->files_text[0] ? C_FAINT : wrong ? C_AMBER : C_LEAF;
        text_draw(x + 92 + lw, text_base(y + 22, 13), 13, hc, text_fit(13, hints[i], w - 244 - lw, 0, fit, sizeof fit));
        const char *v = vals[i][0] ? vals[i] : i == PICK_UPDATE ? "Not chosen (optional)" : "Not chosen";
        text_draw(x + 80, text_base(y + 52, 15), 15, vals[i][0] ? C_DIM : alpha(C_FAINT, 220),
                  text_fit(15, v, w - 260, 1, fit, sizeof fit));
        if (button((SDL_FRect){x + w - 136, cy - 21, 120, 42}, "Choose", -1, BTN_GLASS, !busy)) choose((Pick)i);
    }

    // What the install needs, as three small facts.
    static const char *const facts[3] = {"About 20 GB free disk space", "4 GB free memory (8 GB builds faster)",
                                         "20 to 30 minutes the first time"};
    float fx = x;
    for (int i = 0; i < 3; i++) {
        draw_icon(ICON_INFO, fx + 9, y + 12, 16, C_FAINT);
        text_draw(fx + 24, text_base(y + 12, 14), 14, C_FAINT, facts[i]);
        fx += text_width(14, facts[i]) + 52;
    }

    // The running task or its error; when there is none, the three steps from here to playing.
    SDL_FRect sb = {x, y + 44, w, 0};
    float need = status_block(sb, st, 1, 0);
    if (need > 0 && sb.y + need < c.y + c.h - 92) status_block(sb, st, 0, 0);
    else if (need <= 0) {
        static const char *const steps[3][2] = {{"Choose your files", "Your dump and your keys"},
                                                {"Install", "Builds a native PC game"},
                                                {"Play", "Saves stay in profile/"}};
        const SDL_Color dots[3] = {C_RED, C_GOLD, C_BLUE};
        int done[3] = {files_chosen(se) && !wrong, installed && !st->outdated, 0};
        float sw = (w - 32) / 3, sy = y + 60;
        for (int i = 0; i < 3; i++) {
            float sx = x + (sw + 16) * (float)i;
            SDL_FRect s = {sx, sy, sw, 76};
            draw_rrect(s, 18, (SDL_Color){0, 0, 0, 50});
            draw_circle(sx + 38, sy + 38, 20, done[i] ? C_LEAF : dots[i]);
            if (done[i]) draw_icon(ICON_CHECK, sx + 38, sy + 38, 20, C_LEAF_DARK);
            else {
                char num[4];
                snprintf(num, sizeof num, "%d", i + 1);
                text_center(sx + 38, sy + 38, 20, i == 1 ? C_GOLD_INK : (SDL_Color){255, 255, 255, 255}, num);
            }
            text_draw(sx + 72, text_base(sy + 28, 18), 18, C_TEXT, steps[i][0]);
            text_draw(sx + 72, text_base(sy + 52, 14), 14, C_FAINT, steps[i][1]);
        }
    }
    SDL_FRect ib = {x + w - 260, c.y + c.h - 84, 260, 56};
    int ready = files_chosen(se) && !wrong, rebuild = installed && !st->outdated;
    char install[48], swap[200];
    snprintf(install, sizeof install, st->outdated ? "Install %s" : "Install", st->target);
    snprintf(swap, sizeof swap, "Install %s replaces your %s game and deletes its old build. Your saves and settings are kept.",
             st->target, st->game);
    if (button(ib, rebuild ? "Rebuild" : install, rebuild ? ICON_REFRESH : ICON_DOWNLOAD,
               rebuild ? BTN_GLASS : BTN_PRIMARY, st->running == TASK_NONE && ready))
        task_start(TASK_INSTALL);
    text_wrap(x, text_base(ib.y + 28, 14) - 9, w - 300, 14, 19, C_FAINT,
              st->outdated ? swap
              : installed ? "Rebuild makes the game again from these files, keeping your saves and the shader cache."
              : ready   ? "Install downloads the build tools (about 190 MB), unpacks your game and compiles it."
                        : "Choose the base game and the keys to install. The update is needed unless merged in.",
              2, 1);
}

// ---- Settings

static void value_control(SDL_FRect r, int t, int k, int enabled, int focused) {
    char buf[96];
    const char *v = prefs_value(t, k, buf, sizeof buf);
    int pending = prefs_pending(t, k), typing = prefs_typing(t, k);
    SDL_FRect lb = {r.x, r.y + (r.h - 32) / 2, 32, 32}, rb = {r.x + r.w - 32, lb.y, 32, 32};
    int i, n;
    prefs_position(t, k, &i, &n);
    for (int side = 0; side < 2; side++) {
        SDL_FRect b = side ? rb : lb;
        int can = enabled && (side ? i < n - 1 || i < 0 : i > 0 || i < 0);
        int hv = can && hit(b);
        draw_circle(b.x + 16, b.y + 16, 16, (SDL_Color){255, 255, 255, (Uint8)(hv ? 46 : focused && can ? 26 : 14)});
        draw_icon(side ? ICON_RIGHT : ICON_LEFT, b.x + 16, b.y + 16, 16, can ? C_TEXT : alpha(C_FAINT, 120));
        if (hv && g_click) prefs_step(t, k, side ? 1 : -1, 0);
    }
    SDL_Color ink = !enabled ? C_FAINT : typing ? C_GOLD : pending ? C_GOLD : C_TEXT;
    char fit[96];
    text_center(r.x + r.w / 2, r.y + r.h / 2 - 3, 17, ink, text_fit(17, v, r.w - 84, 0, fit, sizeof fit));
    // Where the value sits in its list: a dot per choice, or a bar for long lists.
    float tw = r.w - 110, tx = r.x + 55, ty = r.y + r.h - 7;
    if (i >= 0 && n > 1) {
        if (n <= 14) {
            float gap = tw / (float)(n - 1);
            if (gap > 14) gap = 14, tx = r.x + (r.w - gap * (float)(n - 1)) / 2;
            for (int d = 0; d < n; d++)
                draw_circle(tx + gap * (float)d, ty, d == i ? 3.0f : 2.0f,
                            d == i ? (enabled ? (pending ? C_GOLD : C_LEAF) : C_FAINT) : (SDL_Color){255, 255, 255, 40});
        } else {
            draw_rrect((SDL_FRect){tx, ty - 2, tw, 4}, 2, (SDL_Color){255, 255, 255, 34});
            draw_rrect((SDL_FRect){tx, ty - 2, fmaxf(tw * (float)i / (float)(n - 1), 4), 4}, 2,
                       enabled ? (pending ? C_GOLD : C_LEAF) : C_FAINT);
        }
    }
    // A click on the value steps forward and goes round.
    SDL_FRect mid = {lb.x + 36, r.y, r.w - 72, r.h};
    if (enabled && g_click && hit(mid)) prefs_step(t, k, 1, 1);
}

static void settings_rows(SDL_FRect area, int locked, char *help, size_t help_cap, int *help_warn) {
    int t = g_tab;
    // Rows 46 units apart, closer when the tab has more than fit (Controls).
    float info = t == 3 ? 28 : 0, pitch = (area.h - info) / (float)(prefs_rows(t) ? prefs_rows(t) : 1);
    if (pitch > 46) pitch = 46;
    float y = area.y;
    for (int k = 0; k < prefs_rows(t); k++, y += pitch) {
        SDL_FRect r = {area.x, y, area.w, pitch - 4};
        int id = focus_id(r), focused = id == g_focus;
        const char *unused = prefs_unused(t, k);
        int enabled = !locked && !unused, hover = hit(r);
        if (focused || hover) draw_rrect(r, 12, (SDL_Color){255, 255, 255, (Uint8)(focused ? 22 : 14)});
        if (focused && g_kb) draw_rrect_line(r, 12, 1.5f, alpha(C_GOLD, 200));
        int pending = prefs_pending(t, k);
        if (pending) draw_circle(r.x + 12, r.y + r.h / 2, 4, C_GOLD);
        text_draw(r.x + 26, text_base(r.y + r.h / 2, 18), 18, unused ? C_FAINT : pending ? (SDL_Color){255, 236, 170, 255} : C_TEXT,
                  prefs_label(t, k));
        value_control((SDL_FRect){r.x + r.w - 360, r.y, 350, r.h}, t, k, enabled, focused);
        if (focused && enabled) {
            if (g_step) prefs_step(t, k, g_step, 0), g_step = 0;
            if (g_activate) prefs_step(t, k, 1, 1), g_activate = 0;
            if (g_digit > -2) prefs_type(t, k, g_digit), g_digit = -2;
        }
        if (focused || (hover && !g_kb)) {
            if (unused) str_copy(help, help_cap, unused), *help_warn = 1;
            else prefs_help(t, k, help, help_cap), *help_warn = 0;
        }
    }
    if (t == 3) {   // Controls: the bindings are mapped in the game, which captures the inputs
        y += 2;
        draw_icon(ICON_INFO, area.x + 16, y + 12, 16, C_FAINT);
        text_draw(area.x + 32, text_base(y + 12, 14), 14, C_FAINT,
                  "Key and button mapping is in the game: Options, PC Settings, Controls, Map controls.");
    }
}

// The Launcher tab: things the launcher does at once rather than settings to apply.
static void launcher_rows(SDL_FRect area, const Status *st, int locked, char *help, size_t help_cap) {
    char dll[PATH_CAP];
    path_join(dll, sizeof dll, g_dir, "game/nvngx_dlss.dll");   // any nvngx_dlss.dll counts, ours or the player's
    int have = file_exists(dll), busy = st->running != TASK_NONE;
    char progress[64] = "Downloading...";
    if (st->running == TASK_DLSS && st->frac >= 0)
        snprintf(progress, sizeof progress, "Downloading... %d%%", (int)(st->frac * 100 + 0.5f));
#ifdef _WIN32
    const char *no_ngx = "Not available: this PC has no NVIDIA driver with DLSS support.";
#else
    const char *no_ngx = "Not offered on Linux yet: the game upscales with FSR.";
#endif
    const char *dlss_state = have ? "Installed: game/nvngx_dlss.dll is in place."
                             : !g_ngx ? no_ngx
                             : st->running == TASK_DLSS ? progress
                                                        : "Not downloaded. The game uses AMD FSR, which is built in.";
    struct { const char *title, *desc; int icon; SDL_Color tint; } rows[] = {
        {"NVIDIA DLSS (experimental)", dlss_state, ICON_DOWNLOAD, C_LEAF},
        {"Safe display", safe_display_on()
                             ? "On: a 1280 x 720 window at 30 FPS with VSync and plain graphics. Off puts your own display settings back."
                             : "A 1280 x 720 window at 30 FPS with VSync and plain graphics, for when the game shows nothing.",
         ICON_CHECK, C_BLUE},
        {"Reset all settings", "Every PC setting back to its default, key bindings included. Your saves are kept.",
         ICON_REFRESH, C_RED},
        {"Profile folder", "Your saves and settings.ini.", ICON_FOLDER, C_GOLD},
    };
    float y = area.y;
    for (int i = 0; i < 4; i++, y += 92) {
        SDL_FRect r = {area.x, y, area.w, 80};
        draw_rrect(r, 18, (SDL_Color){255, 255, 255, 12});
        draw_rrect_line(r, 18, 1, (SDL_Color){255, 255, 255, 16});
        draw_circle(r.x + 38, r.y + 40, 22, alpha(rows[i].tint, 56));
        draw_icon(rows[i].icon, r.x + 38, r.y + 40, 22, rows[i].tint);
        text_draw(r.x + 74, text_base(r.y + 26, 18), 18, C_TEXT, rows[i].title);
        text_wrap(r.x + 74, r.y + 52, area.w - 360, 14, 18, i == 0 && have ? C_LEAF : C_DIM, rows[i].desc, 2, 1);
        float bx = r.x + r.w - 16, by = r.y + 19;
        if (i == 0) {
            if (button((SDL_FRect){bx - 110, by, 110, 42}, "License", -1, BTN_GHOST, 1)) SDL_OpenURL(DLSS_LICENSE_URL);
            if (have) {
                SDL_FRect b = {bx - 270, by, 150, 42};
                draw_rrect(b, 14, (SDL_Color){0, 0, 0, 120});
                draw_icon(ICON_CHECK, b.x + 30, b.y + 21, 16, C_FAINT);
                text_draw(b.x + 44, text_base(b.y + 21, 16), 16, C_FAINT, "Installed");
            } else if (button((SDL_FRect){bx - 270, by, 150, 42}, "Download", ICON_DOWNLOAD, BTN_PRIMARY, g_ngx && !busy))
                ask_dlss();
        } else if (i == 1) {
            int on = safe_display_on();
            text_right(bx - 90, by + 21, 16, on ? C_LEAF : C_FAINT, on ? "On" : "Off");
            if (toggle((SDL_FRect){bx - 76, by + 3, 76, 36}, on, !locked)) {
                if (!set_safe_display(!on)) toast(1, "Could not write profile/settings.ini.");
                else if (!on) toast(0, "Safe display is on: a 720p window at 30 FPS the next time you play.");
                else toast(0, "Safe display is off: your own display settings are back.");
                prefs_load();
            }
        } else if (i == 2) {
            if (button((SDL_FRect){bx - 200, by, 200, 42}, "Reset...", -1, BTN_DANGER, !locked))
                modal(MODAL_RESET, "Reset every setting?",
                      "Every PC setting goes back to its default, including window, graphics, audio and key bindings. "
                      "Your saves are not touched. This cannot be undone.",
                      "Reset", "Cancel", NULL, 1, 1);
        } else if (button((SDL_FRect){bx - 200, by, 200, 42}, "Open", ICON_FOLDER, BTN_GLASS, 1)) {
            char prof[PATH_CAP];
            path_join(prof, sizeof prof, g_dir, "profile");
            mkdirs(prof);
            plat_open_folder(prof);
        }
        if (hit(r)) str_copy(help, help_cap, rows[i].desc);
    }
}

static void page_settings(const Status *st) {
    SDL_FRect c = {408, 24, 848, 672};
    card(c, 26);
    int locked = st->running != TASK_NONE;
    float x = c.x + 24, w = c.w - 48;
    text_draw(x + 8, text_base(c.y + 46, 30), 30, C_TEXT, "Settings");
    const char *state = locked ? (st->running == TASK_PLAY ? "Close the game to change settings here" : "Wait for the task to finish")
                               : "Changes apply the next time you play";
    float sw = text_width(14, state) + 40;
    SDL_FRect chip = {x + w - sw, c.y + 30, sw, 30};
    draw_rrect(chip, 15, locked ? (SDL_Color){255, 196, 92, 40} : (SDL_Color){255, 255, 255, 16});
    draw_icon(locked ? ICON_ALERT : ICON_INFO, chip.x + 17, chip.y + 15, 15, locked ? C_AMBER : C_DIM);
    text_draw(chip.x + 30, text_base(chip.y + 15, 14), 14, locked ? C_AMBER : C_DIM, state);

    // The tabs: Q and E, or the shoulder buttons, go through them too.
    float tx = x + 4, ty = c.y + 80;
    for (int t = 0; t <= TAB_LAUNCHER; t++) {
        const char *name = t == TAB_LAUNCHER ? "Launcher" : prefs_tab_name(t);
        float tw = text_width(16, name) + 32;
        SDL_FRect r = {tx, ty, tw, 38};
        int on = t == g_tab, hv = hit(r);
        if (on) draw_rrect_grad(r, 19, (SDL_Color){176, 236, 104, 255}, (SDL_Color){120, 200, 64, 255});
        else if (hv) draw_rrect(r, 19, (SDL_Color){255, 255, 255, 26});
        text_center(r.x + tw / 2, r.y + 19, 16, on ? C_LEAF_DARK : C_DIM, name);
        if (hv && g_click && !on) set_tab(t);
        tx += tw + 6;
    }
    if (g_kb) {
        text_right(x + w - 4, ty + 19, 13, C_FAINT, "Q / E  or  LB / RB  switch tabs");
    }
    draw_rect((SDL_FRect){x, ty + 52, w, 1}, C_LINE);

    char help[600] = "";
    int warn = 0;
    SDL_FRect area = {x, ty + 64, w, c.y + c.h - 128 - 8 - (ty + 64)};
    if (g_tab == TAB_LAUNCHER) launcher_rows(area, st, locked, help, sizeof help);
    else settings_rows(area, locked, help, sizeof help, &warn);

    // The help for the row under the pointer or focus.
    SDL_FRect hb = {x, c.y + c.h - 128, w, 56};
    if (help[0]) {
        draw_rrect(hb, 16, warn ? (SDL_Color){255, 196, 92, 26} : (SDL_Color){0, 0, 0, 60});
        draw_icon(warn ? ICON_ALERT : ICON_INFO, hb.x + 24, hb.y + 18, 18, warn ? C_AMBER : C_LEAF);
        text_wrap(hb.x + 44, hb.y + 23, hb.w - 60, 15, 20, warn ? (SDL_Color){255, 226, 170, 255} : C_DIM, help, 2, 1);
    }

    // Restore defaults, Discard, Apply.
    float by = c.y + c.h - 64;
    if (g_tab != TAB_LAUNCHER) {
        if (button((SDL_FRect){x, by, 210, 44}, "Restore defaults", ICON_REFRESH, BTN_GHOST, !locked)) {
            prefs_reset_tab(g_tab);
            toast(0, "This tab's defaults are staged: Apply saves them.");
        }
        int pend = prefs_pending_count();
        char al[48];
        if (pend) snprintf(al, sizeof al, "Apply %d change%s", pend, pend == 1 ? "" : "s");
        else snprintf(al, sizeof al, "All saved");
        if (button((SDL_FRect){x + w - 230, by, 230, 44}, al, pend ? ICON_CHECK : -1, BTN_PRIMARY, pend && !locked)) {
            if (prefs_apply()) toast(0, "Saved. Your settings apply the next time you play.");
            else toast(1, "Could not write profile/settings.ini. Check that the folder is writable.");
        }
        if (pend && button((SDL_FRect){x + w - 360, by, 120, 44}, "Discard", -1, BTN_GHOST, 1)) prefs_discard();
    } else
        text_draw(x + 8, text_base(by + 22, 14), 14, C_FAINT, "These act at once. In the game: Options, PC Settings.");
}

// ---- Mods: the player's list (mods.c), the top one first

#define MOD_ROWS 5          // rows that fit; the wheel or the focus scrolls the rest
#define MOD_PITCH 72.0f
static int g_mods_top;      // the first row shown
static int g_mods_focus = -1;   // the row to focus next frame: a moved mod keeps the focus
static float g_wheel;       // this frame's wheel steps, up positive
static int g_mod_shift;     // this frame: Q / E or a shoulder button moves the focused mod

static void SDLCALL mods_picked(void *ud, const char *const *files, int filter) {
    (void)ud, (void)filter;
    for (int i = 0; files && files[i]; i++) mods_queue(files[i]);
}

static void mods_size(char *out, size_t cap, uint64_t bytes) {
    double mb = (double)bytes / 1048576.0;
    if (mb >= 1024) snprintf(out, cap, "%.1f GB", mb / 1024);
    else if (mb >= 1) snprintf(out, cap, "%.0f MB", mb);
    else snprintf(out, cap, "%.0f KB", (double)(bytes + 1023) / 1024.0);
}

static void mods_saved(int bad) {
    if (bad) toast(1, "Could not write profile/mods.txt. Check that the folder is writable.");
}

// One mod. Returns the move asked for (-1 up, 1 down), or 0.
static int mod_row(SDL_FRect r, const ModList *l, int i, int focused, int locked) {
    const Mod *m = &l->m[i];
    int hover = hit(r), bad = m->problem[0] != 0, used = mods_active(l, m), move = 0;
    draw_rrect(r, 16, (SDL_Color){255, 255, 255, (Uint8)(focused && g_kb ? 24 : hover ? 18 : 10)});
    draw_rrect_line(r, 16, 1, (SDL_Color){255, 255, 255, 16});
    if (focused && g_kb) draw_rrect_line(r, 16, 2, alpha(C_GOLD, 220));
    float cy = r.y + r.h / 2;
    // Up and down, at the left where the order reads from top to bottom.
    for (int side = 0; side < 2; side++) {
        SDL_FRect b = {r.x + 14, side ? cy + 1 : cy - 27, 26, 26};
        int can = !locked && (side ? i < l->n - 1 : i > 0), hv = can && hit(b);
        draw_rrect(b, 8, (SDL_Color){255, 255, 255, (Uint8)(hv ? 50 : can ? 18 : 6)});
        draw_icon(side ? ICON_DOWN : ICON_UP, b.x + 13, b.y + 13, 14, can ? C_TEXT : alpha(C_FAINT, 90));
        if (hv && g_click) move = side ? 1 : -1;
    }
    char fit[700], line[700];
    float tx = r.x + 56, tw = r.w - 56 - 110;
    text_draw(tx, text_base(cy - 12, 18), 18, used ? C_TEXT : C_FAINT, text_fit(18, m->name, tw, 0, fit, sizeof fit));
    SDL_Color c = C_FAINT;
    if (bad) c = C_AMBER, snprintf(line, sizeof line, "Off: %s", m->problem);
    else if (used && m->note[0]) c = m->warn ? C_AMBER : C_DIM, snprintf(line, sizeof line, "%s", m->note);
    else {
        char size[32], paks[32] = "", files[32] = "";
        mods_size(size, sizeof size, m->bytes);
        if (m->npaks) snprintf(paks, sizeof paks, "%d pak%s, ", m->npaks, m->npaks == 1 ? "" : "s");
        if (m->nfiles) snprintf(files, sizeof files, "%d file%s, ", m->nfiles, m->nfiles == 1 ? "" : "s");
        snprintf(line, sizeof line, "%s%s%s", paks, files, size);
    }
    float ix = 0;
    if (bad || (used && m->warn)) draw_icon(ICON_ALERT, tx + 8, cy + 14, 15, C_AMBER), ix = 22;
    text_draw(tx + ix, text_base(cy + 14, 14), 14, c, text_fit(14, line, tw - ix, 0, fit, sizeof fit));
    // The switch shows what the player chose; a mod with a problem stays off whatever it says.
    SDL_FRect sw = {r.x + r.w - 84, cy - 17, 68, 34};
    static float knob[64];
    int enabled = !locked && !bad, hv = enabled && hit(sw);
    draw_switch(sw, m->on && !bad, enabled && l->on, hv, &knob[i & 63]);
    if (enabled && ((g_click && hv) || (focused && g_activate))) {
        if (focused) g_activate = 0;
        mods_saved(mods_switch(i, !m->on));
    }
    return move;
}

static void page_mods(const Status *st) {
    SDL_FRect c = {408, 24, 848, 672};
    card(c, 26);
    int busy = st->running != TASK_NONE && st->running != TASK_SCAN;
    const ModList *l = mods_list();
    float x = c.x + 24, w = c.w - 48;
    text_draw(x + 8, text_base(c.y + 46, 30), 30, C_TEXT, "Mods");
    int old = tasks_installed() && !tasks_game_has_mods();
    const char *state = st->running == TASK_PLAY  ? "Close the game to change mods"
                        : st->running == TASK_MOD ? "Adding..."
                        : busy                    ? "Wait for the task to finish"
                        : st->outdated            ? "Mods need the new game: see Home"
                        : old                     ? "Update Pluckomp to play with mods"
                                                  : "Changes apply the next time you play";
    int amber = busy || old;
    float cw = text_width(14, state) + 40;
    SDL_FRect chip = {x + w - cw, c.y + 30, cw, 30};
    draw_rrect(chip, 15, amber ? (SDL_Color){255, 196, 92, 40} : (SDL_Color){255, 255, 255, 16});
    draw_icon(amber ? ICON_ALERT : ICON_INFO, chip.x + 17, chip.y + 15, 15, amber ? C_AMBER : C_DIM);
    text_draw(chip.x + 30, text_base(chip.y + 15, 14), 14, amber ? C_AMBER : C_DIM, state);

    // The switch over all of them.
    int used = 0;
    for (int i = 0; i < l->n; i++) used += mods_active(l, &l->m[i]);
    char s[256];
    if (!l->n) snprintf(s, sizeof s, "Mods change how the game looks and sounds. Yours stay in the mods folder.");
    else if (!l->on) snprintf(s, sizeof s, "All mods are off: the game plays unmodified.");
    else snprintf(s, sizeof s, "%d of %d in use. When two change the same thing, the higher one wins.", used, l->n);
    text_draw(x + 8, text_base(c.y + 94, 15), 15, C_DIM, s);
    if (l->n) {
        text_right(x + w - 96, c.y + 94, 15, l->on ? C_LEAF : C_FAINT, l->on ? "Mods on" : "Mods off");
        if (toggle((SDL_FRect){x + w - 84, c.y + 77, 68, 34}, l->on, !busy)) mods_saved(mods_switch(-1, !l->on));
    }
    draw_rect((SDL_FRect){x, c.y + 124, w, 1}, C_LINE);

    SDL_FRect area = {x, c.y + 136, w, MOD_ROWS * MOD_PITCH};
    const Mod *told = NULL;   // whose full text the help box shows
    if (!l->n) {
        float cx = area.x + area.w / 2;
        draw_circle(cx, area.y + 110, 44, alpha(C_LEAF, 40));
        draw_icon(ICON_LAYERS, cx, area.y + 110, 44, C_LEAF);
        text_center(cx, area.y + 184, 22, C_TEXT, "No mods yet");
        text_center(cx, area.y + 216, 15, C_DIM, "Add a .zip or a folder, or drop one on this window.");
        text_center(cx, area.y + 240, 15, C_DIM, "Use mods made for the Switch version of Pikmin 4.");
    } else {
        if (g_wheel != 0) g_mods_top -= g_wheel > 0 ? 1 : -1;
        int first = g_fcount;
        if (g_mods_focus >= 0) g_focus = first + g_mods_focus, g_mods_focus = -1;
        int sel = g_focus - first;
        if (g_kb && sel >= 0 && sel < l->n) {   // keep the focused row in view
            if (sel < g_mods_top) g_mods_top = sel;
            if (sel >= g_mods_top + MOD_ROWS) g_mods_top = sel - MOD_ROWS + 1;
        }
        if (g_mods_top > l->n - MOD_ROWS) g_mods_top = l->n - MOD_ROWS;
        if (g_mods_top < 0) g_mods_top = 0;
        int from = -1, by = 0, n = l->n;
        float rw = n > MOD_ROWS ? w - 16 : w;
        for (int i = 0; i < l->n; i++) {   // a row scrolled away still counts in the focus order
            int shown = i >= g_mods_top && i < g_mods_top + MOD_ROWS;
            SDL_FRect r = {area.x, shown ? area.y + MOD_PITCH * (float)(i - g_mods_top) : -1000, rw, MOD_PITCH - 6};
            int focused = focus_id(r) == g_focus;
            if (!shown) continue;
            int d = mod_row(r, l, i, focused, busy);
            if (focused && g_mod_shift && !busy) d = g_mod_shift;
            if (d) from = i, by = d;
            if (hit(r) || (focused && g_kb)) told = &l->m[i];
        }
        if (n > MOD_ROWS) {
            SDL_FRect bar = {area.x + w - 6, area.y, 6, area.h - 6};
            float bh = bar.h * MOD_ROWS / (float)n;
            draw_rrect(bar, 3, (SDL_Color){255, 255, 255, 16});
            draw_rrect((SDL_FRect){bar.x, bar.y + (bar.h - bh) * (float)g_mods_top / (float)(n - MOD_ROWS), 6, bh}, 3,
                       (SDL_Color){255, 255, 255, 70});
        }
        if (from >= 0 && from + by >= 0 && from + by < n) {
            mods_saved(mods_move(from, by));
            if (g_kb) g_mods_focus = from + by;
            told = NULL;
        }
    }

    // The whole text of the mod under the pointer or focus, else how the page works.
    SDL_FRect hb = {x, c.y + c.h - 168, w, 88};
    int warn = told && (told->problem[0] || (mods_active(l, told) && told->warn));
    const char *help = !told                                       ? NULL
                       : told->problem[0]                          ? told->problem
                       : mods_active(l, told) && told->note[0]     ? told->note
                                                                   : NULL;
    if (!help && l->n)
        help = g_kb ? "Enter or A switches a mod on or off. Q and E, or LB and RB, move it up and down."
                    : "Your save is shared by all mods. It is copied to profile/save-mods before the first game with other mods.";
    if (help) {
        draw_rrect(hb, 16, warn ? (SDL_Color){255, 196, 92, 26} : (SDL_Color){0, 0, 0, 60});
        draw_icon(warn ? ICON_ALERT : ICON_INFO, hb.x + 24, hb.y + 22, 18, warn ? C_AMBER : C_LEAF);
        text_wrap(hb.x + 44, hb.y + 27, hb.w - 60, 15, 20, warn ? (SDL_Color){255, 226, 170, 255} : C_DIM, help, 3, 1);
    }

    float by = c.y + c.h - 64;
    static const SDL_DialogFileFilter kinds[] = {{"Mods (ZIP, PAK)", "zip;pak"}, {"All files", "*"}};
    if (button((SDL_FRect){x, by, 150, 44}, "Add file", ICON_DOWNLOAD, BTN_PRIMARY, !busy))
        SDL_ShowOpenFileDialog(mods_picked, NULL, g_win, kinds, 2, NULL, true);
    if (button((SDL_FRect){x + 162, by, 160, 44}, "Add folder", ICON_FOLDER, BTN_GLASS, !busy))
        SDL_ShowOpenFolderDialog(mods_picked, NULL, g_win, NULL, true);
    if (button((SDL_FRect){x + w - 220, by, 220, 44}, "Open mods folder", ICON_FOLDER, BTN_GHOST, 1)) {
        char dir[PATH_CAP];
        path_join(dir, sizeof dir, g_dir, "mods");
        mkdirs(dir);
        plat_open_folder(dir);
    }
}

// A file or folder dropped on the window is a mod to add, on any page.
static void dropped(const char *path) {
    if (g_status.running && g_status.running != TASK_SCAN && g_status.running != TASK_MOD) {
        toast(1, g_status.running == TASK_PLAY ? "Close the game to add mods." : "Wait for the task to finish, then add mods.");
        return;
    }
    mods_queue(path);
    if (!g_modal.what) go(PAGE_MODS);
}

// TASK_MOD ended: the new mods are in the list, on and on top; what could not be added is said in a dialog.
static void mods_added(void) {
    SDL_LockMutex(g_status.mu);
    char notice[sizeof g_status.notice], error[sizeof g_modal.text];
    int failed = g_status.failed;
    str_copy(notice, sizeof notice, g_status.notice);
    str_copy(error, sizeof error, g_status.error);
    SDL_UnlockMutex(g_status.mu);
    g_mods_top = 0;
    if (notice[0]) toast(0, notice);
    if (!failed) return;
    dismiss_error();
    const char *text = strstr(error, ": ");   // without the step's name, which fail puts first
    modal(MODAL_RESULT, "Not added", text ? text + 2 : error, "OK", NULL, NULL, 0, 0);
}

// ---- the dialog and the toast over everything

static void modal_answer(int b) {
    int what = g_modal.what;
    g_modal.what = MODAL_NONE;
    if (what == MODAL_DLSS) {
        if (b == 1) {
            SDL_OpenURL(DLSS_LICENSE_URL);
            g_modal.what = MODAL_DLSS;   // stays open, as before
        } else if (b == 0) {
            set_dlss("yes");
            task_start(TASK_DLSS);
        }
    } else if (what == MODAL_RESET && b == 0) {
        int count, r = reset_game_settings(&count);
        if (r > 0) {   // with every setting at its default there is nothing for Safe display to put back
            char backup[PATH_CAP];
            safe_backup_path(backup, sizeof backup);
            SDL_RemovePath(backup);
        }
        prefs_discard();
        prefs_load();
        if (r > 0) toast(0, count ? "Every setting is back to its default." : "Nothing to reset: every setting is at its default.");
        else toast(1, "Reset failed. Check profile/settings.ini permissions.");
    } else if (what == MODAL_LEAVE) {
        int to = g_leave_to;
        g_leave_to = -1;
        if (b == 0 && !prefs_apply()) {
            toast(1, "Could not write profile/settings.ini; your changes are kept.");
            return;
        }
        if (b == 0) toast(0, "Saved. Your settings apply the next time you play.");
        if (b == 1) prefs_discard();
        if (b <= 1 && to >= 0) go(to);
    } else if (what == MODAL_QUIT && b == 0) g_quit = 1;
}

static void draw_modal(void) {
    draw_rect((SDL_FRect){0, 0, W, H}, (SDL_Color){0, 10, 4, 150});
    float w = 560;
    int lines = text_wrap(0, 0, w - 64, 16, 23, C_TEXT, g_modal.text, 8, 0);
    float h = 150 + 23.0f * (float)lines;
    SDL_FRect r = {(W - w) / 2, (H - h) / 2, w, h};
    draw_shadow(r, 24, 40, 14, (SDL_Color){0, 0, 0, 160});
    draw_rrect_grad(r, 24, (SDL_Color){24, 60, 48, 252}, (SDL_Color){14, 38, 32, 252});
    draw_rrect_line(r, 24, 1, (SDL_Color){255, 255, 255, 34});
    text_draw(r.x + 32, text_base(r.y + 42, 24), 24, C_TEXT, g_modal.title);
    text_wrap(r.x + 32, r.y + 82, w - 64, 16, 23, C_DIM, g_modal.text, 8, 1);
    float bx = r.x + r.w - 28;
    for (int i = g_modal.n - 1; i >= 0; i--) {
        float bw = text_width(17, g_modal.btn[i]) + 44;
        SDL_FRect b = {bx - bw, r.y + r.h - 66, bw, 44};
        // Red marks the button that does the harm, the first one, whichever has the focus at first (Reset: Cancel).
        int harm = g_modal.what == MODAL_RESET || g_modal.what == MODAL_QUIT;
        int style = harm ? (i == 0 ? BTN_DANGER : BTN_GLASS) : i == g_modal.primary ? BTN_PRIMARY : BTN_GHOST;
        int hv = hit(b);
        if (g_moved && hv) g_modal.focus = i, g_kb = 0;
        // Drawn as a button, answered here: the dialog keeps its own focus.
        int save_focus = g_focus, save_act = g_activate, save_click = g_click;
        g_focus = -100, g_activate = 0, g_click = 0;
        button(b, g_modal.btn[i], -1, style, 1);
        g_focus = save_focus, g_activate = save_act, g_click = save_click;
        if (g_kb && g_modal.focus == i) focus_ring(b, 14);
        if (g_click && hv) {
            g_click = 0;
            modal_answer(i);
            return;
        }
        bx -= bw + 10;
    }
    if (g_activate) {
        g_activate = 0;
        modal_answer(g_modal.focus);
    }
}

static void draw_toast(void) {
    if (!g_toast[0] || SDL_GetTicks() > g_toast_until) return;
    float left = (float)(g_toast_until - SDL_GetTicks()), a = left < 400 ? left / 400 : 1;
    float w = text_width(16, g_toast) + 64;
    SDL_FRect r = {408 + (848 - w) / 2, 30, w, 44};
    draw_shadow(r, 22, 16, 6, (SDL_Color){0, 0, 0, (Uint8)(120 * a)});
    draw_rrect(r, 22, g_toast_bad ? (SDL_Color){120, 34, 28, (Uint8)(245 * a)} : (SDL_Color){24, 70, 40, (Uint8)(245 * a)});
    draw_rrect_line(r, 22, 1, (SDL_Color){255, 255, 255, (Uint8)(40 * a)});
    draw_icon(g_toast_bad ? ICON_ALERT : ICON_CHECK, r.x + 26, r.y + 22, 18, alpha(g_toast_bad ? C_RED : C_LEAF, (int)(255 * a)));
    text_draw(r.x + 44, text_base(r.y + 22, 16), 16, alpha(C_TEXT, (int)(255 * a)), g_toast);
}

// ---- drifting pollen over the art

static void pollen(void) {
    float t = (float)SDL_GetTicks() / 1000.0f;
    for (int i = 0; i < 34; i++) {
        float ph = (float)i * 2.39996f, speed = 6 + (float)(i % 5) * 3;
        float y = fmodf(700 - t * speed + (float)(i * 97 % 640), 700) + 10;
        float x = 400 + fmodf((float)(i * 211 % 900) + sinf(t * 0.4f + ph) * 30, 880);
        float r = 1.2f + (float)(i % 3) * 0.7f, tw = 0.6f + 0.4f * sinf(t * 1.3f + ph);
        draw_circle(x, y, r * 4, (SDL_Color){255, 246, 200, (Uint8)(22 * tw)});
        draw_circle(x, y, r, (SDL_Color){255, 250, 225, (Uint8)(190 * tw)});
    }
}

// ---- the frame

static void handle_nav(void) {
    for (int i = 0; i < g_nav_n; i++) {
        int n = g_nav[i];
        g_kb = 1;
        if (g_modal.what) {
            if (n == NAV_LEFT || n == NAV_UP) g_modal.focus = (g_modal.focus + g_modal.n - 1) % g_modal.n;
            else if (n == NAV_RIGHT || n == NAV_DOWN) g_modal.focus = (g_modal.focus + 1) % g_modal.n;
            else if (n == NAV_OK) g_activate = 1;
            else if (n == NAV_BACK) modal_answer(g_modal.cancel);
            continue;
        }
        if (n == NAV_UP && g_focus > 0) g_focus--;
        else if (n == NAV_DOWN && g_focus < g_fcount_last - 1) g_focus++;
        else if (n == NAV_LEFT) g_step = -1;
        else if (n == NAV_RIGHT) g_step = 1;
        else if (n == NAV_OK) g_activate = 1;
        else if (n == NAV_BACK && g_page != PAGE_HOME) go(PAGE_HOME);
        else if (g_page == PAGE_SETTINGS && (n == NAV_TAB_PREV || n == NAV_TAB_NEXT))
            set_tab(g_tab + (n == NAV_TAB_NEXT ? 1 : -1));
        else if (g_page == PAGE_MODS && (n == NAV_TAB_PREV || n == NAV_TAB_NEXT))
            g_mod_shift = n == NAV_TAB_NEXT ? 1 : -1;
    }
    g_nav_n = 0;
}

// --preview-install: the window as it looks during a first install, going round the real steps (tasks.c
// build_and_install) with made-up progress and log lines, to check the look. Nothing runs and nothing is written.
static int g_preview;   // 0, or the step the preview starts at
static Uint64 g_preview_t0;
static void preview_install(Status *st) {
    enum { PLAIN, FILES, CHUNKS, NINJA };
    static const struct { const char *step; float secs; int kind; const char *lines[4]; } steps[] = {
        {"Checking settings and space", 3, PLAIN, {"free disk 212.4 GB (need 60), memory 21.3 of 31.9 GB free"}},
        {"Toolchain", 3, PLAIN, {"toolchain 3f9a1c2e7b4d8a10 is there", "work/src synced from versions/" PLUCKOMP_VERSION ": 0 files changed"}},
        {"Checking the game files", 4, PLAIN, {"checking the update's version", "game files: Update 2.0.1 found"}},
        {"Extracting the game data", 7, FILES, {0}},
        {"Generating C from the game code", 8, CHUNKS, {0}},
        {"Compiling the game", 14, NINJA, {0}},
        {"Shader translator", 2, PLAIN, {"translator from versions/" PLUCKOMP_VERSION "/xlate"}},
        {"Installing", 3, PLAIN, {"copying the game into game/", "committed version " PLUCKOMP_VERSION}},
    };
    enum { N = (int)(sizeof steps / sizeof *steps) };
    float total = 0;
    for (int i = 0; i < N; i++) total += steps[i].secs;
    float t = 0;
    for (int i = 0; i < g_preview - 1 && i < N; i++) t += steps[i].secs;   // --preview-install STEP starts there
    t = fmodf(t + (float)(SDL_GetTicks() - g_preview_t0) / 1000.0f, total);
    int i = 0;
    while (i < N - 1 && t >= steps[i].secs) t -= steps[i++].secs;
    float u = t / steps[i].secs;
    st->running = TASK_INSTALL, st->failed = 0, st->notice[0] = 0;
    st->step_i = i + 1, st->step_n = N;
    str_copy(st->step, sizeof st->step, steps[i].step);
    st->frac = steps[i].kind == PLAIN ? -1 : u;
    st->line_head = 0, st->line_count = 0;
    // The log holds the steps before this one too, as a real install's does.
#define LINE(...) snprintf(st->lines[st->line_count++], sizeof st->lines[0], __VA_ARGS__)
    for (int j = 0; j <= i; j++) {
        float uj = j < i ? 1 : u;
        LINE("== %s", steps[j].step);
        if (steps[j].kind == PLAIN) {
            for (int k = 0; k < 4 && steps[j].lines[k] && uj * 3 >= k; k++) LINE("%s", steps[j].lines[k]);
            continue;
        }
        for (int k = 3; k >= 0; k--) {
            float f = uj - (float)k * 0.012f;
            if (f <= 0) continue;
            if (steps[j].kind == FILES) LINE(" %d files, %.2f GiB", (int)(f * 41230), f * 11.84f);
            else if (steps[j].kind == CHUNKS) LINE("emitted %d/%d chunks", (int)(f * 1536), 1536);
            else LINE("[%d/%d] CC generated/chunk_%04d.c", (int)(f * 1612), 1612, (int)(f * 1536));
        }
    }
#undef LINE
}

// Says how the update check asked for in the sidebar ended, on the pages that do not show it.
static void check_answer(void) {
    if (!g_check_asked || g_status.running) return;
    g_check_asked = 0;
    if (g_page == PAGE_HOME) return;
    SDL_LockMutex(g_status.mu);
    int failed = g_status.failed;
    char notice[sizeof g_status.notice];
    str_copy(notice, sizeof notice, g_status.notice);
    SDL_UnlockMutex(g_status.mu);
    if (!failed) toast(0, notice);
    else if (g_page == PAGE_SETTINGS) toast(1, "Could not check for updates. Home says why.");
}

static void frame(void) {
    SDL_SetRenderDrawColor(g_ren, 10, 30, 20, 255);
    SDL_RenderClear(g_ren);
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
    if (g_bg) SDL_RenderTexture(g_ren, g_bg, NULL, &(SDL_FRect){0, 0, W, H});
    if (!g_bg_file) pollen();

    SDL_LockMutex(g_status.mu);
    Status st = g_status;   // a copy to draw from
    Settings se = g_settings;
    SDL_UnlockMutex(g_status.mu);
    if (g_preview) preview_install(&st);

    handle_nav();
    // While a dialog is open, the window under it takes no clicks and shows no hover.
    int click = g_click, moved = g_moved, act = g_activate;
    float mx = g_mx, my = g_my;
    if (g_modal.what) g_click = 0, g_moved = 0, g_activate = 0, g_mx = g_my = -1;
    g_fcount = 0;
    sidebar(&st, &se);
    if (g_page == PAGE_HOME) page_home(&st, &se);
    else if (g_page == PAGE_FILES) page_files(&st, &se);
    else if (g_page == PAGE_MODS) page_mods(&st);
    else page_settings(&st);
    g_fcount_last = g_fcount;
    if (g_focus >= g_fcount) g_focus = g_fcount - 1;
    draw_toast();
    if (g_modal.what) {
        g_click = click, g_moved = moved, g_activate = act, g_mx = mx, g_my = my;
        draw_modal();
    }
    if (g_bg_file) text_draw(420, 712, 12, (SDL_Color){230, 240, 230, 160}, "Background: background.png");
    if (g_shot && SDL_GetTicks() >= g_shot_at) {
        SDL_Surface *shot = SDL_RenderReadPixels(g_ren, NULL);
        if (!shot || !SDL_SaveBMP(shot, g_shot)) launcher_log("--shot %s: %s", g_shot, SDL_GetError());
        else launcher_log("saved the window to %s", g_shot);
        SDL_DestroySurface(shot);
        g_shot = NULL;
    }
    SDL_RenderPresent(g_ren);
    g_click = g_rclick = g_moved = g_activate = g_step = g_mod_shift = 0;
    g_wheel = 0;
    g_digit = -2;
}

// ---- the art, at the window's pixel size

static void make_background(void) {
    float px = draw_scale();
    if (g_bg) SDL_DestroyTexture(g_bg);
    g_bg = NULL;
    char art[PATH_CAP];
    path_join(art, sizeof art, g_dir, "background.png");
    if (file_exists(art)) {   // the player's own picture, stretched over the window
        SDL_Surface *s = SDL_LoadPNG(art);
        if (s) {
            g_bg = SDL_CreateTextureFromSurface(g_ren, s);
            SDL_DestroySurface(s);
        }
        if (g_bg) {
            SDL_SetTextureScaleMode(g_bg, SDL_SCALEMODE_LINEAR);
            g_bg_file = 1;
            return;
        }
        launcher_log("background: %s: %s", art, SDL_GetError());
    }
    g_bg_file = 0;
    g_bg = art_background(g_ren, (int)(W * px + 0.5f), (int)(H * px + 0.5f), px);
}

static void update_scale(int remake) {
    int ow = W, oh = H;
    SDL_GetCurrentRenderOutputSize(g_ren, &ow, &oh);
    float px = fminf((float)ow / W, (float)oh / H);
    if (px < 0.5f) px = 0.5f;
    if (fabsf(px - draw_scale()) < 0.001f && !remake) return;
    draw_set_scale(px);
    make_background();
}

static TaskKind parse_task(const char *s) {
    return !strcmp(s, "install") ? TASK_INSTALL : !strcmp(s, "update") ? TASK_UPDATE : !strcmp(s, "check") ? TASK_CHECK
           : !strcmp(s, "play")  ? TASK_PLAY : !strcmp(s, "dlss") ? TASK_DLSS : !strcmp(s, "scan") ? TASK_SCAN : TASK_NONE;
}

static void nav(int n) {
    if (g_nav_n < (int)(sizeof g_nav / sizeof *g_nav)) g_nav[g_nav_n++] = n;
}

static void key(SDL_Keycode k) {
    switch (k) {
    case SDLK_UP: nav(NAV_UP); break;
    case SDLK_DOWN: nav(NAV_DOWN); break;
    case SDLK_LEFT: nav(NAV_LEFT); break;
    case SDLK_RIGHT: nav(NAV_RIGHT); break;
    case SDLK_TAB: nav((SDL_GetModState() & SDL_KMOD_SHIFT) ? NAV_UP : NAV_DOWN); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: nav(NAV_OK); break;
    case SDLK_ESCAPE: nav(NAV_BACK); break;
    case SDLK_Q: case SDLK_PAGEUP: nav(NAV_TAB_PREV); break;
    case SDLK_E: case SDLK_PAGEDOWN: nav(NAV_TAB_NEXT); break;
    case SDLK_BACKSPACE: g_digit = -1; break;
    default:
        if (k >= SDLK_0 && k <= SDLK_9) g_digit = (int)(k - SDLK_0);
        else if (k >= SDLK_KP_1 && k <= SDLK_KP_0) g_digit = k == SDLK_KP_0 ? 0 : (int)(k - SDLK_KP_1) + 1;
    }
}

static void pad_button(Uint8 b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: nav(NAV_UP); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: nav(NAV_DOWN); break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: nav(NAV_LEFT); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: nav(NAV_RIGHT); break;
    case SDL_GAMEPAD_BUTTON_SOUTH: nav(NAV_OK); break;
    case SDL_GAMEPAD_BUTTON_EAST: nav(NAV_BACK); break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: nav(NAV_TAB_PREV); break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: nav(NAV_TAB_NEXT); break;
    default: break;
    }
}

int main(int argc, char **argv) {
    int headless = 0, page = PAGE_HOME, tab = 0;
    unsigned long after = 0;
    TaskKind first = TASK_NONE;
    for (int i = 1, n = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--")) {
            for (i++; i < argc && n < 31; i++) g_game_args[n++] = argv[i];
            break;
        }
        if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--do") && i + 1 < argc) first = parse_task(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) g_shot = argv[++i];
        else if (!strcmp(argv[i], "--shot-after") && i + 1 < argc) g_shot_at = (Uint64)atoll(argv[++i]);
        else if (!strcmp(argv[i], "--settings")) page = PAGE_SETTINGS, tab = 5;
        else if (!strcmp(argv[i], "--preview-install")) {
            g_preview = 1;
            if (i + 1 < argc && argv[i + 1][0] >= '1' && argv[i + 1][0] <= '9') g_preview = atoi(argv[++i]);
        }
        else if (!strcmp(argv[i], "--page") && i + 1 < argc) {
            const char *p = argv[++i];
            page = !strcmp(p, "files") ? PAGE_FILES : !strcmp(p, "mods") ? PAGE_MODS : !strcmp(p, "settings") ? PAGE_SETTINGS : PAGE_HOME;
        } else if (!strcmp(argv[i], "--tab") && i + 1 < argc) tab = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--after") && i + 1 < argc) after = strtoul(argv[++i], NULL, 10);
    }
    // Started by relaunch: let the launcher that started us end first, so its log and files are free.
    int after_rc = after ? plat_wait_pid(after, 15000) : 0;
    plat_init();
    const char *base = SDL_GetBasePath();
    str_copy(g_dir, sizeof g_dir, base ? base : ".");
    size_t n = strlen(g_dir);
    while (n > 1 && (g_dir[n - 1] == '\\' || g_dir[n - 1] == '/')) g_dir[--n] = 0;
    path_join(g_settings_path, sizeof g_settings_path, g_dir, "launcher.toml");
    tasks_startup();
    if (after_rc) launcher_log("the launcher that started this one (process %lu) is still running", after);
    settings_load(&g_settings, g_settings_path);
    if (!file_exists(g_settings_path)) settings_save(&g_settings, g_settings_path);
    if (g_status.restart && !headless) {   // a journal replaced the launcher: the new one takes over
        relaunch();
        return 0;
    }
    g_status.restart = 0;
    if (headless) return first == TASK_NONE ? 2 : task_run(first) ? 1 : 0;

    // The gamepad drives the window; the audio subsystem only names the output devices on the Settings page.
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        launcher_log("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) launcher_log("SDL audio (device names only): %s", SDL_GetError());
    if (!SDL_CreateWindowAndRenderer("Pluckomp", W, H, SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN, &g_win, &g_ren)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Pluckomp", SDL_GetError(), NULL);
        return 1;
    }
    SDL_SetRenderLogicalPresentation(g_ren, W, H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(g_ren, 1);
    draw_init(g_ren);
    update_scale(1);
    prefs_load();
    mods_refresh();
    g_ngx = plat_ngx_core();
    launcher_log("NVIDIA NGX core: %s", g_ngx ? "found, DLSS is offered" : "not found");
    g_page = page;
    if (page == PAGE_SETTINGS) set_tab(tab);
    SDL_ShowWindow(g_win);
    g_preview_t0 = SDL_GetTicks();
    if (first != TASK_NONE) task_start(first);
    SDL_SetAtomicInt(&g_scan, !g_preview && first == TASK_NONE);   // a task looks into the files itself
    TaskKind was_running = TASK_NONE;
    float stick[2] = {0, 0};
    while (!g_quit) {
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 33)) {
            do {
                SDL_ConvertEventToRenderCoordinates(g_ren, &e);
                if (e.type == SDL_EVENT_QUIT) {
                    if (!g_status.running || g_status.running == TASK_PLAY) g_quit = 1;
                    else
                        modal(MODAL_QUIT, "Stop and quit?",
                              "A task is running. Quitting stops it; the game you had before stays as it was.",
                              "Stop and quit", "Keep going", NULL, 0, 1);
                } else if (e.type == SDL_EVENT_KEY_DOWN) {
                    key(e.key.key);
                } else if (e.type == SDL_EVENT_MOUSE_MOTION) {
                    g_mx = e.motion.x, g_my = e.motion.y, g_moved = 1;
                } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    g_mx = e.button.x, g_my = e.button.y, g_moved = 1;
                    if (e.button.button == SDL_BUTTON_LEFT) g_click = 1;
                    if (e.button.button == SDL_BUTTON_RIGHT) g_rclick = 1;
                } else if (e.type == SDL_EVENT_MOUSE_WHEEL) {
                    if (!g_modal.what) g_wheel += e.wheel.y;
                } else if (e.type == SDL_EVENT_DROP_FILE) {
                    dropped(e.drop.data);
                } else if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                    // Back from the file manager, where the player may have changed the mods folder.
                    if (g_page == PAGE_MODS && g_status.running != TASK_MOD) mods_refresh();
                } else if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
                    SDL_OpenGamepad(e.gdevice.which);
                } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                    pad_button(e.gbutton.button);
                } else if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION &&
                           (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX || e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY)) {
                    // The left stick as the d-pad: one move each time it is pushed past the middle.
                    int ax = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY;
                    float v = (float)e.gaxis.value / 32767.0f;
                    if (fabsf(v) > 0.6f && fabsf(stick[ax]) <= 0.6f)
                        nav(ax ? (v < 0 ? NAV_UP : NAV_DOWN) : (v < 0 ? NAV_LEFT : NAV_RIGHT));
                    stick[ax] = v;
                } else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                    update_scale(0);
                }
            } while (SDL_PollEvent(&e));
        }
        if (!g_status.running && SDL_GetAtomicInt(&g_scan)) {
            SDL_SetAtomicInt(&g_scan, 0);
            if (tasks_can_scan()) task_start(TASK_SCAN);
        }
        if (!g_status.running && mods_waiting()) task_start(TASK_MOD);
        // The game or a task ended: settings.ini may have changed under the Settings page.
        if (was_running && !g_status.running) prefs_load(), mods_refresh();
        if (was_running == TASK_MOD && !g_status.running) mods_added();
        was_running = g_status.running;
        check_answer();
        if (g_status.restart && !g_status.running) {
            task_wait();
            frame();
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Pluckomp", g_status.notice, g_win);
            relaunch();
            g_quit = 1;
        }
        frame();
    }
    // A running build ends with us (the job); the game keeps running.
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    return 0;
}
