// The launcher's Mods page model: the mods folder beside the launcher, read with the game's own scanner
// (runtime/mods_scan.c), so the page shows what the game will do; profile/mods.txt, written at every change; and adding
// mods from .zip archives, folders and .pak files (tasks.c TASK_MOD). The list belongs to the window's thread. Adding
// runs on the task's thread and only touches files, mods.txt among them: the window reads both again afterwards.
#include "launcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ModList g_list;

static void at(char out[PATH_CAP], const char *rel) { path_join(out, PATH_CAP, g_dir, rel); }

// ---- ModsIo on SDL

typedef struct {
    int (*cb)(const char *name, int folder, uint64_t size, void *ctx);
    void *ctx;
    const char *only;   // NULL, or the one name to report
} ListCb;

static SDL_EnumerationResult io_entry(void *ud, const char *dir, const char *name) {
    ListCb *l = ud;
    char path[PATH_CAP];
    SDL_PathInfo info;
    if (l->only && strcmp(l->only, name)) return SDL_ENUM_CONTINUE;
    path_join(path, sizeof path, dir, name);
    if (!SDL_GetPathInfo(path, &info) || (info.type != SDL_PATHTYPE_FILE && info.type != SDL_PATHTYPE_DIRECTORY))
        return SDL_ENUM_CONTINUE;
    return l->cb(name, info.type == SDL_PATHTYPE_DIRECTORY, info.size, l->ctx) ? SDL_ENUM_CONTINUE : SDL_ENUM_SUCCESS;
}

static void io_list(const char *dir, int (*cb)(const char *, int, uint64_t, void *), void *ctx) {
    ListCb l = {cb, ctx, NULL};
    SDL_EnumerateDirectory(dir, io_entry, &l);
}

static int64_t io_read(const char *path, void *buf, uint32_t n, uint64_t off) {
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (!io) return -1;
    int64_t got = SDL_SeekIO(io, (Sint64)off, SDL_IO_SEEK_SET) < 0 ? -1 : (int64_t)SDL_ReadIO(io, buf, n);
    SDL_CloseIO(io);
    return got;
}

static const ModsIo g_io = {io_list, io_read};

// ---- the list

void mods_refresh(void) {
    char dir[PATH_CAP], path[PATH_CAP];
    at(dir, "mods");
    at(path, "profile/mods.txt");
    char *state = read_file(path, NULL);
    mods_free(&g_list);
    mods_scan(&g_list, &g_io, dir, state);
    free(state);
}

const ModList *mods_list(void) { return &g_list; }

// Writes the list; when that fails the page goes back to what the file says. 0 on success.
static int save(void) {
    char dir[PATH_CAP], path[PATH_CAP];
    at(dir, "profile");
    at(path, "profile/mods.txt");
    char *text = mods_state(&g_list);
    int bad = mkdirs(dir) || write_file_atomic(path, text, strlen(text));
    free(text);
    if (bad) mods_refresh();
    else mods_check(&g_list);
    return bad ? -1 : 0;
}

int mods_switch(int i, int on) {
    if (i < 0) g_list.on = on;
    else if (i < g_list.n) g_list.m[i].on = on;
    return save();
}

int mods_move(int i, int d) {
    int j = i + d;
    if (i < 0 || j < 0 || i >= g_list.n || j >= g_list.n) return 0;
    Mod m = g_list.m[i];
    g_list.m[i] = g_list.m[j];
    g_list.m[j] = m;
    return save();
}

// ---- adding: the paths wait in a queue under g_status.mu (a file dialog may answer on another thread)

#define QUEUE_MAX 32
static char g_queue[QUEUE_MAX][PATH_CAP];
static int g_queued;

static int ends(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && !SDL_strcasecmp(s + n - t, tail);
}

typedef struct { const char *dir, *stem, *ext; char *out; size_t cap; int found; } Beside;

static SDL_EnumerationResult beside_entry(void *ud, const char *dir, const char *name) {
    Beside *b = ud;
    size_t n = strlen(b->stem);
    (void)dir;   // on Windows SDL ends it in a backslash, and the queue's paths are compared and split at slashes
#ifdef _WIN32
    if (SDL_strncasecmp(name, b->stem, n)) return SDL_ENUM_CONTINUE;
#else
    if (strncmp(name, b->stem, n)) return SDL_ENUM_CONTINUE;
#endif
    if (SDL_strcasecmp(name + n, b->ext)) return SDL_ENUM_CONTINUE;
    path_join(b->out, b->cap, b->dir, name);
    b->found = file_exists(b->out);
    return b->found ? SDL_ENUM_SUCCESS : SDL_ENUM_CONTINUE;
}

