// Run with tests/settings_test.py. Exercise the settings model as the PC Settings page drives it, the F1 panel and the
// host page it opens, Map controls' capture and the device hooks without opening a game window.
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

// Left / right (wrap 0) or A (wrap 1) on a row, as the page sends them (settings_page.c list_input): a row with no
// effect takes none.
static void page_step(int tab, int row, int d, int wrap) {
    if (!settings_row_unused(&settings_tabs[tab].rows[row])) settings_step(tab, row, d, wrap);
}

// A mouse event at panel units (u, v) of the open screen, where the window shows it (menu.c to_panel)
static int click_at(int type, float u, float v, int button) {
    int pw, ph;
    assert(SDL_GetWindowSizeInPixels(g_win, &pw, &ph));
    int screen = ld(&g_screen), mw, mh;
    float s = panel_px(screen, pw, ph, &mw, &mh);
    float d = SDL_GetWindowPixelDensity(g_win);
    if (!(d > 0)) d = 1;
    float x = ((float)((pw - mw) / 2) + u * s) / d, y = ((float)((ph - mh) / 2) + v * s) / d;
    SDL_Event e = {.type = (Uint32)type};
    if (type == SDL_EVENT_MOUSE_MOTION) e.motion.windowID = SDL_GetWindowID(g_win), e.motion.x = x, e.motion.y = y;
    else e.button.windowID = SDL_GetWindowID(g_win), e.button.button = (Uint8)button, e.button.x = x, e.button.y = y;
    return menu_sdl_event(&e);
}
#define CLICK(u, v) assert(click_at(SDL_EVENT_MOUSE_BUTTON_DOWN, u, v, SDL_BUTTON_LEFT))
#define RCLICK(u, v) assert(click_at(SDL_EVENT_MOUSE_BUTTON_DOWN, u, v, SDL_BUTTON_RIGHT))

