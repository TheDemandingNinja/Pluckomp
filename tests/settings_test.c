// Run with tests/settings_test.py. Exercise the menu, the settings model and the device hooks without opening a game
// window.
#include <assert.h>
#include "ov.h"
#define main game_main
#include "main.c"
#undef main
#define pad_held menu_pad_held
#include "menu.c"
#undef pad_held
#include "input.c"
#include "audio_sdl.c"
#include "gfx_window_sdl.c"

// Sound -> actor -> output bus -> category. Use the same byte offsets as the lifted Wwise call.
static void test_wwise(void) {
    uint64_t ctx[50] = {0}, sound[20] = {0}, actor[20] = {0}, bus[20] = {0}, parent[20] = {0};
    ctx[0x168 / 8] = (uintptr_t)sound;
    sound[0x90 / 8] = (uintptr_t)actor;
    actor[0x98 / 8] = (uintptr_t)bus;
    bus[0x98 / 8] = (uintptr_t)parent;
    const uint32_t half = 0x3f000000;
    assert(rt_wwise_gain(0, half) == half);   // neutral settings skip the entire walk
    assert(cfg_set("music_volume", "25") && cfg_set("voice_volume", "50") && cfg_set("effects_volume", "0"));
    audio_apply_volume();
    assert(rt_wwise_gain((uintptr_t)ctx, half) == 0);
    parent[2] = 3991942870u;
    assert(rt_wwise_gain((uintptr_t)ctx, half) == 0x3e000000);
    parent[2] = 3070427600u;
    assert(rt_wwise_gain((uintptr_t)ctx, half) == 0x3e800000);
    assert(cfg_set("voice_volume", "0"));
    audio_apply_volume();
    assert(rt_wwise_gain((uintptr_t)ctx, half) == 0);
    assert(cfg_set("music_volume", "100") && cfg_set("voice_volume", "100") && cfg_set("effects_volume", "100"));
    audio_apply_volume();
    assert(rt_wwise_gain((uintptr_t)ctx, half) == half);
}

static void test_motion(void) {
    InputState in;
    assert(cfg_set("mouse_camera", "1"));
    input_apply_camera();
    memset(&motion, 0, sizeof motion);
    motion.dx = 15;
    motion.dy = -30;
    uint64_t now = plat_now_ns();
    camera_frame(now);
    input_poll(&in);
    assert(in.rx > 14000 && in.ry < -28000);
    input_frame(2);
    input_poll(&in);
    assert(!in.rx && !in.ry);
    pad_axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] = 20000;
    input_poll(&in);
    assert(in.buttons & NPAD_ZL);
    input_release(0);
    input_poll(&in);
    assert(!in.rx && !in.ry);
    assert(cfg_set("mouse_camera", NULL));
    input_apply_camera();
}

static void test_devices(void) {
    assert(SDL_InitSubSystem(SDL_INIT_GAMEPAD));
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    int n = 0;
    SDL_free(SDL_GetGamepads(&n));
    SDL_JoystickID a = SDL_AttachVirtualJoystick(&desc), b = SDL_AttachVirtualJoystick(&desc);
    assert(a && b);
    char slot[16];
    snprintf(slot, sizeof slot, "%d", n + 2);
    assert(cfg_set("controller", slot));
    input_select_controller();
    assert(pad_id == b);
    SDL_Event event = {.gaxis = {.type = SDL_EVENT_GAMEPAD_AXIS_MOTION, .which = a}};
    assert(!input_selected_event(&event));
    snprintf(slot, sizeof slot, "%d", n + 1);
    assert(cfg_set("controller", slot));
    input_select_controller();
    assert(pad_id == a && input_selected_event(&event));
    pad_close(pad_id);
    assert(SDL_DetachVirtualJoystick(a) && SDL_DetachVirtualJoystick(b));
    assert(cfg_set("controller", NULL));
}

static volatile int32_t returning;
static int SDLCALL regain_focus(void *unused) {
    (void)unused;
    SDL_Delay(60);
    plat_xchg32(&returning, 1);
    gfx_window_focus_changed(1);
    return 0;
}