// The file beside path with its name but the extension ext, in capitals or not: on Linux X.pak and X.UTOC are a set
// only when somebody looks for it. 0 when there is none.
static int beside(const char *path, const char *ext, char *out, size_t cap) {
    char dir[PATH_CAP], stem[PATH_CAP];
    const char *leaf = strrchr(path, '/'), *dot = strrchr(path, '.');
    str_copy(dir, sizeof dir, leaf ? path : ".");
    if (leaf) dir[leaf - path + (leaf == path)] = 0;
    leaf = leaf ? leaf + 1 : path;
    snprintf(stem, sizeof stem, "%.*s", (int)(dot - leaf), leaf);
    Beside b = {dir, stem, ext, out, cap, 0};
    SDL_EnumerateDirectory(dir, beside_entry, &b);
    return b.found;
}

void mods_queue(const char *path) {
    char p[PATH_CAP];
    if (strlen(path) >= sizeof p - 8) return;
    str_copy(p, sizeof p, path);
    for (char *c = p; *c; c++)
        if (*c == '\\') *c = '/';
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    // A container set dropped file by file is one mod, named by its .pak.
    char pak[PATH_CAP];
    if ((ends(p, ".utoc") || ends(p, ".ucas")) && beside(p, ".pak", pak, sizeof pak)) str_copy(p, sizeof p, pak);
    SDL_LockMutex(g_status.mu);
    int known = 0;
    for (int i = 0; i < g_queued; i++) known |= !strcmp(g_queue[i], p);
    if (!known && g_queued < QUEUE_MAX) str_copy(g_queue[g_queued++], PATH_CAP, p);
    SDL_UnlockMutex(g_status.mu);
}

int mods_waiting(void) {
    SDL_LockMutex(g_status.mu);
    int n = g_queued;
    SDL_UnlockMutex(g_status.mu);
    return n;
}

// Why the mod parent/name holds nothing to load, into why; 0 when it holds something. A mod with a problem but some
// contents is added all the same: the page says what is wrong with it.
static const char *g_only;
static void io_list_one(const char *dir, int (*cb)(const char *, int, uint64_t, void *), void *ctx) {
    ListCb l = {cb, ctx, g_only};
    g_only = NULL;   // the first folder listed is the parent
    SDL_EnumerateDirectory(dir, io_entry, &l);
}

static int nothing_in(const char *parent, const char *name, char *why, size_t cap) {
    static const ModsIo one = {io_list_one, io_read};
    ModList l;
    g_only = name;
    mods_scan(&l, &one, parent, NULL);
    g_only = NULL;
    int none = !l.n || (!l.m[0].nfiles && !l.m[0].npaks);
    if (none) str_copy(why, cap, l.n && l.m[0].problem[0] ? l.m[0].problem : "The launcher cannot read it.");
    mods_free(&l);
    return none;
}

typedef struct { const char *to; int bad, depth; } Copy;

static SDL_EnumerationResult copy_entry(void *ud, const char *dir, const char *name) {
    Copy *c = ud, sub = {.depth = c->depth + 1};
    char from[PATH_CAP], to[PATH_CAP];
    path_join(from, sizeof from, dir, name);
    path_join(to, sizeof to, c->to, name);
    if (dir_exists(from)) {
        sub.to = to;
        c->bad = c->depth > 24 || mkdirs(to) || !SDL_EnumerateDirectory(from, copy_entry, &sub) || sub.bad;
    } else c->bad = copy_file(from, to);
    return c->bad ? SDL_ENUM_FAILURE : SDL_ENUM_CONTINUE;
}

// Whether path is dir or lies in it.
static int inside(const char *path, const char *dir) {
    char a[PATH_CAP], b[PATH_CAP];
    str_copy(a, sizeof a, path), str_copy(b, sizeof b, dir);
    for (char *c = a; *c; c++) if (*c == '\\') *c = '/';
    for (char *c = b; *c; c++) if (*c == '\\') *c = '/';
    size_t n = strlen(b);
#ifdef _WIN32
    return !SDL_strncasecmp(a, b, n) && (!a[n] || a[n] == '/');
#else
    return !strncmp(a, b, n) && (!a[n] || a[n] == '/');
#endif
}

