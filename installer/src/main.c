// The launcher's window: a drawn background, the three file choices, Play / Install / Update, the progress of the
// running task and the end of its log, and a Settings panel (startup display, Reset settings, NVIDIA DLSS). Also a
// headless mode for scripts and tests:
//
//   Pluckomp.exe (Pluckomp on Linux)               the window
//   Pluckomp.exe --do TASK                         start that task in the window: install, update, check, play, dlss
//   Pluckomp.exe --headless --do TASK              no window; the exit code says how it went (log: logs/)
//   ... -- ARGS                                    with play: extra arguments for the game
//   --shot FILE.bmp [--shot-after MS]              save the window once to a BMP (for docs and checks)
//   --settings                                     open the settings panel at start
//   --after PID                                    wait up to 15 s for that process to end first (relaunch)
#include "launcher.h"
#include "../../runtime/settings_ini.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 1100
#define H 680

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_bg;
static const char *g_bg_note;   // a line at the foot of the window when the built-in art is not the one shown
static float g_mx, g_my;
static int g_click;
static const char *g_shot;
static Uint64 g_shot_at;

// ---- background: background.png next to the launcher, else the art built in (art.c), else a pattern drawn here.
// The image is stretched over the 1100 x 680 window, so it should have that shape; a larger one (the built-in art is
// 2000 x 1236) stays sharp on a high-DPI screen, where the fixed-size window has more pixels.

static uint32_t rng_state = 0x9E3779B9u;
static float rnd(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return (float)(rng_state & 0xFFFFFF) / (float)0x1000000;
}

static void fill_poly(const SDL_FPoint *pts, int n, SDL_FColor c) {
    SDL_Vertex v[130];
    int idx[390], k = 0;
    if (n > 128) n = 128;
    float cx = 0, cy = 0;
    for (int i = 0; i < n; i++) cx += pts[i].x, cy += pts[i].y;
    v[0] = (SDL_Vertex){{cx / (float)n, cy / (float)n}, c, {0, 0}};
    for (int i = 0; i < n; i++) v[i + 1] = (SDL_Vertex){pts[i], c, {0, 0}};
    for (int i = 0; i < n; i++) idx[k++] = 0, idx[k++] = 1 + i, idx[k++] = 1 + (i + 1) % n;
    SDL_RenderGeometry(g_ren, NULL, v, n + 1, idx, k);
}

static void leaf(float x, float y, float len, float wid, float ang, SDL_FColor c) {
    SDL_FPoint p[64];
    int n = 0;
    float ca = cosf(ang), sa = sinf(ang);
    for (int side = 0; side < 2; side++)
        for (int i = 0; i < 32; i++) {
            float t = side ? 1.0f - (float)i / 31.0f : (float)i / 31.0f;
            float lx = (t - 0.5f) * len, ly = (side ? -1.0f : 1.0f) * wid * sinf((float)M_PI * t) * (1.0f - 0.35f * t);
            p[n++] = (SDL_FPoint){x + lx * ca - ly * sa, y + lx * sa + ly * ca};
        }
    fill_poly(p, n, c);
    SDL_SetRenderDrawColorFloat(g_ren, c.r * 0.7f, c.g * 0.8f, c.b * 0.7f, c.a * 1.2f);
    SDL_RenderLine(g_ren, x - 0.5f * len * ca, y - 0.5f * len * sa, x + 0.45f * len * ca, y + 0.45f * len * sa);
}

static void disc(float x, float y, float r, SDL_FColor c) {
    SDL_FPoint p[40];
    for (int i = 0; i < 40; i++) p[i] = (SDL_FPoint){x + r * cosf((float)i * 6.2832f / 40), y + r * sinf((float)i * 6.2832f / 40)};
    fill_poly(p, 40, c);
}

