// The PC Settings page's Debug tab (runtime/debug_warp.c): Unlock, Warp and Teleport for Pikmin 4 v2.0.1. Off, with no hook
// installed, unless the player writes `debug_menu = 1` into <profile>/settings.ini by hand.
#pragma once
#include <stddef.h>

// 1 when settings.ini turns the DEBUG tab on. Read once, at the first call; any thread.
int debug_menu_on(void);
// game_state.c game_state_install, after hostfn_seal: logs the switch and, when it is on, reads the map list and
// installs the hooks (v2.0.1 only).
void debug_install(void);
// game_settings.c: the PC Settings button in the game's Options screens (v2.0.1), and its request for the page.
void game_settings_install(void);
int settings_page_take_apply(void);   // the PC Settings page (settings_page.c) asked for Apply
int settings_page_take_action(int *tab, int *row, int *d);   // and for an action row's pick (d 0) or step
int settings_page_take_keep(void);   // the display prompt's answer: 1 keep, 2 go back
void settings_page_applied(void);    // window thread: Apply or that answer is done
int settings_page_is_open(void);     // 1 while the game's Settings page shows our rows

// The window thread (menu.c, the PC Settings page's Debug tab). Requests run on the game thread at its next frame.
int debug_unlock(void);                 // Unlock's state: 0 off, 1 on
void debug_set_unlock(int on);
int debug_warp_count(void);             // the warp destinations, read from the game's file list at start
const char *debug_warp_label(int i);    // "AREA001", "CAVE004 F00", ...
void debug_warp(int i);
enum { DEBUG_POS_SAVE, DEBUG_POS_RETURN, DEBUG_POS_UP };
void debug_pos(int action);
// The value text of each row: the saved position, the last result of an action, ...
const char *debug_pos_text(int action, char *buf, size_t cap);
const char *debug_warp_text(int i, char *buf, size_t cap);
