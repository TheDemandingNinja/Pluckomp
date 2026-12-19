// Settings from PLUCKOMP_* environment variables and <profile>/settings.ini (cfg.h). Defaults from TotK Recomp
// runtime/cfg.c's metas table @ afae80c (MIT).
//
// settings.ini holds one `name = value` per line (the PLUCKOMP_ prefix optional, any case; # starts a comment). The
// F1 menu's Settings screen writes it through cfg_save, which preserves comments and unrelated lines
// (debug_menu too, which cfg_save itself refuses to set). An environment variable wins
// over the file. Values read before main.c calls cfg_load (memory.c, the timer) see the environment only.
//
// Threads: cfg_get may run on any thread while the window thread calls cfg_save. A value string is never freed or
// changed once published: cfg_save stores a new copy and swaps the pointer, so a reader keeps a valid, whole string.
#include "cfg.h"
#include "settings_ini.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

static const struct { const char *name, *def; } defaults[] = {
    {"PLUCKOMP_ASYNC_PREEMPT", "1"},     // kernel.c: interrupt a core holder that runs game code too long
    {"PLUCKOMP_FREE_CORES", "0"},        // kernel.c: 1 lifts the virtual core gate (experiments only)
    {"PLUCKOMP_TIMER_1MS", "1"},         // main.c: 1 ms system timer resolution
    {"PLUCKOMP_OPERATION_MODE", "docked"},   // ov_system.c: nn::oe::GetOperationMode
    {"PLUCKOMP_LANG", "auto"},           // ov_system.c ov_language: auto follows PLUCKOMP_LOCALE or the user locale
    {"PLUCKOMP_ASSUME_FOCUS", "1"},      // gfx_present.c: keep guest threads running out of focus
    {"PLUCKOMP_BACKGROUND_INPUT", "0"},  // input.c: 1 reads the gamepad while the window has no focus
    {"PLUCKOMP_RUMBLE", "100"},          // input.c input_apply_rumble: the gamepad's rumble strength in percent
    {"PLUCKOMP_MUSIC_VOLUME", "100"}, {"PLUCKOMP_VOICE_VOLUME", "100"}, {"PLUCKOMP_EFFECTS_VOLUME", "100"},
    {"PLUCKOMP_GAME_VOLUME", "100"}, {"PLUCKOMP_MOVIE_VOLUME", "100"}, {"PLUCKOMP_OUTPUT_DEVICE", "0"},
    {"PLUCKOMP_MOUSE_CAMERA", "0"}, {"PLUCKOMP_CONTROLLER", "0"},
    {"PLUCKOMP_MOUSE_SENSITIVITY", "100"},
    {"PLUCKOMP_STICK_SENSITIVITY", "100"}, {"PLUCKOMP_MENU_SCALE", "100"}, {"PLUCKOMP_MENU_LANG", "en"},
    {"PLUCKOMP_SCENE_SCALE", "100"}, {"PLUCKOMP_BRIGHTNESS", "100"}, {"PLUCKOMP_SATURATION", "100"},
    {"PLUCKOMP_VOLUME", "100"}, {"PLUCKOMP_BACKGROUND_MUTE", "0"},
    {"PLUCKOMP_LEFT_DEADZONE", "10"}, {"PLUCKOMP_RIGHT_DEADZONE", "10"},
    {"PLUCKOMP_INVERT_RIGHT_X", "0"}, {"PLUCKOMP_INVERT_RIGHT_Y", "0"},
    {"PLUCKOMP_AUDIO", "1"},             // audio_sdl.c: 0 plays no sound in a windowed run (no device opened)
    // Window and present (gfx_present.c, gfx_window_sdl.c)
    // PLUCKOMP_WINDOW_MODE has no default here: unset, gfx_cfg_window_mode falls back to the older PLUCKOMP_FULLSCREEN.
    {"PLUCKOMP_FULLSCREEN", "0"}, {"PLUCKOMP_WINDOW_SIZE", "1920x1080"}, {"PLUCKOMP_VK_PRESENT", "mailbox"},
    {"PLUCKOMP_ASPECT", "fit"},
    {"PLUCKOMP_FPS_LIMIT", "30"},        // frame_rate.c: 30 is the game's own fixed 30 fps
    {"PLUCKOMP_FPS_OVERLAY", "0"},       // menu.c: the frame rate in the window's top left corner
    {"PLUCKOMP_MENU_BUTTONS", "nintendo"},   // menu.c menu_confirm: the F1 menu's confirm and back buttons
    // Rendering resolution (gfx_res.c, vk_texture.c render_scale_of)
    {"PLUCKOMP_RENDER_SCALE", "100"}, {"PLUCKOMP_DYNAMIC_RES", "0"},
    {"PLUCKOMP_GAME_ASPECT", "16:9"},   // gfx_res.c rt_game_width: the game's own aspect ratio
    {"PLUCKOMP_UPSCALER", "fsr"}, {"PLUCKOMP_FSR_SHARPNESS", "80"},   // vk_fsr.c
    {"PLUCKOMP_DLSS_PRESET", "default"},   // vk_dlss.c
    // Vulkan device and memory (vk_device.c, vk_caps.c, vk_memory.c)
    {"PLUCKOMP_VK_VALIDATION", "0"}, {"PLUCKOMP_VK_SUBGROUP_PIN", "1"}, {"PLUCKOMP_MEMORY", "auto"},
    {"PLUCKOMP_VMA_BLOCK_MIB", "64"}, {"PLUCKOMP_TEX_BLOCK_MIB", "64"}, {"PLUCKOMP_FIX_ZERO", "1"},
    {"PLUCKOMP_WB_EXACT", "1"}, {"PLUCKOMP_WB_MERGE", "1"},
    {"PLUCKOMP_WB_FENCE_LIMIT", "65536"}, {"PLUCKOMP_MEMX", "1"},
    // Textures (vk_texture.c, vk_astc.c)
    {"PLUCKOMP_ASTC", "auto"}, {"PLUCKOMP_TEX_ALIAS", "1"}, {"PLUCKOMP_TEX_MEMO", "1"}, {"PLUCKOMP_ANISO", "game"},
    {"PLUCKOMP_SHADOW_SCALE", "1"},
    // Replay (vk_exec*.c, vk_sync.c, vk_backend.c)
    {"PLUCKOMP_REPLAY_ASYNC", "0"}, {"PLUCKOMP_REPLAY_STATE_CHECK", "0"}, {"PLUCKOMP_REPLAY_CHUNKS", "0"},
    {"PLUCKOMP_REPLAY_CHUNK_DRAWS", "128"}, {"PLUCKOMP_REPLAY_SKEW_US", "0"}, {"PLUCKOMP_REPLAY_WORKERS", "0"},
    {"PLUCKOMP_SPLIT_DRAWS", "64"}, {"PLUCKOMP_SPLIT_US", "1000"}, {"PLUCKOMP_ADDR_REPORT", "0"},
    {"PLUCKOMP_BARRIER_MERGE", "0"}, {"PLUCKOMP_FIX_C0", "1"}, {"PLUCKOMP_PUSH_SKIP", "1"}, {"PLUCKOMP_VB_USED", "1"},
    {"PLUCKOMP_BIND_INC", "0"}, {"PLUCKOMP_BIND_SKIP", "1"}, {"PLUCKOMP_SHADER_MEMO", "1"},
    // Pipelines (vk_pipeline.c)
    {"PLUCKOMP_DESC_TEMPLATE", "1"}, {"PLUCKOMP_PIPE_MEMO", "1"}, {"PLUCKOMP_PIPE_PREBUILD", "1"},
    {"PLUCKOMP_PIPE_SKIP", "fullscreen"}, {"PLUCKOMP_PIPE_WAIT", "default"},
};