static void make_background(void) {
    char art[PATH_CAP];
    path_join(art, sizeof art, g_dir, "background.png");
    for (int from_file = file_exists(art); from_file >= 0; from_file--) {
        SDL_Surface *s = from_file ? SDL_LoadPNG(art)
                                   : SDL_LoadPNG_IO(SDL_IOFromConstMem(art_background_png, art_background_png_size), true);
        if (!s) {
            launcher_log("background: %s: %s", from_file ? art : "built-in art", SDL_GetError());
            continue;
        }
        g_bg = SDL_CreateTextureFromSurface(g_ren, s);
        SDL_DestroySurface(s);
        if (g_bg) {
            SDL_SetTextureScaleMode(g_bg, SDL_SCALEMODE_LINEAR);
            g_bg_note = from_file ? "Background: background.png" : NULL;
            return;
        }
    }
    g_bg_note = "Background: a pattern drawn by the launcher (the built-in art did not load)";
    g_bg = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, W, H);
    SDL_SetRenderTarget(g_ren, g_bg);
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
    // Dusk over a meadow: deep teal above, moss green below.
    SDL_Vertex sky[4] = {{{0, 0}, {0.05f, 0.16f, 0.20f, 1}, {0, 0}}, {{W, 0}, {0.08f, 0.20f, 0.28f, 1}, {0, 0}},
                         {{W, H}, {0.10f, 0.26f, 0.12f, 1}, {0, 0}}, {{0, H}, {0.07f, 0.22f, 0.10f, 1}, {0, 0}}};
    int quad[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(g_ren, NULL, sky, 4, quad, 6);
    for (int i = 0; i < 70; i++)   // far, faint pollen
        disc(rnd() * W, rnd() * H * 0.7f, 1 + rnd() * 2.5f, (SDL_FColor){1.0f, 0.95f, 0.7f, 0.10f + 0.15f * rnd()});
    for (int i = 0; i < 150; i++) {   // leaves, larger and brighter towards the bottom
        float y = H * (0.25f + 0.85f * rnd()), depth = y / H;
        float len = 30 + 120 * depth * rnd() + 20 * depth, g = 0.35f + 0.45f * rnd();
        SDL_FColor c = {0.15f + 0.35f * rnd() * depth, g, 0.10f + 0.12f * rnd(), 0.18f + 0.45f * depth};
        leaf(rnd() * W, y, len, len * (0.18f + 0.12f * rnd()), -1.9f + 0.9f * rnd() + (rnd() < 0.5f ? 0 : 0.6f), c);
    }
    const SDL_FColor buds[3] = {{0.92f, 0.30f, 0.25f, 0.75f}, {0.98f, 0.82f, 0.25f, 0.75f}, {0.35f, 0.55f, 0.95f, 0.75f}};
    for (int i = 0; i < 26; i++) {   // little round buds on stalks
        float x = rnd() * W, y = H * (0.55f + 0.45f * rnd()), r = 4 + 6 * rnd();
        SDL_FColor c = buds[i % 3];
        SDL_SetRenderDrawColorFloat(g_ren, 0.25f, 0.45f, 0.18f, 0.7f);
        SDL_RenderLine(g_ren, x, y, x + 3 - 6 * rnd(), y + 20 + 30 * rnd());
        disc(x, y, r, c);
        disc(x - r * 0.3f, y - r * 0.3f, r * 0.35f, (SDL_FColor){1, 1, 1, 0.35f});
    }
    SDL_SetRenderTarget(g_ren, NULL);
}

// ---- drawing helpers (SDL's 8x8 debug font, scaled)

static void text(float x, float y, float scale, SDL_Color c, const char *s) {
    SDL_SetRenderScale(g_ren, scale, scale);
    SDL_SetRenderDrawColor(g_ren, c.r, c.g, c.b, c.a);
    SDL_RenderDebugText(g_ren, x / scale, y / scale, s);
    SDL_SetRenderScale(g_ren, 1, 1);
}

// Text straight on the background art (the title): a dark copy beneath, offset down-right, keeps it readable on the
// bright sky.
static void text_shadow(float x, float y, float scale, SDL_Color c, const char *s) {
    float d = scale > 3 ? 4 : 2;
    text(x + d, y + d, scale, (SDL_Color){15, 35, 25, 190}, s);
    text(x, y, scale, c, s);
}

