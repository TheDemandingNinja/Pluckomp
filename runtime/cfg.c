// Settings from PLUCKOMP_* environment variables and <profile>/settings.ini (cfg.h). Defaults from TotK Recomp
// runtime/cfg.c's metas table @ afae80c (MIT).
//
// settings.ini holds one `name = value` per line (the PLUCKOMP_ prefix optional, any case; # starts a comment). The
// PC Settings page writes it through cfg_save, which preserves comments and unrelated lines
// (debug_menu too, which cfg_save itself refuses to set). An environment variable wins
// over the file. Values read before main.c calls cfg_load (memory.c, the timer) see the environment only.
//
// Threads: cfg_get may run on any thread while the window thread calls cfg_save. A value string is never freed or
// changed once published: cfg_save stores a new copy and swaps the pointer, so a reader keeps a valid, whole string.
#include "cfg.h"
#include "cfg_defaults.h"
#include "settings_ini.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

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

const char *cfg_default(const char *name) { return cfg_default_of(name); }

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
    if (cfg_steam_deck(&why))
        rt_log("cfg: Steam Deck (%s): defaults window size %s, window mode borderless, console mode %s", why,
               cfg_deck_defaults[0].def, cfg_deck_defaults[2].def);
#endif
}