int main(int argc, char **argv) {
    mem_init();
    assert(argc == 2);
    cfg_load(argv[1]);
    input_apply_bindings();
    input_apply_sticks();
    assert(!cfg_set("debug_menu", "1"));
    if (cfg_file_get("PLUCKOMP_LANG")) {
        assert(!ov_handheld() && !strcmp(ov_language(), "en-US"));
        assert(cfg_set("lang", "fr"));
        return 0;
    }
    if (cfg_file_get("PLUCKOMP_VOLUME")) {
        assert(cfg_int("PLUCKOMP_VOLUME") == 95);
        assert(cfg_int("PLUCKOMP_MUSIC_VOLUME") == 95);
        assert(cfg_int("PLUCKOMP_VOICE_VOLUME") == 90);
        assert(cfg_int("PLUCKOMP_EFFECTS_VOLUME") == 85);
        assert(cfg_int("PLUCKOMP_RIGHT_DEADZONE") == 15);
        assert(input_bind_get(0, BIND_KEY) == bind_pack1(SDL_SCANCODE_V));
        assert(gfx_game_aspect() > 2.3);
        assert(!settings_any_restart_due());
        return 0;
    }
    // First use creates the profile. A failed Apply keeps every change staged, including bindings.
    assert(cfg_set("fps_overlay", "1"));
    test_wwise();
    test_motion();
    test_devices();
    assert(cfg_set("scene_scale", "75"));
    gfx_res_apply();
    assert(gfx_res_scene_scale() == 0.75f);
    char path[PLAT_PATH_MAX];
    snprintf(path, sizeof path, "%s/settings.ini", argv[1]);
    FILE *fp = fopen(path, "ab");
    assert(fp);
    fputs("# preserved\nunknown = data\ndebug_menu = 0\nFPS_LIMIT=90 # keep this note\n", fp);
    for (int i = 0; i < 1500; i++) fputs("# preserve long profiles\n", fp);
    fputs("PLUCKOMP_FPS_LIMIT = 120", fp);
    assert(!fclose(fp));
    AudioDev *dev = audio_dev_open(2);
    assert(dev && SDL_GetAudioDeviceGain(g_device) == 1);
    AudioDev *movie = stream_new(SDL_AUDIO_F32, 2, 32000);
    assert(movie);
    audio_dev_gain(dev, 0.5f);
    assert(cfg_set("game_volume", "50") && cfg_set("movie_volume", "0"));
    audio_apply_volume();
    assert(SDL_GetAudioStreamGain(dev->stream) == 0.25f && SDL_GetAudioStreamGain(movie->stream) == 0);
    assert(cfg_set("game_volume", "100") && cfg_set("movie_volume", "75"));
    audio_apply_volume();
    assert(SDL_GetAudioStreamGain(dev->stream) == 0.5f && SDL_GetAudioStreamGain(movie->stream) == 0.75f);
    audio_dev_close(movie);
    set_open(1);
    move(1);
    pick();
    for (int i = 3; i <= 5; ++i) {
        set_row(i);
        for (int step = 2; step < i; ++step) change(-1, 0);
    }
    switch_tab(1);
    set_row(4);
    key(SDL_SCANCODE_1);
    key(SDL_SCANCODE_1);
    key(SDL_SCANCODE_7);
    assert(!strcmp(settings_shown_value("PLUCKOMP_FPS_LIMIT"), "117"));
    set_row(0);
    gfx_window_set_refresh(165);
    assert(cfg_set("fps_limit", "60"));
    const Row *limit = &settings_tabs[TAB_DISPLAY].rows[4];
    char buf[64];
    assert(strstr(settings_row_text(limit, limit->n - 2, buf, sizeof buf), "165 FPS"));
    gfx_window_set_refresh(360);
    assert(frame_display_limit() == 240);
    change(1, 0);
    assert(settings_row_unused(&settings_tabs[TAB_DISPLAY].rows[3]));
    set_row(3);
    change(-1, 0);
    settings_apply();
    assert(ld(&settings_save_failed) == 2 && settings_any_pending() && !cfg_file_get("PLUCKOMP_WINDOW_SIZE"));
    change(1, 0);
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    g_window_tid = plat_thread_id();
    g_win = SDL_CreateWindow("Settings test", 640, 360, SDL_WINDOW_HIDDEN);
    assert(g_win);
    settings_apply();
    assert(menu_previewing() && gfx_cfg_window_mode() == WINDOW_MODE_WINDOWED);
    __atomic_store_n(&settings_preview_until, 1, __ATOMIC_RELEASE);
    menu_check_display();
    assert(!menu_previewing() && gfx_cfg_window_mode() == WINDOW_MODE_WINDOWED && settings_any_pending());
    reset_tab();
    assert(!settings_row_unused(&settings_tabs[TAB_DISPLAY].rows[3]));
    set_row(3);
    change(-1, 0);
    settings_apply();
    assert(menu_previewing() && !cfg_file_get("PLUCKOMP_WINDOW_SIZE"));
    SDL_Event confirm = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_RETURN}};
    assert(menu_sdl_event(&confirm));
    assert(!menu_previewing() && !settings_any_pending() && !strcmp(cfg_value("PLUCKOMP_WINDOW_SIZE"), "1600x900"));
    int sw, sh;
    assert(SDL_GetWindowSizeInPixels(g_win, &sw, &sh));
    int scale = panel_scale(SCREEN_SETTINGS, sw, sh);
    assert(scale > 0);
    st(&g_tab, TAB_CONTROLS);
    set_row(0);
    SDL_Event wheel = {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = SDL_GetWindowID(g_win),
                                  .mouse_x = sw / 2.f, .mouse_y = (sh - SET_H * scale) / 2.f + (ROWS_Y + 4) * scale,
                                  .y = -1}};
    mouse(&wheel);
    assert(ld(&g_scroll) == 1 && !settings_any_pending());
    st(&g_tab, 1);
    set_row(0);
    SDL_DestroyWindow(g_win);
    g_win = NULL;
    set_row(1);
    change(1, 0);
    switch_tab(1);
    set_row(3);
    change(1, 0);
    switch_tab(1);
    change(-1, 0);
    move(1);
    pick();
    for (int i = 3; i <= 5; ++i) {
        set_row(i);
        for (int step = 2; step < i; ++step) change(-1, 0);
    }
    switch_tab(1);
    set_row(4);
    change(1, 0);
    set_row(6);
    pick();
    map_open();
    assert(plat_setenv("PLUCKOMP_KEY_B", "V"));
    bind_capture(0, BIND_KEY, SDL_SCANCODE_V);
    assert(ld(&settings_locked_binding) && settings_shown_bind(0, BIND_KEY) == input_bind_default(0, BIND_KEY));
    assert(plat_setenv("PLUCKOMP_KEY_B", NULL));
    bind_capture(0, BIND_KEY, SDL_SCANCODE_V);
    back();
    assert(ld(&g_tab) == TAB_CONTROLS && ld(&g_row) == MAP_ROW);
    assert(plat_file_set_readonly(path, 1));
    settings_apply();
    assert(settings_any_pending() && ld(&settings_save_failed) && !settings_any_restart_due());
    assert(cfg_int("PLUCKOMP_VOLUME") == 100 && SDL_GetAudioDeviceGain(g_device) == 1);
    assert(input_bind_get(0, BIND_KEY) == input_bind_default(0, BIND_KEY));
    assert(plat_file_set_readonly(path, 0));
    settings_apply();
    assert(!settings_any_pending() && !ld(&settings_save_failed) && settings_any_restart_due());
    assert(gfx_game_aspect() < 1.8 && !strcmp(cfg_value("PLUCKOMP_GAME_ASPECT"), "21:9"));
    assert(cfg_int("PLUCKOMP_FPS_LIMIT") == 30 && cfg_int("PLUCKOMP_ANISO") == 2);
    assert(source_levels == (95 | (90 << 8) | (85 << 16)));
    assert(SDL_GetAudioDeviceGain(g_device) == 0.95f);
    assert(cfg_set("background_input", "1") && cfg_set("assume_focus", "0"));
    input_apply_background();
    assert(!background);
    Cpu *cpu;
    kern_main_thread(&cpu);
    gfx_window_focus_changed(0);
    gfx_window_focus_changed(0);
    assert(SDL_GetAudioDeviceGain(g_device) == 0);
    SDL_Thread *window = SDL_CreateThread(regain_focus, "focus", NULL);
    assert(window);
    kern_checkpoint();
    assert(__atomic_load_n(&returning, __ATOMIC_ACQUIRE));
    SDL_WaitThread(window, NULL);
    assert(cfg_set("assume_focus", "1"));
    input_apply_background();
    assert(background);
    assert(SDL_GetAudioDeviceGain(g_device) == 0.95f);
    audio_dev_close(dev);
    InputState state;
    pad_axis[SDL_GAMEPAD_AXIS_RIGHTY] = pad_axis[SDL_GAMEPAD_AXIS_LEFTY] = 4000;
    input_poll(&state);
    assert(state.ly < 0 && state.ry == 0);
    pad_axis[SDL_GAMEPAD_AXIS_RIGHTY] = 32767;
    input_poll(&state);
    assert(state.ry == NPAD_STICK_MAX);
    reset_tab();
    assert(settings_any_pending());
    back();
    assert(!settings_any_pending() && cfg_int("PLUCKOMP_RIGHT_DEADZONE") == 15);
    assert(cfg_set("menu_lang", "es"));
    for (int t = 0; t < settings_tab_count(); t++)
        for (int i = 0; i < settings_tabs[t].n; i++) {
            const Row *r = &settings_tabs[t].rows[i];
            if (!r->choices) continue;
            assert(menu_help(r->key, NULL));
            assert(ui_text_w(menu_label(r->label)) < SET_W - VALUE_W - 2 * MARGIN);
        }
    // The model without the screen: stage a value that turns another row off, commit it, stage the tab's defaults,
    // and drop them.
    const Row *sharpness = &settings_tabs[2].rows[2];
    assert(!strcmp(sharpness->key, "PLUCKOMP_FSR_SHARPNESS") && !strcmp(settings_tabs[2].rows[1].key, "PLUCKOMP_UPSCALER"));
    for (int i = 0; i < 8 && strcmp(settings_shown_value("PLUCKOMP_UPSCALER"), "game"); i++) settings_step(2, 1, 1, 1);
    assert(settings_any_pending() && settings_row_unused(sharpness) && strcmp(cfg_value("PLUCKOMP_UPSCALER"), "game"));
    assert(settings_commit() && !settings_any_pending() && !strcmp(cfg_value("PLUCKOMP_UPSCALER"), "game"));
    settings_reset_tab(2);
    assert(settings_any_pending() && !settings_row_unused(sharpness));
    settings_discard();
    assert(!settings_any_pending() && settings_row_unused(sharpness));
    return 0;
}