static void text_fit(float x, float y, float scale, SDL_Color c, const char *s, int max_chars) {
    char tmp[512];
    size_t n = strlen(s);
    if ((int)n <= max_chars || max_chars < 4) {
        text(x, y, scale, c, s);
        return;
    }
    // Keep the end of a long path: the file name matters more than the drive.
    snprintf(tmp, sizeof tmp, "...%s", s + n - (size_t)(max_chars - 3));
    text(x, y, scale, c, tmp);
}

static void rect(float x, float y, float w, float h, SDL_Color c) {
    SDL_SetRenderDrawColor(g_ren, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(g_ren, &(SDL_FRect){x, y, w, h});
}

static int button(float x, float y, float w, float h, const char *label, int enabled, int primary) {
    int hover = enabled && g_mx >= x && g_mx < x + w && g_my >= y && g_my < y + h;
    SDL_Color fill = !enabled ? (SDL_Color){60, 70, 64, 200}
                     : primary ? (hover ? (SDL_Color){250, 205, 70, 255} : (SDL_Color){235, 185, 45, 255})
                               : (hover ? (SDL_Color){90, 150, 100, 255} : (SDL_Color){62, 118, 76, 240});
    rect(x, y, w, h, fill);
    rect(x, y + h - 3, w, 3, (SDL_Color){0, 0, 0, 60});
    float tw = (float)strlen(label) * 16;
    SDL_Color tc = !enabled ? (SDL_Color){150, 160, 150, 255} : primary ? (SDL_Color){40, 30, 10, 255} : (SDL_Color){240, 250, 240, 255};
    text(x + (w - tw) / 2, y + (h - 16) / 2, 2, tc, label);
    return hover && g_click;
}

// Draws s wrapped at cols characters from (x, y), or only measures it when draw is 0; returns the number of lines.
static int wrapped(float x, float y, float scale, SDL_Color c, const char *s, int cols, int max_lines, int draw) {
    char line[256];
    int lines = 0;
    while (*s && lines < max_lines) {
        const char *nl = strchr(s, '\n');
        int n = (int)(nl ? nl - s : (long)strlen(s));
        if (n > cols) {
            n = cols;
            for (int k = cols; k > cols / 2; k--)
                if (s[k] == ' ') {
                    n = k;
                    break;
                }
        }
        if (draw) {
            snprintf(line, sizeof line, "%.*s", n, s);
            text(x, y, scale, c, line);
        }
        y += 12 * scale;   // the 8 px glyphs and 4 px between lines
        lines++;
        s += n;
        while (*s == ' ' || *s == '\n') s++;
    }
    return lines;
}

// ---- file choices

typedef enum { PICK_BASE, PICK_UPDATE, PICK_KEYS } Pick;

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
    SDL_UnlockMutex(g_status.mu);
}

static void choose(Pick what) {
    static const SDL_DialogFileFilter game[] = {{"Switch game (NSP, XCI)", "nsp;xci"}, {"All files", "*"}};
    static const SDL_DialogFileFilter upd[] = {{"Switch update (NSP)", "nsp"}, {"All files", "*"}};
    static const SDL_DialogFileFilter keys[] = {{"Keys (prod.keys)", "keys;txt"}, {"All files", "*"}};
    const SDL_DialogFileFilter *f = what == PICK_BASE ? game : what == PICK_UPDATE ? upd : keys;
    SDL_ShowOpenFileDialog(picked, (void *)(intptr_t)what, g_win, f, 2, NULL, what == PICK_UPDATE);
}

// ---- settings: the panel the Settings button opens, for now NVIDIA DLSS

static int g_ngx;             // the driver has NVIDIA's NGX core: DLSS can run on this PC
static int g_settings_open;   // the settings panel is shown over the window

static void set_dlss(const char *v) {
    SDL_LockMutex(g_status.mu);
    str_copy(g_settings.dlss, sizeof g_settings.dlss, v);
    if (settings_save(&g_settings, g_settings_path)) launcher_log("cannot write %s", g_settings_path);
    SDL_UnlockMutex(g_status.mu);
    launcher_log("DLSS: %s", v);
}