// ---- Steam Deck
#ifdef __linux__
// On a Steam Deck these replace the defaults above; the environment and settings.ini still win (cfg_value). The
// Deck's screen is 1280x800: borderless covers it (in Game Mode gamescope shows the window over the whole screen, in
// Desktop Mode the window covers the monitor), and the present letterboxes the 16:9 picture into it
// (gfx_present.c gfx_fit_rect). Handheld console mode has the game render at the console's handheld 1280x720, the size
// the 16:9 picture is shown at on that screen (gfx_res.c out_scale_of), where docked renders for 1080 and is scaled down.
static const struct { const char *name, *def; } deck_defaults[] = {
    {"PLUCKOMP_WINDOW_SIZE", "1280x800"},
    {"PLUCKOMP_FULLSCREEN", "1"},   // borderless while PLUCKOMP_WINDOW_MODE is unset (gfx_present.c gfx_cfg_window_mode)
    {"PLUCKOMP_OPERATION_MODE", "handheld"},
};

// 1 on a Steam Deck: SteamDeck=1 in the environment (Steam sets it on the Deck; set it by hand to test the defaults
// on another machine), or the DMI board name of the LCD (Jupiter) or OLED (Galileo) Deck. SteamDeck=0 says no
// whatever the board. Read once; a race between two first readers gives both the same answer.
static int steam_deck(const char **why) {
    static volatile int deck = -1;
    static const char *reason = "";
    if (deck < 0) {
        const char *e = getenv("SteamDeck");
        int d = 0;
        if (e && *e) {
            d = !strcmp(e, "1");
            reason = d ? "SteamDeck=1" : "";
        } else {
            char board[64] = "";
            FILE *f = fopen("/sys/class/dmi/id/board_name", "r");
            if (f) {
                if (!fgets(board, sizeof board, f)) board[0] = 0;
                fclose(f);
            }
            board[strcspn(board, "\r\n")] = 0;
            if (!strcmp(board, "Jupiter")) d = 1, reason = "board Jupiter";
            if (!strcmp(board, "Galileo")) d = 1, reason = "board Galileo";
        }
        deck = d;
    }
    if (why) *why = reason;
    return deck;
}
#endif

