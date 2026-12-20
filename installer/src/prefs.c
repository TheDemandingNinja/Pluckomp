// The game's PC settings on the launcher's Settings page (launcher.h, prefs.c): the rows of the game's own PC Settings
// page (runtime/settings_schema.c, built into the launcher), their values in profile/settings.ini, the changes waiting
// for Apply and Apply itself. The game reads settings.ini when it starts, so everything applied here takes effect at
// the next Play.
//
// This follows runtime/settings_model.c, which does the same for the page inside the game: a value is the
// environment's, else settings.ini's, else the default (runtime/cfg_defaults.h); a change is a choice of the row's list
// or, for the frame limit, a number typed from 30 to 240; Apply writes every change in one atomic edit that keeps
// comments and other lines (runtime/settings_ini.h ini_edit). Map controls (key bindings) and the Debug tab stay in the
// game, which can capture the inputs they need.
#include "launcher.h"
#include "../../runtime/cfg_defaults.h"
#include "../../runtime/settings_ini.h"
#include "../../runtime/settings_schema.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void input_select_controller(void);   // schema_stubs.c: the hook that marks the Controller row
void audio_apply_volume(void);        // and the volume rows

// ---- settings.ini as read at prefs_load

#define FILE_MAX 160
static struct { char name[64]; char value[64]; } file_vals[FILE_MAX];
static int file_n, file_bad;   // file_bad: settings.ini is there but could not be read; Apply refuses to write it

static void ini_path(char *out, size_t cap) { path_join(out, cap, g_dir, "profile/settings.ini"); }

static const char *file_get(const char *name) {
    for (int i = 0; i < file_n; i++)
        if (!strcmp(file_vals[i].name, name)) return *file_vals[i].value ? file_vals[i].value : NULL;
    return NULL;
}

const char *prefs_file_value(const char *name) { return file_get(name); }

static int from_env(const char *name) {
    const char *v = getenv(name);
    return v && *v;
}

// The value the game would start with (runtime/cfg.c cfg_value).
static const char *value_of(const char *name) {
    const char *v = getenv(name);
    if (v && *v) return v;
    v = file_get(name);
    return v ? v : cfg_default_of(name);
}

// ---- the rows the page shows: every row with a setting behind it, tabs Display to Pluckomp

#define TABS 5   // TAB_DISPLAY .. TAB_PLUCKOMP
static int rows_of[TABS][ROWS_ALLOC], rows_n[TABS];
static char pend[TABS][ROWS_ALLOC][24];   // a change waiting for Apply: the value; "" for none
static int typing_tab = -1, typing_row, typing_val;   // a frame limit being typed

static const Row *row(int t, int r) { return &settings_tabs[t].rows[rows_of[t][r]]; }

static const char *window_mode(void) {
    const char *m = getenv("PLUCKOMP_WINDOW_MODE");
    if (!m || !*m) m = file_get("PLUCKOMP_WINDOW_MODE");
    if (m) return m;
    // Unset: the older PLUCKOMP_FULLSCREEN decides, 1 being borderless (runtime/gfx_present.c gfx_cfg_window_mode)
    return !strcmp(value_of("PLUCKOMP_FULLSCREEN"), "1") ? "borderless" : "windowed";
}

static const char *current(const Row *r) { return r->choices == window_mode_choices ? window_mode() : value_of(r->key); }

static const char *shown(int t, int r) { return pend[t][r][0] ? pend[t][r] : current(row(t, r)); }

// The value shown for a setting by name: changed and not applied, else in use.
static const char *shown_key(const char *key) {
    for (int t = 0; t < TABS; t++)
        for (int r = 0; r < rows_n[t]; r++)
            if (!strcmp(row(t, r)->key, key)) return shown(t, r);
    return value_of(key);
}

static int index_of(const Row *r, const char *v) {
    for (int i = 0; i < r->n; i++)
        if (!strcmp(r->choices[i].value, v)) return i;
    return -1;
}

