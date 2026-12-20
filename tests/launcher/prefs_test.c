// The launcher's Settings page model (installer/src/prefs.c) on a profile tests/launcher/prefs_test.py writes: values
// read from settings.ini, a hand-typed frame limit shown as Custom and stepped to the nearest preset, rows with no
// effect, a typed frame limit, Apply keeping comments and other lines, and Restore defaults. Run by prefs_test.py.
#include "launcher.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
char g_dir[PATH_CAP];
void launcher_log(const char *fmt, ...) { (void)fmt; }
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static int find(int t, const char *label) { for (int r = 0; r < prefs_rows(t); r++) if (!strcmp(prefs_label(t, r), label)) return r; return -1; }
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    str_copy(g_dir, sizeof g_dir, argv[1]);
    SDL_Init(SDL_INIT_VIDEO);
    prefs_load();
    char b[128];
    int fps = find(0, "Frame limit"), vol = find(2, "Master volume"), mode = find(0, "Window mode"), size = find(0, "Window size");
    int sharp = find(1, "FSR sharpness"), up = find(1, "Upscaler");
    CHECK(fps >= 0 && vol >= 0 && mode >= 0 && size >= 0 && sharp >= 0 && up >= 0);
    printf("fps: %s, volume: %s, mode: %s\n", prefs_value(0, fps, b, sizeof b), prefs_value(2, vol, b + 64, 64), prefs_value(0, mode, b + 96, 32));
    CHECK(!strcmp(prefs_value(0, fps, b, sizeof b), "Custom (117 FPS)"));
    CHECK(!strcmp(prefs_value(2, vol, b, sizeof b), "40%"));
    prefs_step(0, fps, 1, 0);   // 117 -> the next preset up, 120
    CHECK(!strcmp(prefs_value(0, fps, b, sizeof b), "120 FPS"));
    prefs_step(2, vol, 1, 0);
    CHECK(!strcmp(prefs_value(2, vol, b, sizeof b), "45%"));
    prefs_step(2, vol, -1, 0);  // back to the value in use: nothing to apply
    CHECK(!prefs_pending(2, vol));
    prefs_step(0, mode, 1, 0);  // windowed -> borderless: the size row has no effect
    CHECK(prefs_unused(0, size) != NULL);
    prefs_step(1, up, 1, 1); prefs_step(1, up, 1, 1);   // fsr -> fsr3 -> dlss: sharpness unused
    CHECK(prefs_unused(1, sharp) != NULL);
    prefs_type(0, fps, 1); prefs_type(0, fps, 4); prefs_type(0, fps, 4);   // typed 144
    CHECK(!strcmp(prefs_value(0, fps, b, sizeof b), "144 FPS"));
    prefs_typing_done();
    CHECK(prefs_pending_count() == 3);
    CHECK(prefs_apply() == 1);
    CHECK(prefs_pending_count() == 0);
    char p[PATH_CAP]; path_join(p, sizeof p, g_dir, "profile/settings.ini");
    char *txt = read_file(p, NULL);
    if (!txt) return 1;
    printf("--- settings.ini\n%s---\n", txt);
    CHECK(strstr(txt, "# my comment") && strstr(txt, "# quieter") && strstr(txt, "key_a = 12"));
    CHECK(strstr(txt, "fps_limit = 144") && strstr(txt, "window_mode = borderless") && strstr(txt, "upscaler = dlss"));
    CHECK(!strstr(txt, "117"));
    prefs_reset_tab(0);   // display defaults: fps 30, windowed
    CHECK(!strcmp(prefs_value(0, fps, b, sizeof b), "30 FPS") && !strcmp(prefs_value(0, mode, b + 64, 64), "Windowed"));
    prefs_discard();
    CHECK(prefs_pending_count() == 0);
    printf(fails ? "%d failed\n" : "Launcher settings tests passed\n", fails);
    return fails != 0;
}