// The pointer goes with the gamepad and comes back with the mouse, not with a drifting stick or a still mouse.
static void test_pointer(void) {
    SDL_Event motion = {.motion = {.type = SDL_EVENT_MOUSE_MOTION}};
    SDL_Event axis = {.gaxis = {.type = SDL_EVENT_GAMEPAD_AXIS_MOTION, .value = 8000}};
    SDL_Event button = {.gbutton = {.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN}};
    SDL_Event wheel = {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL}};
    assert(SDL_CursorVisible());
    button.gbutton.which = pad_id + 1;   // a gamepad that is not the selected one
    handle(&button);
    assert(SDL_CursorVisible());
    button.gbutton.which = axis.gaxis.which = pad_id;
    handle(&axis);
    assert(SDL_CursorVisible());
    axis.gaxis.value = -32768;
    handle(&axis);
    assert(!SDL_CursorVisible());
    handle(&motion);
    assert(!SDL_CursorVisible());
    motion.motion.xrel = 1;
    handle(&motion);
    assert(SDL_CursorVisible());
    handle(&button);
    assert(!SDL_CursorVisible());
    handle(&wheel);
    assert(SDL_CursorVisible());
}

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
        // The page follows the game's language: every row with values has Spanish help, and every label its Spanish.
        assert(menu_spanish());
        for (int t = 0; t < TAB_MAX; t++)
            for (int i = 0; i < settings_tabs[t].n; i++) {
                const Row *r = &settings_tabs[t].rows[i];
                if (r->choices) assert(menu_help(r->key, NULL));
                if (r->label) assert(menu_label(r->label) != r->label || !strcmp(r->label, "VSync"));
            }
        char vb[64];
        assert(!strcmp(menu_value("On, now 75%", vb, sizeof vb), "Sí, ahora 75%"));
        assert(!strcmp(menu_value("Custom (117 FPS)", vb, sizeof vb), "Personalizado (117 FPS)"));
        assert(!strcmp(menu_value("Fullscreen (got Borderless)", vb, sizeof vb), "Pantalla completa (se obtuvo Sin bordes)"));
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
    // The PC Settings page's changes. Audio: master 95, music 95, voices 90, effects 85.
    page_step(TAB_AUDIO, 0, -1, 0);
    for (int i = 2; i <= 4; ++i)
        for (int step = 1; step < i; ++step) page_step(TAB_AUDIO, i, -1, 0);
    // The keys the quit panel reads: the game's A and B as bound, and Enter besides
    SDL_Event press = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_BACKSPACE}};
    assert(input_of(&press) == IN_BACK);
    press.key.scancode = SDL_SCANCODE_KP_ENTER;
    assert(input_of(&press) == IN_OK);
    // Display: a frame limit typed into settings.ini shows as Custom and steps to the presets either side
    const Row *limit = &settings_tabs[TAB_DISPLAY].rows[4];
    assert(!strcmp(limit->key, "PLUCKOMP_FPS_LIMIT"));
    assert(cfg_set("fps_limit", "117"));
    char buf[64];
    assert(!strcmp(settings_row_text(limit, settings_shown_index(TAB_DISPLAY, 4), buf, sizeof buf), "Custom (117 FPS)"));
    page_step(TAB_DISPLAY, 4, 1, 0);
    assert(!strcmp(settings_shown_value("PLUCKOMP_FPS_LIMIT"), "120"));
    settings_discard();
    page_step(TAB_DISPLAY, 4, -1, 0);
    assert(!strcmp(settings_shown_value("PLUCKOMP_FPS_LIMIT"), "90"));
    settings_discard();
    gfx_window_set_refresh(165);
    assert(cfg_set("fps_limit", "60"));
    assert(strstr(settings_row_text(limit, limit->n - 2, buf, sizeof buf), "165 FPS"));
    gfx_window_set_refresh(360);
    assert(frame_display_limit() == 240);
    // Window mode borderless leaves the size without effect; a mode that cannot be set fails and keeps the changes
    page_step(TAB_DISPLAY, 0, 1, 0);
    assert(settings_row_unused(&settings_tabs[TAB_DISPLAY].rows[1]));
    page_step(TAB_DISPLAY, 1, -1, 0);
    page_step(TAB_DISPLAY, 1, 1, 1);
    settings_apply();
    assert(ld(&settings_save_failed) == 2 && settings_any_pending() && !cfg_file_get("PLUCKOMP_WINDOW_SIZE"));
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    g_window_tid = plat_thread_id();
    g_win = SDL_CreateWindow("Settings test", 640, 360, SDL_WINDOW_HIDDEN);
    assert(g_win);
    test_pointer();
    // The display prompt: it reverts when it times out (menu_check_display), and its Keep keeps the new size
    settings_apply();
    assert(menu_previewing() && gfx_cfg_window_mode() == WINDOW_MODE_WINDOWED);
    __atomic_store_n(&settings_preview_until, 1, __ATOMIC_RELEASE);
    menu_check_display();
    assert(!menu_previewing() && gfx_cfg_window_mode() == WINDOW_MODE_WINDOWED && settings_any_pending());
    settings_reset_tab(TAB_DISPLAY);
    assert(!settings_row_unused(&settings_tabs[TAB_DISPLAY].rows[1]));
    page_step(TAB_DISPLAY, 1, -1, 0);
    settings_apply();
    assert(menu_previewing() && !cfg_file_get("PLUCKOMP_WINDOW_SIZE"));
    settings_preview_finish(1);
    assert(!menu_previewing() && !settings_any_pending() && !strcmp(cfg_value("PLUCKOMP_WINDOW_SIZE"), "1600x900"));
    int sw, sh;
    assert(SDL_GetWindowSizeInPixels(g_win, &sw, &sh));
    assert(panel_scale(SCREEN_QUIT, sw, sh) > 0 && panel_scale(SCREEN_SETTINGS, sw, sh) > 0);
    // With the quit panel closed the mouse goes to the game
    SDL_Event wheel = {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = SDL_GetWindowID(g_win),
                                  .mouse_x = sw / 2.f, .mouse_y = sh / 2.f, .y = -1}};
    assert(!menu_sdl_event(&wheel));
    // The mouse on the F1 panel and its page: PC Settings, a tab, a row's ">", the shoulder hint, Map controls (a click
    // waits for a cell's input and the next click cancels, a right click clears), its way back, the bar's Back and the
    // leave prompt's Discard, then Resume
    SDL_Event f1k = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_F1}};
    assert(menu_sdl_event(&f1k) && ld(&g_open));
    CLICK(QUIT_W / 2, ITEMS_Y + ITEM_SETTINGS * ITEM_H + 4);
    assert(ld(&g_screen) == SCREEN_SETTINGS && ld(&g_tab) == TAB_DISPLAY);
    int tw = (PAGE_W - 2 * MARGIN - 2 * HINT_W) / settings_tab_count();
    CLICK(MARGIN + HINT_W + tw * TAB_GRAPHICS + tw / 2, TABS_Y + 4);
    assert(ld(&g_tab) == TAB_GRAPHICS);
    CLICK(MARGIN + 2, TABS_Y + 4);
    assert(ld(&g_tab) == TAB_DISPLAY);
    assert(click_at(SDL_EVENT_MOUSE_MOTION, MARGIN + 20, ROWS_Y + 2 * ROW_H + 5, 0) && ld(&g_row) == 2);
    CLICK(VALUE_X + VALUE_W - 6, ROWS_Y + 4 * ROW_H + 5);
    assert(ld(&g_row) == 4 && settings_pending_count() == 1);
    CLICK(MARGIN + HINT_W + tw * TAB_CONTROLS + tw / 2, TABS_Y + 4);
    CLICK(MARGIN + 20, ROWS_Y + MAP_ROW * ROW_H + 5);
    assert(ld(&g_tab) == TAB_MAP);
    int cell = ROWS_Y + rows_top(TAB_MAP) * ROW_H + 5;
    CLICK(KEY_X + 5, cell);
    assert(ld(&g_capture) && ld(&g_col) == BIND_KEY);
    CLICK(KEY_X + 5, cell);
    assert(!ld(&g_capture) && settings_pending_count() == 1);
    RCLICK(KEY_X + 5, cell);
    assert(settings_pending_count() == 2 && !settings_shown_bind(0, BIND_KEY));
    CLICK(MARGIN + 4, TABS_Y + 4);
    assert(ld(&g_tab) == TAB_CONTROLS);
    char bar[160];
    int back_w, ok_end;
    bar_line(bar, sizeof bar, &back_w, &ok_end);
    CLICK(PAGE_W - MARGIN - ui_text_w(bar) + 2, BAR_Y + 5);
    assert(ld(&g_prompt) == PROMPT_LEAVE);
    int gap = (BOX_W - LEAVE_COUNT * BOX_BTN_W) / (LEAVE_COUNT + 1);
    CLICK(BOX_X + gap + LEAVE_DISCARD * (BOX_BTN_W + gap) + BOX_BTN_W / 2, BOX_Y + BOX_H - 15);
    assert(ld(&g_screen) == SCREEN_QUIT && !settings_any_pending());
    CLICK(QUIT_W / 2, ITEMS_Y + 4);
    assert(!ld(&g_open));
    SDL_DestroyWindow(g_win);
    g_win = NULL;
    // Discard drops the changes
    page_step(TAB_DISPLAY, 4, 1, 0);
    assert(settings_any_pending());
    settings_discard();
    assert(!settings_any_pending());
    // F1 opens the quit panel, whose PC Settings opens the host page. Going back with a change asks first: Escape
    // keeps editing, F1 acts as B, and Discard goes back to the quit panel with nothing staged. F1 closes the panel.
    SDL_Event k = {.key = {.type = SDL_EVENT_KEY_DOWN}};