void prefs_load(void) {
    file_n = file_bad = 0;
    char path[PATH_CAP];
    ini_path(path, sizeof path);
    size_t len = 0;
    char *text = read_file(path, &len);
    file_bad = (!text && file_exists(path)) || (text && memchr(text, 0, len));
    for (char *line = text, *next; line && *line && !file_bad; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *hash = strchr(line, '#'), *eq = strchr(line, '='), name[64];
        if (hash) *hash = 0;
        if (!eq || !full_name(line, (size_t)(eq - line), name, sizeof name)) continue;
        char *v = eq + 1, *e;
        while (*v == ' ' || *v == '\t') v++;
        for (e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'); e--) {}
        *e = 0;
        int i = 0;
        while (i < file_n && strcmp(file_vals[i].name, name)) i++;
        if (i == FILE_MAX) break;
        if (i == file_n) file_n++;
        str_copy(file_vals[i].name, sizeof file_vals[i].name, name);
        str_copy(file_vals[i].value, sizeof file_vals[i].value, v);
    }
    free(text);
    // Changes that now match the file leave nothing to apply.
    for (int t = 0; t < TABS; t++) {
        rows_n[t] = 0;
        for (int k = 0; k < settings_tabs[t].n; k++) {
            const Row *rw = &settings_tabs[t].rows[k];
            if (rw->key[0] && rw->choices) rows_of[t][rows_n[t]++] = k;
        }
        for (int r = 0; r < rows_n[t]; r++)
            if (pend[t][r][0] && !strcmp(pend[t][r], current(row(t, r)))) pend[t][r][0] = 0;
    }
}

int prefs_tabs(void) { return TABS; }
const char *prefs_tab_name(int t) { return t == TAB_PLUCKOMP ? "General" : settings_tabs[t].name; }
int prefs_rows(int t) { return rows_n[t]; }
const char *prefs_label(int t, int r) { return row(t, r)->label; }
int prefs_pending(int t, int r) { return pend[t][r][0] != 0; }
int prefs_typing(int t, int r) { return t == typing_tab && r == typing_row ? typing_val : 0; }
int prefs_is_fps(int t, int r) { return row(t, r)->choices == fps_choices; }

// The help text without what is true only inside the game (Apply there, its 15 second display check).
const char *prefs_help(int t, int r, char *buf, size_t cap) {
    static const char *const drop[] = {" Takes effect on Apply.", " Applies the next time you start Pluckomp.",
                                       " You confirm the new mode within 15 seconds.",
                                       " You confirm the new size within 15 seconds.", " F11 switches too."};
    str_copy(buf, cap, row(t, r)->desc ? row(t, r)->desc : "");
    for (size_t i = 0; i < sizeof drop / sizeof *drop; i++) {
        char *p = strstr(buf, drop[i]);
        if (p) memmove(p, p + strlen(drop[i]), strlen(p + strlen(drop[i])) + 1);
    }
    if (prefs_is_fps(t, r)) {
        size_t n = strlen(buf);
        snprintf(buf + n, cap - n, " Type a number from 30 to 240 for a custom limit.");
    }
    return buf;
}

// The choice's position, for the value's track: *i of n, *i -1 for a value the row does not list.
void prefs_position(int t, int r, int *i, int *n) {
    *n = row(t, r)->n;
    *i = index_of(row(t, r), shown(t, r));
}

static int refresh_rate(void) {
    const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
    int hz = m && m->refresh_rate > 0 ? (int)(m->refresh_rate + 0.5f) : 60;
    return hz > 240 ? 240 : hz;
}

const char *prefs_value(int t, int r, char *buf, size_t cap) {
    const Row *rw = row(t, r);
    if (prefs_typing(t, r)) {
        snprintf(buf, cap, "%d FPS", typing_val);
        return buf;
    }
    const char *v = shown(t, r);
    int i = index_of(rw, v);
    if (i < 0) {   // a value typed into settings.ini or here that the list does not have
        if (rw->choices == fps_choices && atoi(v) > 0) snprintf(buf, cap, "Custom (%d FPS)", atoi(v));
        else snprintf(buf, cap, "%.31s", v);
        return buf;
    }
    if (rw->choices == device_choices && i > 0) {
        int n = 0;
        const char *name = NULL;
        if (rw->apply == input_select_controller) {
            SDL_JoystickID *ids = SDL_GetGamepads(&n);
            if (ids && i <= n) name = SDL_GetGamepadNameForID(ids[i - 1]);
            SDL_free(ids);
        } else {
            SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n);
            if (ids && i <= n) name = SDL_GetAudioDeviceName(ids[i - 1]);
            SDL_free(ids);
        }
        snprintf(buf, cap, "%d %.24s", i, name ? name : "(not connected)");
        return buf;
    }
    if (rw->choices == fps_choices && !strcmp(v, "display")) {
        snprintf(buf, cap, "Display (%d FPS)", refresh_rate());
        return buf;
    }
    return rw->choices[i].name;
}

