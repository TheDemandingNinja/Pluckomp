// The settings' defaults (cfg.h cfg_default), shared by runtime/cfg.c and the launcher's Settings page
// (installer/src/prefs.c), so both show the same value for a setting settings.ini leaves out. Defaults from TotK Recomp
// runtime/cfg.c's metas table @ afae80c (MIT).
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name, *def; } cfg_defaults[] = {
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
    {"PLUCKOMP_STICK_SENSITIVITY", "100"},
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
    {"PLUCKOMP_FPS_OVERLAY", "0"},       // fps_overlay.c: the frame rate in the window's top left corner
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
static const struct { const char *name, *def; } cfg_deck_defaults[] = {
    {"PLUCKOMP_WINDOW_SIZE", "1280x800"},
    {"PLUCKOMP_FULLSCREEN", "1"},   // borderless while PLUCKOMP_WINDOW_MODE is unset (gfx_present.c gfx_cfg_window_mode)
    {"PLUCKOMP_OPERATION_MODE", "handheld"},
};

// 1 on a Steam Deck: SteamDeck=1 in the environment (Steam sets it on the Deck; set it by hand to test the defaults
// on another machine), or the DMI board name of the LCD (Jupiter) or OLED (Galileo) Deck. SteamDeck=0 says no
// whatever the board. Read once; a race between two first readers gives both the same answer.
static int cfg_steam_deck(const char **why) {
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

// The default of a setting: on a Steam Deck its Deck default first (Linux only), else the table's; "" for a key
// without a row.
static inline const char *cfg_default_of(const char *name) {
#ifdef __linux__
    if (cfg_steam_deck(NULL))
        for (unsigned i = 0; i < sizeof cfg_deck_defaults / sizeof *cfg_deck_defaults; i++)
            if (!strcmp(cfg_deck_defaults[i].name, name)) return cfg_deck_defaults[i].def;
#endif
    for (unsigned i = 0; i < sizeof cfg_defaults / sizeof *cfg_defaults; i++)
        if (!strcmp(cfg_defaults[i].name, name)) return cfg_defaults[i].def;
    return "";
}
