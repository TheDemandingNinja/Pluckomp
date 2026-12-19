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
#include "settings_ini.h"

// The launcher's Reset game settings (installer/src/main.c reset_game_settings) and Save display use these.
static void test_ini_reset(void) {
    char text[] = "\xef\xbb\xbf# my notes\nvolume = 80\n\nPLUCKOMP_KEY_A = V # jump\nnot a setting\nmusic_volume=10";
    int removed = 0;
    size_t len = 0;
    char *out = ini_reset(text, strlen(text), &removed, &len);
    assert(out && removed == 3 && len == strlen(out));
    assert(!strcmp(out, "\xef\xbb\xbf# my notes\n\n# jump\nnot a setting\n"));
    char *again = ini_reset(out, len, &removed, &len);
    assert(again && !removed && !strcmp(again, out));
    free(again);
    free(out);
    CfgEdit safe = {"PLUCKOMP_WINDOW_MODE", "windowed"};
    char text2[] = "window_mode = fullscreen\n# kept\n";
    out = ini_edit(text2, strlen(text2), &safe, 1, &len);
    assert(out && !strcmp(out, "# kept\nwindow_mode = windowed\n"));
    free(out);
}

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
    test_ini_reset();
    if (cfg_file_get("PLUCKOMP_LANG") && !strcmp(cfg_value("PLUCKOMP_LANG"), "es")) {
        // The page follows the game's language: every row has Spanish help, and its label fits beside its value.
        assert(menu_spanish());
        for (int t = 0; t < settings_tab_count(); t++)
            for (int i = 0; i < settings_tabs[t].n; i++) {
                const Row *r = &settings_tabs[t].rows[i];
                assert(ui_text_w(menu_label(r->label ? r->label : "")) < VALUE_X - MARGIN - 8);
                if (r->choices) assert(menu_help(r->key, NULL));
                if (r->choices) assert(wrap_lines(menu_help(r->key, NULL), PAGE_W - 2 * MARGIN - 8) <= DESC_LINES);
            }
        return 0;
    }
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
    // The PC Settings page, as the game's button opens it. Audio: master 95, music 95, voices 90, effects 85.
    set_open(1, SCREEN_SETTINGS);
    assert(ld(&g_tab) == TAB_DISPLAY && ld(&g_row) == 0);
    switch_tab(1);
    switch_tab(1);
    assert(ld(&g_tab) == TAB_AUDIO && !strcmp(settings_tabs[TAB_AUDIO].rows[0].key, "PLUCKOMP_VOLUME"));
    change(-1, 0);
    for (int i = 2; i <= 4; ++i) {
        set_row(i);
        for (int step = 1; step < i; ++step) change(-1, 0);
    }
    // The keys the page reads: the game's A, B and L as bound, and Enter besides
    SDL_Event press = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_Q}};
    assert(input_of(&press) == IN_PREV);
    press.key.scancode = SDL_SCANCODE_BACKSPACE;
    assert(input_of(&press) == IN_BACK);
    press.key.scancode = SDL_SCANCODE_KP_ENTER;
    assert(input_of(&press) == IN_OK);
    // Display: a frame limit typed into settings.ini shows as Custom and steps to the presets either side
    switch_tab(-1);
    switch_tab(-1);
    assert(ld(&g_tab) == TAB_DISPLAY);
    const Row *limit = &settings_tabs[TAB_DISPLAY].rows[4];
    assert(!strcmp(limit->key, "PLUCKOMP_FPS_LIMIT"));
    assert(cfg_set("fps_limit", "117"));
    char buf[64];
    assert(!strcmp(settings_row_text(limit, settings_shown_index(TAB_DISPLAY, 4), buf, sizeof buf), "Custom (117 FPS)"));
    set_row(4);
    change(1, 0);
    assert(!strcmp(settings_shown_value("PLUCKOMP_FPS_LIMIT"), "120"));
    settings_discard();
    change(-1, 0);
    assert(!strcmp(settings_shown_value("PLUCKOMP_FPS_LIMIT"), "90"));
    settings_discard();
    gfx_window_set_refresh(165);
    assert(cfg_set("fps_limit", "60"));
    assert(strstr(settings_row_text(limit, limit->n - 2, buf, sizeof buf), "165 FPS"));
    gfx_window_set_refresh(360);
    assert(frame_display_limit() == 240);
    // Window mode borderless leaves the size without effect; a mode that cannot be set fails and keeps the changes
    set_row(0);
    change(1, 0);
    assert(settings_row_unused(&settings_tabs[TAB_DISPLAY].rows[1]));
    set_row(1);
    change(-1, 0);
    pick();   // on the Window size row: steps it
    set_row(settings_tabs[TAB_DISPLAY].n);
    pick();   // Apply
    assert(ld(&settings_save_failed) == 2 && settings_any_pending() && !cfg_file_get("PLUCKOMP_WINDOW_SIZE"));
    assert(ld(&g_prompt) == PROMPT_FAILED);
    act(IN_OK);
    assert(ld(&g_prompt) == PROMPT_NONE && settings_any_pending());
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    g_window_tid = plat_thread_id();
    g_win = SDL_CreateWindow("Settings test", 640, 360, SDL_WINDOW_HIDDEN);
    assert(g_win);
    // The display prompt: it reverts when it times out, and Enter keeps the new size
    apply();
    assert(menu_previewing() && gfx_cfg_window_mode() == WINDOW_MODE_WINDOWED);
    __atomic_store_n(&settings_preview_until, 1, __ATOMIC_RELEASE);
    menu_check_display();
    assert(!menu_previewing() && gfx_cfg_window_mode() == WINDOW_MODE_WINDOWED && settings_any_pending());
    reset_tab();
    assert(!settings_row_unused(&settings_tabs[TAB_DISPLAY].rows[1]));
    set_row(1);
    change(-1, 0);
    apply();
    assert(menu_previewing() && !cfg_file_get("PLUCKOMP_WINDOW_SIZE"));
    SDL_Event confirm = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_RETURN}};
    assert(menu_sdl_event(&confirm));
    assert(!menu_previewing() && !settings_any_pending() && !strcmp(cfg_value("PLUCKOMP_WINDOW_SIZE"), "1600x900"));
    int sw, sh;
    assert(SDL_GetWindowSizeInPixels(g_win, &sw, &sh));
    assert(panel_scale(SCREEN_SETTINGS, sw, sh) > 0 && panel_scale(SCREEN_QUIT, sw, sh) > 0);
    // The page takes no mouse: the wheel neither scrolls nor changes a value
    switch_tab(1);
    switch_tab(1);
    switch_tab(1);
    assert(ld(&g_tab) == TAB_CONTROLS);
    SDL_Event wheel = {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = SDL_GetWindowID(g_win),
                                  .mouse_x = sw / 2.f, .mouse_y = sh / 2.f, .y = -1}};
    assert(menu_sdl_event(&wheel) && ld(&g_scroll) == 0 && !settings_any_pending());
    SDL_DestroyWindow(g_win);
    g_win = NULL;
    // Leaving with changes asks; Discard drops them and closes the page
    set_row(4);
    change(1, 0);
    back();
    assert(ld(&g_open) && ld(&g_prompt) == PROMPT_LEAVE);
    act(IN_BACK);
    assert(ld(&g_open) && ld(&g_prompt) == PROMPT_NONE && settings_any_pending());
    back();
    act(IN_RIGHT);
    act(IN_OK);
    assert(!ld(&g_open) && !settings_any_pending());
    // F1 opens the quit panel, which the page's button request waits behind
    SDL_Event f1 = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_F1}};
    assert(menu_sdl_event(&f1) && ld(&g_open) && ld(&g_screen) == SCREEN_QUIT);
    assert(menu_sdl_event(&f1) && !ld(&g_open));
    // The changes the second run checks: game aspect 21:9, anisotropic 2x, the audio levels, right dead zone 15, A on
    // the V key; and Mute in background and Invert right stick Y, which the focus and stick checks below need
    set_open(1, SCREEN_SETTINGS);
    set_row(2);
    change(1, 0);
    switch_tab(1);
    set_row(4);
    change(1, 0);
    switch_tab(1);
    change(-1, 0);
    for (int i = 2; i <= 4; ++i) {
        set_row(i);
        for (int step = 1; step < i; ++step) change(-1, 0);
    }
    set_row(6);
    assert(!strcmp(settings_tabs[TAB_AUDIO].rows[6].key, "PLUCKOMP_BACKGROUND_MUTE"));
    change(1, 0);
    switch_tab(1);
    set_row(4);
    change(1, 0);
    set_row(6);
    assert(!strcmp(settings_tabs[TAB_CONTROLS].rows[6].key, "PLUCKOMP_INVERT_RIGHT_Y"));
    pick();
    set_row(MAP_ROW);
    pick();
    assert(ld(&g_tab) == TAB_MAP);
    assert(plat_setenv("PLUCKOMP_KEY_B", "V"));
    bind_capture(0, BIND_KEY, SDL_SCANCODE_V);
    assert(ld(&settings_locked_binding) && settings_shown_bind(0, BIND_KEY) == input_bind_default(0, BIND_KEY));
    assert(plat_setenv("PLUCKOMP_KEY_B", NULL));
    bind_capture(0, BIND_KEY, SDL_SCANCODE_V);
    back();
    assert(ld(&g_tab) == TAB_CONTROLS && ld(&g_row) == MAP_ROW && ld(&g_prompt) == PROMPT_NONE);
    // Nine values and two bindings: V leaves R STICK CLICK, whose default it was
    assert(settings_pending_count() == 11);
    // A save that fails keeps every change staged, bindings included, and the page open; the next Apply from the
    // leave prompt saves them and closes it
    assert(plat_file_set_readonly(path, 1));
    back();
    act(IN_OK);
    assert(ld(&g_open) && ld(&g_prompt) == PROMPT_FAILED);
    assert(settings_any_pending() && ld(&settings_save_failed) && !settings_any_restart_due());
    assert(cfg_int("PLUCKOMP_VOLUME") == 100 && SDL_GetAudioDeviceGain(g_device) == 1);
    assert(input_bind_get(0, BIND_KEY) == input_bind_default(0, BIND_KEY));
    assert(plat_file_set_readonly(path, 0));
    act(IN_OK);
    back();
    assert(ld(&g_prompt) == PROMPT_LEAVE && ld(&g_prompt_sel) == LEAVE_APPLY);
    act(IN_OK);
    assert(!ld(&g_open) && !settings_any_pending() && !ld(&settings_save_failed) && settings_any_restart_due());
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
    set_open(1, SCREEN_SETTINGS);
    set_tab(TAB_CONTROLS);
    reset_tab();
    assert(settings_any_pending());
    back();
    act(IN_RIGHT);
    act(IN_OK);
    assert(!ld(&g_open) && !settings_any_pending() && cfg_int("PLUCKOMP_RIGHT_DEADZONE") == 15);
    for (int t = 0; t < settings_tab_count(); t++)
        for (int i = 0; i < settings_tabs[t].n; i++) {
            const Row *r = &settings_tabs[t].rows[i];
            if (r->choices) assert(ui_text_w(r->label) < VALUE_X - MARGIN - 8);
            if (r->desc && wrap_lines(r->desc, PAGE_W - 2 * MARGIN - 8) > DESC_LINES)
                fprintf(stderr, "help of %s takes %d lines\n", r->label ? r->label : r->key, wrap_lines(r->desc, PAGE_W - 2 * MARGIN - 8));
            assert(!r->desc || wrap_lines(r->desc, PAGE_W - 2 * MARGIN - 8) <= DESC_LINES);
            for (int k = 0; k < r->n; k++) assert(ui_text_w(r->choices[k].name) < VALUE_W - 20);
        }
    // The model without the screen: stage a value that turns another row off, commit it, stage the tab's defaults,
    // and drop them.
    const Row *sharpness = &settings_tabs[TAB_GRAPHICS].rows[1];
    assert(!strcmp(sharpness->key, "PLUCKOMP_FSR_SHARPNESS") &&
           !strcmp(settings_tabs[TAB_GRAPHICS].rows[0].key, "PLUCKOMP_UPSCALER"));
    for (int i = 0; i < 8 && strcmp(settings_shown_value("PLUCKOMP_UPSCALER"), "game"); i++)
        settings_step(TAB_GRAPHICS, 0, 1, 1);
    assert(settings_any_pending() && settings_row_unused(sharpness) && strcmp(cfg_value("PLUCKOMP_UPSCALER"), "game"));
    assert(settings_commit() && !settings_any_pending() && !strcmp(cfg_value("PLUCKOMP_UPSCALER"), "game"));
    settings_reset_tab(TAB_GRAPHICS);
    assert(settings_any_pending() && !settings_row_unused(sharpness));
    settings_discard();
    assert(!settings_any_pending() && settings_row_unused(sharpness));
    return 0;
}