#define PRESS(sc) (k.key.scancode = SDL_SCANCODE_##sc, assert(menu_sdl_event(&k)))
    PRESS(F1);
    assert(ld(&g_open) && ld(&g_screen) == SCREEN_QUIT && ld(&g_sel) == ITEM_RESUME);
    PRESS(DOWN);
    PRESS(RETURN);
    assert(ld(&g_screen) == SCREEN_SETTINGS && ld(&g_tab) == TAB_DISPLAY && ld(&g_row) == 0);
    PRESS(PAGEDOWN);
    assert(ld(&g_tab) == TAB_GRAPHICS);
    PRESS(PAGEUP);
    for (int i = 0; i < 4; i++) PRESS(DOWN);
    PRESS(RIGHT);
    assert(ld(&g_row) == 4 && settings_pending_count() == 1);
    PRESS(ESCAPE);
    assert(ld(&g_prompt) == PROMPT_LEAVE && ld(&g_screen) == SCREEN_SETTINGS);
    PRESS(ESCAPE);
    assert(ld(&g_prompt) == PROMPT_NONE && settings_pending_count() == 1);
    PRESS(F1);
    assert(ld(&g_prompt) == PROMPT_LEAVE);
    PRESS(RIGHT);
    PRESS(RETURN);
    assert(ld(&g_open) && ld(&g_screen) == SCREEN_QUIT && ld(&g_sel) == ITEM_SETTINGS && !settings_any_pending());
    PRESS(F1);
    assert(!ld(&g_open));
    // Changes the game's page holds stay while the panel opens and closes over it
    page_step(TAB_DISPLAY, 4, 1, 0);
    PRESS(F1);
    PRESS(F1);
    assert(!ld(&g_open) && settings_pending_count() == 1);
    settings_discard();