// Why a row has no effect with the values shown, else NULL (runtime/settings_model.c settings_row_unused).
const char *prefs_unused(int t, int r) {
    const Row *rw = row(t, r);
    if (from_env(rw->key)) return "Set by an environment variable, which wins over settings.ini.";
    if (!strcmp(rw->key, "PLUCKOMP_WINDOW_SIZE") && !strcmp(shown_key("PLUCKOMP_WINDOW_MODE"), "borderless"))
        return "Borderless fills your monitor. Choose Windowed or Fullscreen to set a size.";
    if (!strcmp(rw->key, "PLUCKOMP_BACKGROUND_INPUT") && !strcmp(shown_key("PLUCKOMP_ASSUME_FOCUS"), "0"))
        return "Turn on Run in background to control the game while another window has focus.";
    if (!strcmp(rw->key, "PLUCKOMP_SCENE_SCALE") && from_env("PLUCKOMP_RENDER_SCALE"))
        return "The PLUCKOMP_RENDER_SCALE test override controls the scene.";
    if (!strcmp(rw->key, "PLUCKOMP_MOUSE_SENSITIVITY") && !strcmp(shown_key("PLUCKOMP_MOUSE_CAMERA"), "0"))
        return "Turn on Mouse camera first.";
    if ((rw->apply == audio_apply_volume || !strcmp(rw->key, "PLUCKOMP_OUTPUT_DEVICE")) &&
        !strcmp(value_of("PLUCKOMP_AUDIO"), "0"))
        return "Audio output is off (PLUCKOMP_AUDIO=0 in your environment or settings.ini).";
    if (!strcmp(rw->key, "PLUCKOMP_FSR_SHARPNESS")) {
        const char *u = shown_key("PLUCKOMP_UPSCALER");
        if (!strcmp(u, "game")) return "Not used: the upscaler is bilinear.";
        if (!strcmp(u, "dlss")) return "Not used: DLSS does not sharpen.";
    }
    return NULL;
}

static void stage(int t, int r, const char *v) {
    if (!strcmp(v, current(row(t, r)))) pend[t][r][0] = 0;
    else str_copy(pend[t][r], sizeof pend[t][r], v);
}

// Steps the shown value by d, stopping at the ends, or going round with wrap (runtime/settings_model.c settings_step).
void prefs_step(int t, int r, int d, int wrap) {
    typing_tab = -1;
    const Row *rw = row(t, r);
    if (prefs_unused(t, r)) return;
    int i = index_of(rw, shown(t, r)), j = i < 0 ? 0 : i + d;
    if (i < 0 && atoi(shown(t, r)) > 0) {   // a number between two of the list's: the nearest one that way
        int value = atoi(shown(t, r));
        j = 0;
        while (j < rw->n && atoi(rw->choices[j].value) < value && atoi(rw->choices[j].value) > 0) j++;
        if (d < 0 && j > 0) j--;
        if (j == rw->n) j--;
    }
    if (wrap) j = (j + rw->n) % rw->n;
    else if (j < 0 || j >= rw->n) return;
    stage(t, r, rw->choices[j].value);
}

// A digit typed on the frame limit row: the number grows to three digits, then starts again; it is staged once it is
// from 30 to 240. digit < 0 takes the last digit away.
void prefs_type(int t, int r, int digit) {
    if (!prefs_is_fps(t, r) || prefs_unused(t, r)) return;
    if (typing_tab != t || typing_row != r) typing_tab = t, typing_row = r, typing_val = 0;
    if (digit < 0) typing_val /= 10;
    else typing_val = (typing_val >= 100 ? 0 : typing_val * 10) + digit;
    if (typing_val >= 30 && typing_val <= 240) {
        char v[8];
        snprintf(v, sizeof v, "%d", typing_val);
        stage(t, r, v);
    }
    if (!typing_val) typing_tab = -1;
}

void prefs_typing_done(void) { typing_tab = -1; }

// Stages the tab's defaults (runtime/settings_model.c settings_reset_tab).
void prefs_reset_tab(int t) {
    typing_tab = -1;
    for (int r = 0; r < rows_n[t]; r++) {
        const Row *rw = row(t, r);
        if (from_env(rw->key)) continue;
        const char *v = cfg_default_of(rw->key);
        if (rw->choices == window_mode_choices)
            v = !strcmp(cfg_default_of("PLUCKOMP_FULLSCREEN"), "1") ? "borderless" : "windowed";
        if (index_of(rw, v) >= 0) stage(t, r, v);
    }
}

int prefs_pending_count(void) {
    int n = 0;
    for (int t = 0; t < TABS; t++)
        for (int r = 0; r < rows_n[t]; r++) n += pend[t][r][0] != 0;
    return n;
}

void prefs_discard(void) {
    typing_tab = -1;
    memset(pend, 0, sizeof pend);
}

// Writes every change to profile/settings.ini; 1 on success, the changes then gone, 0 with them kept.
int prefs_apply(void) {
    typing_tab = -1;
    CfgEdit edits[TABS * ROWS_ALLOC];
    int n = 0;
    for (int t = 0; t < TABS; t++)
        for (int r = 0; r < rows_n[t]; r++)
            if (pend[t][r][0]) edits[n++] = (CfgEdit){row(t, r)->key, pend[t][r]};
    if (!n) return 1;
    char folder[PATH_CAP], path[PATH_CAP];
    path_join(folder, sizeof folder, g_dir, "profile");
    ini_path(path, sizeof path);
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
    if (!ok) return 0;
    launcher_log("settings: applied %d change%s to profile/settings.ini", n, n == 1 ? "" : "s");
    prefs_discard();
    prefs_load();
    return 1;
}