// The panel's Download button: says what will be fetched, from where and under whose license, and downloads only on
// a yes (tasks.c do_dlss). The yes is kept in launcher.toml, so an install or update that finds the DLL gone fetches it
// again (tasks.c ensure_dlss).
static void ask_dlss(void) {
    static const char msg[] =
        "Download NVIDIA DLSS? The launcher fetches nvngx_dlss.dll " DLSS_VERSION " (56 MB) from NVIDIA's own "
        "repository, github.com/NVIDIA/DLSS, checks its SHA-256 and puts it in game/. Pluckomp does not ship it; "
        "NVIDIA's RTX SDK license applies to it.";
    const SDL_MessageBoxButtonData buttons[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Download"},
                                                {0, 2, "Read the license"},
                                                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"}};
    SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, g_win, "Pluckomp: NVIDIA DLSS", msg, 3, buttons, NULL};
    for (;;) {
        int hit = 0;
        if (!SDL_ShowMessageBox(&box, &hit)) {
            launcher_log("DLSS question: %s", SDL_GetError());
            return;
        }
        if (hit == 2) {
            SDL_OpenURL(DLSS_LICENSE_URL);
            continue;
        }
        if (hit == 1) {
            set_dlss("yes");
            task_start(TASK_DLSS);
        }
        return;
    }
}

// Drawn over the window, which takes no clicks while it is open (frame).
// A prelaunch edit changes only the fields the player chose. Other profile items, including custom
// bindings and comments, survive. Read again at save time in case the game was running earlier.
static const char *const modes[] = {"windowed", "borderless", "fullscreen"};
static const char *const sizes[] = {"1280x720", "1280x800", "1600x900", "1920x1080", "2560x1440",
                                     "3840x2160", "2560x1080", "3440x1440", "5120x1440"};
static int launch_mode = -1, launch_size = -1, launch_fps;
static const char *launch_note = "Only changed fields are saved. Safe display restores 720p.";

static void reset_launch_form(void) {
    launch_mode = launch_size = -1;
    launch_fps = 0;
}

static int save_launch_settings(int safe) {
    char folder[PATH_CAP], path[PATH_CAP], fps[16];
    path_join(folder, sizeof folder, g_dir, "profile");
    path_join(path, sizeof path, folder, "settings.ini");
    if (mkdirs(folder)) return 0;
    size_t len = 0;
    char *old = read_file(path, &len);
    if ((!old && file_exists(path)) || (old && memchr(old, 0, len))) { free(old); return 0; }
    CfgEdit changes[12];
    int n = 0;
    if (safe) {
        changes[n++] = (CfgEdit){"PLUCKOMP_WINDOW_MODE", "windowed"};
        changes[n++] = (CfgEdit){"PLUCKOMP_WINDOW_SIZE", "1280x720"};
        changes[n++] = (CfgEdit){"PLUCKOMP_FPS_LIMIT", "30"};
        changes[n++] = (CfgEdit){"PLUCKOMP_VK_PRESENT", "fifo"};
        changes[n++] = (CfgEdit){"PLUCKOMP_GAME_ASPECT", "16:9"};
        changes[n++] = (CfgEdit){"PLUCKOMP_ASPECT", "fit"};
        changes[n++] = (CfgEdit){"PLUCKOMP_SCENE_SCALE", "100"};
        changes[n++] = (CfgEdit){"PLUCKOMP_UPSCALER", "game"};
        changes[n++] = (CfgEdit){"PLUCKOMP_DYNAMIC_RES", "0"};
        changes[n++] = (CfgEdit){"PLUCKOMP_BRIGHTNESS", "100"};
        changes[n++] = (CfgEdit){"PLUCKOMP_SATURATION", "100"};
    } else {
        if (launch_mode >= 0) changes[n++] = (CfgEdit){"PLUCKOMP_WINDOW_MODE", modes[launch_mode]};
        if (launch_size >= 0) changes[n++] = (CfgEdit){"PLUCKOMP_WINDOW_SIZE", sizes[launch_size]};
        if (launch_fps) {
            snprintf(fps, sizeof fps, "%d", launch_fps);
            changes[n++] = (CfgEdit){"PLUCKOMP_FPS_LIMIT", fps};
        }
    }
    char *out = ini_edit(old, len, changes, n, &len);
    int ok = out && !write_file_atomic(path, out, len);
    free(out);
    free(old);
    return ok;
}

