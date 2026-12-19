// Settings: PLUCKOMP_* environment variables, then <profile>/settings.ini, which the PC Settings page writes. The interface of
// TotK Recomp runtime/cfg.h (MIT): what the copied runtime files call.
#pragma once

// A setting's value: the environment's, else settings.ini's; NULL when unset or empty. Safe from any thread.
const char *cfg_get(const char *name);
// The value settings.ini holds, the environment aside; NULL when the file does not set it. For switches that only a
// hand edit of the file may turn on (debug_warp.c debug_menu_on).
const char *cfg_file_get(const char *name);
// main.c, once the profile is known: reads <profile>/settings.ini, where cfg_set writes.
void cfg_load(const char *profile);
// Sets name (PLUCKOMP_NAME, NAME or name) in settings.ini and rewrites the file; "" or NULL removes it, so the default
// applies again. An environment variable of the same name still wins. 1 when kept and written; 0 for
// PLUCKOMP_DEBUG_MENU, which only the player sets.
int cfg_set(const char *name, const char *value);
// Apply a menu edit with a single atomic write. Names must be unique, canonical PLUCKOMP_ names.
// No values are published if saving fails.
typedef struct { const char *name, *value; } CfgEdit;
int cfg_save(const CfgEdit *edits, int count);
// 1 when the environment sets name, so cfg_set does not change what the game sees.
int cfg_from_env(const char *name);
// Logs the PLUCKOMP_* variables the environment sets. Called once at start.
void cfg_init(void);
// The setting's value: the environment's, else settings.ini's, else the default in cfg.c's table (on a Steam Deck
// its Deck table first, Linux only); "" for a key without a row.
const char *cfg_value(const char *name);
// Restart-only settings as read by cfg_load, even after a menu edit.
const char *cfg_start_value(const char *name);
const char *cfg_default(const char *name);
// cfg_value parsed: "0" is false, anything else true; an int that does not parse gives 0.
int cfg_bool(const char *name);
int cfg_int(const char *name);