// Adds one mod: made in mods/.adding (which the scanner skips), then moved into place whole. 0, or -1 with why set.
static int add(const char *from, void (*progress)(uint64_t, uint64_t), char *name, size_t ncap, char *why, size_t cap) {
    char mods[PATH_CAP], part[PATH_CAP], dst[PATH_CAP], tmp[PATH_CAP], parent[PATH_CAP];
    const char *leaf = strrchr(from, '/');
    int folder = dir_exists(from), pak = ends(from, ".pak");
    str_copy(name, ncap, leaf ? leaf + 1 : from);
    str_copy(parent, sizeof parent, from);
    if (leaf) parent[leaf - from + (leaf == from)] = 0;
    if (!folder) {
        if (ends(from, ".7z") || ends(from, ".rar")) {
            str_copy(why, cap, "The launcher only opens .zip archives. Unpack it yourself and add the folder.");
            return -1;
        }
        if (!ends(from, ".zip") && !pak) {
            str_copy(why, cap, "A mod is a .zip archive, a folder or a .pak file.");
            return -1;
        }
        name[strlen(name) - 4] = 0;
    }
    // A name both systems can store, that is not hidden from the scanner.
    size_t n = strlen(name), skip = strspn(name, ". ");
    memmove(name, name + skip, n - skip + 1);
    for (n = strlen(name); n && (name[n - 1] == '.' || name[n - 1] == ' ');) name[--n] = 0;
    if (!n) {
        str_copy(why, cap, "It has no name: rename it first.");
        return -1;
    }
    at(mods, "mods");
    path_join(dst, sizeof dst, mods, name);
    if (folder && (inside(from, mods) || inside(mods, from))) {
        str_copy(why, cap, inside(from, mods) ? "It is in the mods folder already." : "The launcher's own folder lies in it.");
        return -1;
    }
    if (dir_exists(dst) || file_exists(dst)) {
        str_copy(why, cap, "The mods folder already has one with this name. Delete that folder first to add it again.");
        return -1;
    }
    if (folder && nothing_in(parent, leaf ? leaf + 1 : from, why, cap)) return -1;
    path_join(part, sizeof part, mods, ".adding");
    path_join(tmp, sizeof tmp, part, name);
    int bad = remove_tree(part) || mkdirs(tmp);
    if (bad) snprintf(why, cap, "Cannot write to the mods folder: %s", SDL_GetError());
    else if (folder) {
        Copy c = {.to = tmp};
        bad = !SDL_EnumerateDirectory(from, copy_entry, &c) || c.bad;
        if (bad) snprintf(why, cap, "It could not be copied (disk full?): %s", SDL_GetError());
    } else if (pak) {
        for (int i = 0; i < PAK_PARTS && !bad; i++) {
            char src[PATH_CAP], to[PATH_CAP];
            if (!beside(from, mods_pak_ext[i], src, sizeof src)) continue;
            // Named like the .pak: the scanner pairs a set by its exact names, which Windows may hold in another case.
            path_join(to, sizeof to, tmp, leaf ? leaf + 1 : from);
            str_copy(to + strlen(to) - 4, sizeof to - strlen(to) + 4, strrchr(src, '.'));
            bad = copy_file(src, to);
        }
        if (bad) snprintf(why, cap, "It could not be copied (disk full?): %s", SDL_GetError());
    } else bad = unzip(from, tmp, progress, why, cap);
    if (!bad && !folder) bad = nothing_in(part, name, why, cap);
    if (!bad && (bad = plat_rename(tmp, dst))) snprintf(why, cap, "Cannot move it into the mods folder.");
    remove_tree(part);
    return bad ? -1 : 0;
}

// Names the mods that are there in profile/mods.txt, so one added next is the only one the list does not name and goes
// on top of them. Only a changed list is written; when that fails the mods are added all the same.
static void name_all(void) {
    char mods[PATH_CAP], dir[PATH_CAP], path[PATH_CAP];
    at(mods, "mods");
    at(dir, "profile");
    at(path, "profile/mods.txt");
    char *old = read_file(path, NULL);
    ModList l;
    mods_scan(&l, &g_io, mods, old);
    if (l.n || old) {
        char *text = mods_state(&l);
        if ((!old || strcmp(old, text)) && (mkdirs(dir) || write_file_atomic(path, text, strlen(text))))
            ui_log("cannot save the order of the mods: %s", SDL_GetError());
        free(text);
    }
    mods_free(&l);
    free(old);
}

int mods_add_queued(void (*progress)(uint64_t, uint64_t), char *added, size_t acap, char *err, size_t ecap) {
    int n = 0, failed = 0;
    added[0] = err[0] = 0;
    name_all();
    for (;;) {
        char from[PATH_CAP], name[PATH_CAP], why[1024];
        SDL_LockMutex(g_status.mu);
        int left = g_queued;
        if (left) {
            str_copy(from, sizeof from, g_queue[0]);
            memmove(g_queue[0], g_queue[1], (size_t)(--g_queued) * PATH_CAP);
        }
        SDL_UnlockMutex(g_status.mu);
        if (!left) break;
        ui_log("adding %s", from);
        size_t k;
        if (add(from, progress, name, sizeof name, why, sizeof why)) {
            ui_log("not added: %s", why);
            const char *leaf = strrchr(from, '/');
            k = strlen(err);
            snprintf(err + k, ecap - k, "%s%s: %s", failed++ ? "\n" : "", leaf ? leaf + 1 : from, why);
        } else {
            k = strlen(added);
            snprintf(added + k, acap - k, "%s%s", n++ ? ", " : "", name);
        }
    }
    return failed;
}
