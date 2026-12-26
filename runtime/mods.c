// Player mods in the running game: --mods DIR names the mods folder (mods_scan.h says what a mod is), and the profile's
// mods.txt which are on and in which order. Without --mods the game is untouched.
//
// Loose files take the place of the game's files at their paths. Container sets go to the engine: its pak loader mounts
// every .pak it finds under Content/Paks, with the .utoc/.ucas beside it, and among them the highest <n> of _<n>_P
// wins. So each set appears to the game as Paks/~mods/mod_<n>_P, n counting from the bottom of the player's list to
// the top, and the list decides who wins, whatever their authors named the files.
//
// A mod can change what the game writes into the save, or keep a save from loading once it is gone. Before the active
// mods differ from those of the last run (mods-last.txt in the profile), the save is copied to the profile's
// save-mods/ (fs_host.c fs_save_copy_for_mods); when that fails this run goes without mods.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fs.h"
#include "host.h"
#include "mods.h"
#include "mods_scan.h"
#include "platform/platform.h"

typedef struct { char *rel; const char *path; uint64_t size; } Entry;   // path belongs to list

static ModList list;
static Entry *entries;   // sorted by rel, each rel once
static int count;

// ---- ModsIo on the platform layer
typedef struct { const char *dir; int (*cb)(const char *, int, uint64_t, void *); void *ctx; } ListCb;

static int io_entry(const char *name, int kind, uint64_t size, void *ctx) {
    ListCb *l = ctx;
    if (kind == PLAT_FS_LINK) {   // followed, as the launcher's scan does (installer/src/mods.c io_entry)
        char path[PLAT_PATH_MAX];
        if (snprintf(path, sizeof path, "%s/%s", l->dir, name) >= (int)sizeof path) return 1;
        if (plat_dir_exists(path)) kind = PLAT_FS_DIR;
        else if (!plat_file_exists(path)) return 1;
        else size = (uint64_t)plat_file_size(path);
    }
    return l->cb(name, kind == PLAT_FS_DIR, size, l->ctx);
}

static void io_list(const char *dir, int (*cb)(const char *, int, uint64_t, void *), void *ctx) {
    ListCb l = {dir, cb, ctx};
    plat_fs_list(dir, io_entry, &l);
}

static int64_t io_read(const char *path, void *buf, uint32_t n, uint64_t off) {
    PlatFile *f = plat_file_open(path);
    if (!f) return -1;
    int64_t got = plat_file_pread(f, buf, n, off);
    plat_file_close(f);
    return got;
}

static const ModsIo io = {io_list, io_read};

// ---- the table
static int by_rel(const void *a, const void *b) { return strcmp(((const Entry *)a)->rel, ((const Entry *)b)->rel); }