// Reset game settings: asks first, then removes every setting from profile/settings.ini (the PC Settings page's, the
// launcher's and bindings) and keeps comments and other lines (runtime/settings_ini.h ini_reset). 1 when it reset,
// 0 when the player cancelled, -1 when the file could not be read or written; *count is the number removed.
static int reset_game_settings(int *count) {
    const SDL_MessageBoxButtonData buttons[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Cancel"},
                                                {0, 1, "Reset"}};
    SDL_MessageBoxData box = {SDL_MESSAGEBOX_WARNING, g_win, "Reset game settings",
                              "Set every PC setting back to its default, including window, graphics, audio and control "
                              "bindings? Your saves are not touched. This cannot be undone.", 2, buttons, NULL};
    int hit = 0;
    *count = 0;
    if (!SDL_ShowMessageBox(&box, &hit) || hit != 1) return 0;
    char path[PATH_CAP];
    path_join(path, sizeof path, g_dir, "profile/settings.ini");
    if (!file_exists(path)) return 1;
    size_t len = 0;
    char *old = read_file(path, &len);
    if (!old || memchr(old, 0, len)) { free(old); return -1; }
    char *out = ini_reset(old, len, count, &len);
    int ok = out && (!*count || !write_file_atomic(path, out, len));
    free(out);
    free(old);
    return ok ? 1 : -1;
}

static void launch_controls(float x, float y, int enabled, SDL_Color dim) {
    text(x, y, 1.5f, dim, "Window mode       Resolution       FPS (type 30-240)");
    y += 23;
    if (button(x, y, 200, 38, launch_mode < 0 ? "Unchanged" : modes[launch_mode], enabled, 0))
        launch_mode = launch_mode == 2 ? -1 : launch_mode + 1;
    if (button(x + 216, y, 190, 38, launch_size < 0 ? "Unchanged" : sizes[launch_size], enabled, 0))
        launch_size = launch_size + 1 == (int)(sizeof sizes / sizeof *sizes) ? -1 : launch_size + 1;
    char fps[16] = "Unchanged";
    if (launch_fps) snprintf(fps, sizeof fps, "%d", launch_fps);
    if (button(x + 420, y, 45, 38, "-", enabled, 0))
        launch_fps = launch_fps > 30 ? launch_fps - 1 : 0;
    if (button(x + 471, y, 176, 38, fps, enabled, 0)) launch_fps = 0;
    if (button(x + 653, y, 45, 38, "+", enabled, 0))
        launch_fps = launch_fps < 30 ? 30 : launch_fps < 240 ? launch_fps + 1 : 240;
    y += 50;
    int valid = (!launch_fps || (launch_fps >= 30 && launch_fps <= 240)) &&
                (launch_mode >= 0 || launch_size >= 0 || launch_fps);
    int save = button(x, y, 220, 42, "Save display", enabled && valid, 1);
    int safe = button(x + 236, y, 220, 42, "Safe display", enabled, 0);
    if (save || safe) {
        if (save_launch_settings(safe)) {
            reset_launch_form();
            launch_note = safe ? "Saved 720p windowed, 30 FPS and safe graphics." : "Display choices saved for the next start.";
        } else launch_note = "Save failed. Check profile/settings.ini permissions.";
    }
    if (button(x + 472, y, 240, 42, "Reset settings", enabled, 0)) {
        int count, r = reset_game_settings(&count);
        if (r > 0) reset_launch_form();
        if (r > 0) launch_note = count ? "Every game setting is back to its default." : "No settings were saved: all are at their defaults.";
        else if (r < 0) launch_note = "Reset failed. Check profile/settings.ini permissions.";
    }
    text(x, y + 55, 1.5f, dim, enabled ? launch_note : "Close the game and wait for tasks to finish to edit.");
}

