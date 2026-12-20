// What runtime/settings_schema.c refers to beyond its table, for the launcher, which compiles that file with
// SETTINGS_TABLE_ONLY to show the game's own settings rows (prefs.c). The launcher only reads the table and writes
// profile/settings.ini, which the game reads at its next start, so every apply hook here does nothing. The functions
// keep the runtime's names and signatures (runtime/gfx.h, gfx_wsys.h, audio.h, input.h, debug.h, host.h,
// settings_model.h, settings_schema.h): prefs.c tells some rows apart by these hooks, as runtime/settings_model.c does.
#include <stddef.h>

void wsys_apply_display(void) {}
void gfx_window_mark_dirty(void) {}
void gfx_res_apply(void) {}
void audio_apply_volume(void) {}
void input_apply_background(void) {}
void input_apply_sticks(void) {}
void input_apply_camera(void) {}
void input_select_controller(void) {}
void input_apply_rumble(void) {}
void settings_bind_reset(void) {}
void settings_ui_reset_tab(void) {}
void settings_ui_map_open(void) {}
void rt_log(const char *fmt, ...) { (void)fmt; }

// The Debug tab: the launcher never shows it (prefs.c lists Display to Pluckomp).
int debug_menu_on(void) { return 0; }
int debug_unlock(void) { return 0; }
void debug_set_unlock(int on) { (void)on; }
int debug_warp_count(void) { return 0; }
const char *debug_warp_label(int i) { (void)i; return ""; }
void debug_warp(int i) { (void)i; }
void debug_pos(int action) { (void)action; }
const char *debug_pos_text(int action, char *buf, size_t cap) { (void)action, (void)buf, (void)cap; return ""; }
const char *debug_warp_text(int i, char *buf, size_t cap) { (void)i, (void)buf, (void)cap; return ""; }