static int find(const char *rel, size_t n) {   // the first entry whose path is not below rel[0..n)
    int lo = 0, hi = count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (strncmp(entries[mid].rel, rel, n) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

const char *mods_file(const char *rel) {
    if (!count) return NULL;
    Entry key = {.rel = (char *)rel};
    const Entry *e = bsearch(&key, entries, (size_t)count, sizeof *entries, by_rel);
    return e ? e->path : NULL;
}

// rel as a folder prefix: "" or "a/b/".
static size_t prefix_of(const char *rel, char *out, size_t cap) {
    size_t n = strlen(rel);
    while (n && rel[n - 1] == '/') n--;
    if (n + 2 > cap) return cap;
    memcpy(out, rel, n);
    if (n) out[n++] = '/';
    out[n] = 0;
    return n;
}

int mods_folder(const char *rel) {
    char p[PLAT_PATH_MAX];
    size_t n = count ? prefix_of(rel, p, sizeof p) : sizeof p;
    if (n == sizeof p) return 0;
    int i = find(p, n);
    return i < count && !strncmp(entries[i].rel, p, n);
}

void mods_each(const char *rel, int (*cb)(const char *name, int kind, uint64_t size, void *ctx), void *ctx) {
    char p[PLAT_PATH_MAX], name[PLAT_PATH_MAX];
    size_t n = count ? prefix_of(rel, p, sizeof p) : sizeof p;
    if (n == sizeof p) return;
    for (int i = find(p, n); i < count && !strncmp(entries[i].rel, p, n); i++) {
        const char *leaf = entries[i].rel + n;
        size_t k = strcspn(leaf, "/");
        if (k >= sizeof name) continue;
        // The entries of one folder follow each other: name it at the first.
        if (leaf[k] && i && !strncmp(entries[i - 1].rel, entries[i].rel, n + k + 1)) continue;
        memcpy(name, leaf, k);
        name[k] = 0;
        if (!cb(name, leaf[k] ? PLAT_FS_DIR : PLAT_FS_FILE, leaf[k] ? 0 : entries[i].size, ctx)) return;
    }
}

static void add(char *rel, const char *path, uint64_t size) {
    entries[count++] = (Entry){rel, path, size};
}

static char *copy_of(const char *s) {
    char *p = strdup(s);
    if (!p) rt_fatal("mods: out of memory");
    return p;
}

static void build(void) {
    size_t max = 0;
    for (int i = 0; i < list.n; i++) max += (size_t)list.m[i].nfiles + PAK_PARTS * (size_t)list.m[i].npaks;
    entries = calloc(max + 1, sizeof *entries);
    if (!entries) rt_fatal("mods: out of memory");
    // Loose files, the top mod's first: a path taken already is one a higher mod replaces too.
    for (int i = 0; i < list.n; i++) {
        const Mod *m = &list.m[i];
        if (!mods_active(&list, m)) continue;
        int before = count;
        for (int k = 0; k < m->nfiles; k++) {
            Entry key = {.rel = m->files[k].rel};
            if (k && !strcmp(m->files[k - 1].rel, key.rel)) continue;   // two romfs folders in one mod
            if (!before || !bsearch(&key, entries, (size_t)before, sizeof *entries, by_rel))
                add(copy_of(m->files[k].rel), m->files[k].path, m->files[k].size);
        }
        qsort(entries, (size_t)count, sizeof *entries, by_rel);
    }
    int number = 0;
    for (int i = list.n - 1; i >= 0; i--) {
        const Mod *m = &list.m[i];
        if (!mods_active(&list, m)) continue;
        for (int k = 0; k < m->npaks; k++) {
            number++;
            rt_log("mods: mod_%03d_P is %s/%s", number, m->name, m->paks[k].stem);
            for (int part = 0; part < PAK_PARTS; part++) {
                if (!m->paks[k].path[part]) continue;
                char rel[128];
                snprintf(rel, sizeof rel, MODS_PAKS "~mods/mod_%03d_P%s", number, mods_pak_ext[part]);
                add(copy_of(rel), m->paks[k].path[part], m->paks[k].size[part]);
            }
        }
    }
    qsort(entries, (size_t)count, sizeof *entries, by_rel);
}

// ---- start
static char *profile_text(const char *name, char *path, size_t cap) {   // a small text file of the profile; free()
    uint64_t n = 0;
    snprintf(path, cap, "%s/%s", rt_config()->profile, name);
    uint8_t *b = plat_file_read(path, &n);
    if (!b) return NULL;
    char *s = malloc((size_t)n + 1);
    if (!s) rt_fatal("mods: out of memory");
    memcpy(s, b, (size_t)n);
    s[n] = 0;
    free(b);
    return s;
}

// 1 when the active mods may run: they are the last run's, or the save has been copied.
static int save_kept(void) {
    char path[PLAT_PATH_MAX], text[32];
    char *was = profile_text("mods-last.txt", path, sizeof path);
    uint64_t now = mods_fingerprint(&list), last = was ? strtoull(was, NULL, 16) : 0;
    free(was);
    if (now == last) return 1;
    if (fs_save_copy_for_mods()) return 0;
    int n = snprintf(text, sizeof text, "%016llx\n", (unsigned long long)now);
    // Not written: the next start copies the save once more, which does no harm.
    if (!plat_file_write_atomic(path, text, (size_t)n)) rt_log("mods: cannot write %s", path);
    return 1;
}

void mods_start(void) {
    const RtConfig *cfg = rt_config();
    if (!cfg->mods) return;
    char path[PLAT_PATH_MAX];
    char *state = profile_text("mods.txt", path, sizeof path);
    mods_scan(&list, &io, cfg->mods, state);
    free(state);
    if (cfg->no_mods) {
        list.on = 0;
        mods_check(&list);
    }
    int active = 0;
    for (int i = 0; i < list.n; i++) active += mods_active(&list, &list.m[i]);
    rt_log("mods: %s: %d found, %d in use%s", cfg->mods, list.n, active,
           cfg->no_mods ? " (--no-mods)" : list.on ? "" : " (all switched off)");
    for (int i = 0; i < list.n; i++) {
        const Mod *m = &list.m[i];
        if (m->problem[0]) rt_log("mods:   cannot be used: %s: %s", m->name, m->problem);
        else if (!mods_active(&list, m)) rt_log("mods:   off: %s", m->name);
        else rt_log("mods:   on: %s (%d loose files, %d paks)%s%s", m->name, m->nfiles, m->npaks, m->note[0] ? ": " : "", m->note);
    }
    if (!save_kept()) {
        if (active) rt_log("mods: the save could not be copied to save-mods, so this run goes WITHOUT mods");
        return;
    }
    if (active) build();
}