// ---- settings.ini
#define FILE_MAX 128   // the settings and up to 40 bindings (input.c)
static struct { char name[64]; const char *volatile value; } file_vals[FILE_MAX];   // value "" = removed
static volatile int32_t file_n;
static PlatMutex file_lock = PLAT_MUTEX_INIT;   // cfg_set and cfg_load; readers go without it
// Frozen after cfg_load, before the window or renderer starts. Later resizes must use the same console
// mode and aspect as the running game even if the player saved different settings for the next run.
static struct { const char *name, *value; } startup[] = {
    {"PLUCKOMP_OPERATION_MODE"}, {"PLUCKOMP_GAME_ASPECT"}, {"PLUCKOMP_LANG"}, {"PLUCKOMP_ANISO"},
    {"PLUCKOMP_OUTPUT_DEVICE"},
};
static int load_failed;
static char file_path[PLAT_PATH_MAX], profile_dir[PLAT_PATH_MAX];

static const char *file_get(const char *name) {
    int n = __atomic_load_n(&file_n, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (!strcmp(file_vals[i].name, name)) {
            const char *v = __atomic_load_n(&file_vals[i].value, __ATOMIC_ACQUIRE);
            return v && *v ? v : NULL;
        }
    return NULL;
}

// Under file_lock. 0 when the table is full.
static int file_put(const char *name, char *copy) {
    if (!copy) return 0;
    int n = file_n;
    for (int i = 0; i < n; i++)
        if (!strcmp(file_vals[i].name, name)) {
            __atomic_store_n(&file_vals[i].value, copy, __ATOMIC_RELEASE);   // the old string stays valid for readers
            return 1;
        }
    if (n == FILE_MAX) {
        free(copy);
        return 0;
    }
    snprintf(file_vals[n].name, sizeof file_vals[n].name, "%s", name);
    __atomic_store_n(&file_vals[n].value, copy, __ATOMIC_RELEASE);
    __atomic_store_n(&file_n, n + 1, __ATOMIC_RELEASE);
    return 1;
}

int cfg_from_env(const char *name) {
    const char *v = getenv(name);
    return v && *v;
}

void cfg_load(const char *profile) {
    plat_mutex_lock(&file_lock);
    int n = snprintf(file_path, sizeof file_path, "%s/settings.ini", profile);
    if (n < 0 || (size_t)n >= sizeof file_path) {
        file_path[0] = 0;
        plat_mutex_unlock(&file_lock);
        return;
    }
    snprintf(profile_dir, sizeof profile_dir, "%s", profile);
    uint64_t size = 0;
    char *text = (char *)plat_file_read(file_path, &size);
    load_failed = !text && plat_file_exists(file_path) && plat_file_size(file_path) != 0;
    for (char *line = text, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *hash = strchr(line, '#'), *eq = strchr(line, '='), name[64];
        if (hash) *hash = 0;
        if (!eq || (hash && eq > hash)) continue;
        if (!full_name(line, (size_t)(eq - line), name, sizeof name)) {
            rt_log("cfg: %s: '%s' is not a setting name; line ignored", file_path, line);
            continue;
        }
        char *v = eq + 1, *e;
        while (isspace((unsigned char)*v)) v++;
        for (e = v + strlen(v); e > v && isspace((unsigned char)e[-1]); e--) {}
        *e = 0;
        if (!file_put(name, strdup(v))) { load_failed = 1; break; }
        rt_log("cfg: %s=%s (settings.ini%s)", name, v, cfg_from_env(name) ? "; the environment's value wins" : "");
    }
    free(text);
    for (size_t i = 0; i < sizeof startup / sizeof *startup; i++)
        startup[i].value = cfg_value(startup[i].name);
    plat_mutex_unlock(&file_lock);
}

// Preserve comments and unknown settings. Replace all occurrences of edited keys so an older duplicate
// cannot become active when a binding is reset. Reserve all storage before committing the file.
int cfg_save(const CfgEdit *edits, int count) {
    if (!count) return 1;
    if (count < 0 || count > FILE_MAX) return 0;
    char *copies[FILE_MAX] = {0}, *out = NULL, *old = NULL;
    int ok = 0;
    plat_mutex_lock(&file_lock);
    if (load_failed || !*file_path) goto done;
    uint64_t size = 0;
    old = (char *)plat_file_read(file_path, &size);
    if (old && memchr(old, 0, size)) goto done;
    if (!old && plat_file_exists(file_path) && plat_file_size(file_path) != 0) goto done;
    int slots = file_n;
    for (int i = 0; i < count; i++) {
        const char *key = edits[i].name, *v = edits[i].value;
        char name[64];
        if (!full_name(key, strlen(key), name, sizeof name) || strcmp(key, name) ||
            !strcmp(key, "PLUCKOMP_DEBUG_MENU") || strpbrk(v, "#\r\n")) goto done;
        for (int j = 0; j < i; j++) if (!strcmp(edits[j].name, key)) goto done;
        int j = 0;
        while (j < file_n && strcmp(file_vals[j].name, key)) j++;
        if (j == file_n && ++slots > FILE_MAX) goto done;
        copies[i] = strdup(v);
        if (!copies[i]) goto done;
    }
    size_t len;
    out = ini_edit(old, (size_t)size, edits, count, &len);
    if (!out) goto done;
    plat_file_mkdir_p(profile_dir);
    ok = plat_file_write_atomic(file_path, out, len);
    if (ok)
        for (int i = 0; i < count; i++) file_put(edits[i].name, copies[i]);
done:
    if (!ok) {
        for (int i = 0; i < count; i++) free(copies[i]);
        rt_log("cfg: cannot save changes to %s", file_path);
    }
    free(old);
    free(out);
    plat_mutex_unlock(&file_lock);
    return ok;
}

int cfg_set(const char *name, const char *value) {
    char full[64];
    if (!full_name(name, strlen(name), full, sizeof full)) return 0;
    return cfg_save(&(CfgEdit){full, value ? value : ""}, 1);
}

const char *cfg_get(const char *name) {
    const char *v = getenv(name);
    if (v && *v) return v;
    return file_get(name);
}

const char *cfg_file_get(const char *name) { return file_get(name); }

const char *cfg_value(const char *name) {
    const char *v = cfg_get(name);
    return v ? v : cfg_default(name);
}

const char *cfg_start_value(const char *name) {
    for (size_t i = 0; i < sizeof startup / sizeof *startup; i++)
        if (!strcmp(name, startup[i].name) && startup[i].value) return startup[i].value;
    return cfg_value(name);
}

const char *cfg_default(const char *name) {
#ifdef __linux__
    if (steam_deck(NULL))
        for (unsigned i = 0; i < sizeof deck_defaults / sizeof *deck_defaults; i++)
            if (!strcmp(deck_defaults[i].name, name)) return deck_defaults[i].def;
#endif
    for (unsigned i = 0; i < sizeof defaults / sizeof *defaults; i++)
        if (!strcmp(defaults[i].name, name)) return defaults[i].def;
    return "";
}

int cfg_bool(const char *name) { return strcmp(cfg_value(name), "0") != 0 && *cfg_value(name); }
int cfg_int(const char *name) { return atoi(cfg_value(name)); }

int rt_knob(const char *name, const char *def) {
    char key[64];
    snprintf(key, sizeof key, "PLUCKOMP_%s", name);
    const char *e = cfg_get(key);
    if (!e) e = def;
    return strcmp(e, "0") != 0;
}

#ifndef _WIN32
extern char **environ;   // Windows: stdlib.h declares it
#endif

void cfg_init(void) {
    for (char **e = environ; e && *e; e++)
        if (!strncmp(*e, "PLUCKOMP_", 9)) rt_log("cfg: %s", *e);
#ifdef __linux__
    const char *why;
    if (steam_deck(&why))
        rt_log("cfg: Steam Deck (%s): defaults window size %s, window mode borderless, console mode %s", why,
               deck_defaults[0].def, deck_defaults[2].def);
#endif
}