#undef PRESS
    // The changes the second run checks: game aspect 21:9, anisotropic 2x, the audio levels, right dead zone 15, A on
    // the V key; and Mute in background and Invert right stick Y, which the focus and stick checks below need
    page_step(TAB_DISPLAY, 2, 1, 0);
    page_step(TAB_GRAPHICS, 4, 1, 0);
    page_step(TAB_AUDIO, 0, -1, 0);
    for (int i = 2; i <= 4; ++i)
        for (int step = 1; step < i; ++step) page_step(TAB_AUDIO, i, -1, 0);
    assert(!strcmp(settings_tabs[TAB_AUDIO].rows[6].key, "PLUCKOMP_BACKGROUND_MUTE"));
    page_step(TAB_AUDIO, 6, 1, 0);
    page_step(TAB_CONTROLS, 4, 1, 0);
    assert(!strcmp(settings_tabs[TAB_CONTROLS].rows[6].key, "PLUCKOMP_INVERT_RIGHT_Y"));
    page_step(TAB_CONTROLS, 6, 1, 1);
    assert(settings_tabs[TAB_CONTROLS].rows[0].act == &settings_map_act);
    // Map controls: an input an environment variable gives another action is refused; the capture (menu_page_capture)
    // takes the next key, which the game does not see, and Escape or a gamepad button cancels it
    assert(plat_setenv("PLUCKOMP_KEY_B", "V"));
    settings_bind_capture(0, BIND_KEY, SDL_SCANCODE_V);
    assert(ld(&settings_locked_binding) && settings_shown_bind(0, BIND_KEY) == input_bind_default(0, BIND_KEY));
    assert(plat_setenv("PLUCKOMP_KEY_B", NULL));
    SDL_Event key = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_ESCAPE}};
    menu_page_capture(0, BIND_KEY);
    assert(menu_page_capturing() == 1 && menu_sdl_event(&key) && !menu_page_capturing());
    SDL_Event button = {.gbutton = {.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN, .button = SDL_GAMEPAD_BUTTON_SOUTH}};
    menu_page_capture(0, BIND_KEY);
    assert(menu_sdl_event(&button) && !menu_page_capturing());
    assert(settings_shown_bind(0, BIND_KEY) == input_bind_default(0, BIND_KEY));
    menu_page_capture(0, BIND_KEY);
    key.key.scancode = SDL_SCANCODE_V;
    assert(menu_sdl_event(&key) && !menu_page_capturing() && settings_shown_bind(0, BIND_KEY) == bind_pack1(SDL_SCANCODE_V));
    key.type = SDL_EVENT_KEY_UP;
    assert(!menu_sdl_event(&key));
    // Nine values and two bindings: V leaves R STICK CLICK, whose default it was
    assert(settings_pending_count() == 11);
    // A save that fails keeps every change staged, bindings included; the next Apply saves them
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
    settings_reset_tab(TAB_CONTROLS);
    assert(settings_any_pending());
    settings_discard();
    assert(!settings_any_pending() && cfg_int("PLUCKOMP_RIGHT_DEADZONE") == 15);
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