static void settings_panel(const Status *st) {
    const float px = 170, py = 36, pw = W - 340, ph = 608;
    const SDL_Color white = {240, 248, 240, 255}, dim = {175, 200, 180, 255}, gold = {250, 210, 90, 255};
    rect(0, 0, W, H, (SDL_Color){0, 0, 0, 150});
    rect(px, py, pw, ph, (SDL_Color){10, 28, 20, 245});
    rect(px, py, pw, 4, gold);
    text_shadow(px + 24, py + 22, 3, gold, "Launcher settings");
    if (button(px + pw - 24 - 120, py + 18, 120, 36, "Close", 1, 0)) { g_settings_open = 0; reset_launch_form(); }

    text(px + 24, py + 60, 1.5f, dim, "In game: Options, PC Settings, on the title screen or in the field.");
    launch_controls(px + 24, py + 90, st->running == TASK_NONE, dim);
    float y = py + 253;
    text(px + 24, y, 2, white, "NVIDIA DLSS (experimental)");
    y += 32;
    const int cols = (int)((pw - 48) / 12);
    y += 18 * (float)wrapped(px + 24, y, 1.5f, dim,
                             "Upscales the game's 3D on NVIDIA RTX graphics cards. The game needs NVIDIA's "
                             "nvngx_dlss.dll for it, which Pluckomp does not ship: Download fetches it (56 MB) from "
                             "NVIDIA's GitHub repository and puts it in game/. Without it the game upscales with AMD "
                             "FSR, which is built in. Pick the upscaler in the game: Options, PC Settings, Graphics.",
                             cols, 8, 1);
    y += 14;
    // Any nvngx_dlss.dll in game/ counts, the launcher's or one the player put there.
    char dll[PATH_CAP];
    path_join(dll, sizeof dll, g_dir, "game/nvngx_dlss.dll");
    int have = file_exists(dll), busy = st->running != TASK_NONE;
    char progress[64] = "Downloading...";
    if (st->running == TASK_DLSS && st->frac >= 0)
        snprintf(progress, sizeof progress, "Downloading... %d%%", (int)(st->frac * 100 + 0.5f));
#ifdef _WIN32
    const char *no_ngx = "Not available: this PC has no NVIDIA driver with DLSS support.";
#else
    const char *no_ngx = "Not offered on Linux yet: the game upscales with FSR.";
#endif
    const char *status = have      ? "Installed: game/nvngx_dlss.dll is there."
                         : !g_ngx  ? no_ngx
                         : st->running == TASK_DLSS ? progress
                         : st->failed ? "Download failed: close this to see why."
                                   : "Not downloaded.";
    text(px + 24, y, 2, have ? (SDL_Color){170, 240, 160, 255} : dim, status);
    y += 36;
    int ok = g_ngx && !have && !busy;
    float bx = px + 24, bw = 300, bh = 48;
    if (have) {   // blacked out: there is nothing to download
        rect(bx, y, bw, bh, (SDL_Color){0, 0, 0, 235});
        text(bx + (bw - 14 * 16) / 2, y + (bh - 16) / 2, 2, (SDL_Color){110, 115, 110, 255}, "DLSS installed");
    } else if (button(bx, y, bw, bh, "Download DLSS", ok, 1)) ask_dlss();
    if (button(bx + bw + 16, y, 200, bh, "License", 1, 0)) SDL_OpenURL(DLSS_LICENSE_URL);
}

// ---- the frame

