// The settings' values (runtime/settings_model.c): the value each row of settings_schema.c shows, the changes waiting
// for Apply (shared by every tab), Apply (one atomic cfg_save, then each apply hook once), the window mode and size
// preview, and why a row has no effect. Window thread, except the atomics the present reads while painting.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "settings_schema.h"

// The values changed and not applied: the choice's index plus one, 0 for none.
extern volatile int32_t settings_pending[TAB_MAX][ROWS_ALLOC];
// The bindings changed and not applied: the packed binding (input.h) | BIND_PENDING, 0 for none.
#define BIND_PENDING (1 << 30)
extern volatile int32_t settings_bind[INPUT_ACTIONS][2];
// The last Apply: 1 settings.ini could not be saved, 2 the window could not switch modes; 0 otherwise.
extern volatile int32_t settings_save_failed;
// A binding refused because the input is locked to another action by the environment: 1 + action * 2 + device.
extern volatile int32_t settings_locked_binding;
// While a window mode or size change is previewed: when it reverts (plat_now_ns), else 0. Atomic.
extern uint64_t settings_preview_until;

void settings_discard(void);          // drops every change not applied
int settings_restart_due(int tab, int row);   // read at the start, and the value applied since differs
int settings_any_restart_due(void);
int settings_any_pending(void);
int settings_pending_count(void);   // the values and bindings changed and not applied

// The bindings shown: changed and not applied, else the ones in use.
int32_t settings_shown_bind(int a, int dev);
void settings_set_bind(int a, int dev, int32_t packed);
void settings_bind_capture(int a, int dev, int code);   // code becomes action a's only input on dev
void settings_bind_reset(void);

const char *settings_row_value(const Row *r);   // the value in use
int settings_row_index(const Row *r);           // its choice, -1 when the row does not list it
int settings_shown_index(int tab, int row);     // the choice shown: changed and not applied, else in use
const char *settings_shown_value(const char *key);
const char *settings_row_text(const Row *r, int i, char *buf, size_t cap);   // choice i's text, with live state
const char *settings_row_unused(const Row *r);  // why the row has no effect with the values shown, else NULL
void settings_step(int tab, int row, int d, int wrap);
void settings_reset_tab(int tab);               // stages the tab's defaults

int settings_commit(void);   // saves every change and runs the hooks; 0 when the save failed (changes kept)
void settings_apply(void);   // Apply: previews a window mode or size change first, else commits
void settings_preview_finish(int keep);
// Provided by the settings screen (menu.c): after a commit succeeded.
void settings_after_commit(void);