static void frame(void) {
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_RenderTexture(g_ren, g_bg, NULL, &(SDL_FRect){0, 0, W, H});
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);

    SDL_LockMutex(g_status.mu);
    Status st = g_status;   // a copy to draw from
    Settings se = g_settings;
    SDL_UnlockMutex(g_status.mu);
    int busy = st.running != TASK_NONE, installed = tasks_installed();
    const SDL_Color white = {240, 248, 240, 255}, dim = {175, 200, 180, 255}, gold = {250, 210, 90, 255};

    // While the settings panel is open, the window under it takes no clicks and shows no hover.
    int click = g_click;
    float mx = g_mx, my = g_my;
    if (g_settings_open) g_click = 0, g_mx = g_my = -1;
    if (button(W - 30 - 170, 30, 170, 44, "Settings", 1, 0)) g_settings_open = 1;

    text_shadow(40, 34, 6, gold, "PLUCKOMP");
    char sub[160];
    snprintf(sub, sizeof sub, "Pikmin 4 on PC, built from your own game files.   v%s", g_version);
    text_shadow(42, 92, 2, white, sub);

    rect(30, 128, W - 60, 190, (SDL_Color){8, 22, 16, 185});
    const char *labels[3] = {"Base game", "Update", "Keys file"};
    char upd[PATH_CAP * 2] = "";
    for (int i = 0; i < se.update_count; i++) {
        size_t k = strlen(upd);
        snprintf(upd + k, sizeof upd - k, "%s%s", i ? " + " : "", se.updates[i]);
    }
    const char *vals[3] = {se.base, upd, se.keys};
    for (int i = 0; i < 3; i++) {
        float y = 146 + 56.0f * (float)i;
        text(50, y + 10, 2, dim, labels[i]);
        rect(220, y, 680, 38, (SDL_Color){0, 0, 0, 90});
        text_fit(232, y + 11, 2, vals[i][0] ? white : dim, vals[i][0] ? vals[i] : "not chosen", 41);
        if (button(916, y, 150, 38, "Choose", !busy, 0)) choose((Pick)i);
    }

    float by = 336;
    if (button(30, by, 230, 56, "Play", installed && !busy, 1)) task_start(TASK_PLAY);
    if (button(276, by, 250, 56, installed ? "Rebuild" : "Install", !busy, 0)) task_start(TASK_INSTALL);
    char ulabel[64];
    if (st.update_available) snprintf(ulabel, sizeof ulabel, "Update to %s", st.latest);
    else snprintf(ulabel, sizeof ulabel, "Check updates");
    if (button(542, by, 300, 56, ulabel, !busy, 0)) task_start(st.update_available ? TASK_UPDATE : TASK_CHECK);
    if (button(858, by, 212, 56, "Folder", 1, 0)) plat_open_folder(g_dir);

    rect(30, 410, W - 60, 232, (SDL_Color){8, 22, 16, 200});
    float y = 424;
    if (st.step[0]) {
        char head[220];
        if (st.step_n > 1) snprintf(head, sizeof head, "Step %d of %d: %s", st.step_i, st.step_n, st.step);
        else snprintf(head, sizeof head, "%s", st.step);
        text(46, y, 2, busy ? gold : white, head);
        y += 26;
        if (busy) {
            rect(46, y, W - 92, 12, (SDL_Color){0, 0, 0, 120});
            float f = st.frac;
            if (f < 0) {   // unknown: a sliding block
                float t = (float)(SDL_GetTicks() % 1600) / 1600.0f;
                rect(46 + t * (W - 92 - 120), y, 120, 12, (SDL_Color){120, 200, 110, 255});
            } else rect(46, y, (W - 92) * f, 12, (SDL_Color){120, 200, 110, 255});
            y += 22;
        }
    } else {
        text(46, y, 2, white, installed ? "Ready." : "Choose your files, then press Install.");
        y += 30;
    }
    if (st.failed) {
        // A box sized to the message: a bright bar on the left, even padding round the text. The debug font's glyphs
        // are 16 px at scale 2 on a 24 px line, so n lines of text are 24 * n - 8 px tall.
        const float bx = 40, bw = W - 80, bar = 4, padx = 14, pady = 12;
        const int cols = (int)((bw - bar - 2 * padx) / 16);
        int n = wrapped(0, 0, 2, white, st.error, cols, 6, 0);
        if (n < 1) n = 1;
        float bh = 2 * pady + 24.0f * (float)n - 8;
        rect(bx, y, bw, bh, (SDL_Color){110, 28, 28, 200});
        rect(bx, y, bar, bh, (SDL_Color){235, 85, 70, 255});
        wrapped(bx + bar + padx, y + pady, 2, (SDL_Color){255, 228, 220, 255}, st.error, cols, 6, 1);
        y += bh + 10;
    } else if (st.notice[0]) {
        text(46, y, 2, (SDL_Color){170, 240, 160, 255}, st.notice);
        y += 26;
    }
    // The end of the task's log, small.
    int room = (int)((636 - y) / 12);
    for (int i = st.line_count - room; i < st.line_count && room > 0; i++) {
        if (i < 0) continue;
        text_fit(46, y, 1.5f, dim, st.lines[(st.line_head + i) % LOG_LINES], 85);
        y += 12;
    }
    if (g_settings_open) {
        g_click = click, g_mx = mx, g_my = my;
        settings_panel(&st);
    }
    if (g_bg_note) text(30, H - 22, 1, (SDL_Color){200, 215, 200, 160}, g_bg_note);
    if (g_shot && SDL_GetTicks() >= g_shot_at) {
        SDL_Surface *shot = SDL_RenderReadPixels(g_ren, NULL);
        if (!shot || !SDL_SaveBMP(shot, g_shot)) launcher_log("--shot %s: %s", g_shot, SDL_GetError());
        else launcher_log("saved the window to %s", g_shot);
        SDL_DestroySurface(shot);
        g_shot = NULL;
    }
    SDL_RenderPresent(g_ren);
    g_click = 0;
}

static int confirm_quit(void) {
    const SDL_MessageBoxButtonData buttons[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Keep going"},
                                                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 1, "Stop and quit"}};
    SDL_MessageBoxData box = {SDL_MESSAGEBOX_WARNING, g_win, "Pluckomp",
                              "A task is running. Quitting stops it; the game you had before stays as it was.", 2,
                              buttons, NULL};
    int hit = 0;
    SDL_ShowMessageBox(&box, &hit);
    return hit == 1;
}

static TaskKind parse_task(const char *s) {
    return !strcmp(s, "install") ? TASK_INSTALL : !strcmp(s, "update") ? TASK_UPDATE : !strcmp(s, "check") ? TASK_CHECK
           : !strcmp(s, "play")  ? TASK_PLAY : !strcmp(s, "dlss") ? TASK_DLSS : TASK_NONE;
}

int main(int argc, char **argv) {
    int headless = 0;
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
        else if (!strcmp(argv[i], "--settings")) g_settings_open = 1;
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

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        launcher_log("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    if (!SDL_CreateWindowAndRenderer("Pluckomp", W, H, SDL_WINDOW_HIGH_PIXEL_DENSITY, &g_win,
                                     &g_ren)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Pluckomp", SDL_GetError(), NULL);
        return 1;
    }
    SDL_SetRenderLogicalPresentation(g_ren, W, H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(g_ren, 1);
    make_background();
    g_ngx = plat_ngx_core();
    launcher_log("NVIDIA NGX core: %s", g_ngx ? "found, DLSS is offered" : "not found");
    if (first != TASK_NONE) task_start(first);
    for (int quit = 0; !quit;) {
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 33)) {
            do {
                SDL_ConvertEventToRenderCoordinates(g_ren, &e);
                if (e.type == SDL_EVENT_QUIT) {
                    if (!g_status.running || g_status.running == TASK_PLAY || confirm_quit()) quit = 1;
                } else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) {
                    g_settings_open = 0;
                    reset_launch_form();
                } else if (g_settings_open && !g_status.running && e.type == SDL_EVENT_KEY_DOWN) {
                    if (e.key.key >= SDLK_0 && e.key.key <= SDLK_9)
                        launch_fps = (launch_fps >= 100 ? 0 : launch_fps * 10) + (int)(e.key.key - SDLK_0);
                    if (e.key.key == SDLK_BACKSPACE) launch_fps /= 10;
                } else if (e.type == SDL_EVENT_MOUSE_MOTION) {
                    g_mx = e.motion.x, g_my = e.motion.y;
                } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
                    g_mx = e.button.x, g_my = e.button.y;
                    g_click = 1;
                }
            } while (SDL_PollEvent(&e));
        }
        if (g_status.restart && !g_status.running) {
            task_wait();
            frame();
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Pluckomp", g_status.notice, g_win);
            relaunch();
            quit = 1;
        }
        frame();
    }
    // A running build ends with us (the job); the game keeps running.
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    return 0;
}
