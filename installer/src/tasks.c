// Install, update and play (docs/architecture.md, Launcher). Every task runs on a worker thread and reports through
// g_status; the window only draws it.
//
// Install: check the settings, the free disk and memory; make sure the toolchain is there; sync work/src/ from
// versions/<version>/; run tools/extract.py (ExeFS first, to check the game version, then the RomFS), recomp/gen.py and
// tools/build_game.py; put the release's prebuilt translator beside the game; stage the new files and commit them
// through update.journal. Update: the newest GitHub release, its release.json, the launcher zip checked against it,
// unpacked into versions/<new>/; then the install's steps from that version, with the new launcher in the journal.
//
// Pluckomp builds one version of the game, the target of versions/<version>/game.json. A game of another version that is
// installed (2.0.0, from before the move to 2.0.1) stays playable until an install of the target is committed; then its
// data in work/ is deleted (remove_outdated).
#include "launcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <gnu/libc-version.h>
#endif

Status g_status;
char g_dir[PATH_CAP];
Settings g_settings;
char g_settings_path[PATH_CAP];
char g_version[64];
const char *g_game_args[32];

static FILE *g_launcher_log, *g_task_log;   // opened shared, so they can be read while the launcher runs
static SDL_Thread *g_thread;

#define GIB (1024.0 * 1024.0 * 1024.0)

// ---- paths and logs

// g_dir + "/" + rel, in one of a few rotating buffers. The buffers are per thread: the window thread calls P every
// frame (tasks_installed), and with shared buffers it overwrote paths a task was still using. In 0.1.0 that turned
// the src and dst of a slow sync_tree into game/pluckomp.exe and failed the update with "Failed to enumerate
// directory: The directory name is invalid".
static const char *P(const char *fmt, ...) {
    static _Thread_local char bufs[12][PATH_CAP];
    static _Thread_local int next;
    char rel[PATH_CAP];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(rel, sizeof rel, fmt, ap);
    va_end(ap);
    char *out = bufs[next++ % 12];
    path_join(out, PATH_CAP, g_dir, rel);
    return out;
}

static void log_to(FILE *f, const char *line) {
    if (!f) return;
    fputs(line, f);
    fputc('\n', f);
    fflush(f);
}

void launcher_log(const char *fmt, ...) {
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (!g_launcher_log) {
        mkdirs(P("logs"));
        // When the old log cannot be moved (another launcher still has it open), append to it instead of truncating
        // it: it may hold the only record of an update that launcher ran.
        int kept = file_exists(P("logs/launcher.log")) && plat_rename(P("logs/launcher.log"), P("logs/launcher.1.log"));
        g_launcher_log = plat_fopen_shared(P("logs/launcher.log"), kept ? "a" : "w");
        if (kept) log_to(g_launcher_log, "---- launcher.log could not be moved to launcher.1.log: appending");
    }
    log_to(g_launcher_log, line);
}

static void push_line(const char *line) {
    SDL_LockMutex(g_status.mu);
    int i = (g_status.line_head + g_status.line_count) % LOG_LINES;
    if (g_status.line_count == LOG_LINES) g_status.line_head = (g_status.line_head + 1) % LOG_LINES;
    else g_status.line_count++;
    str_copy(g_status.lines[i], sizeof g_status.lines[i], line);
    SDL_UnlockMutex(g_status.mu);
}

void ui_log(const char *fmt, ...) {
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    push_line(line);
    log_to(g_task_log, line);
    launcher_log("%s", line);
}

static void step(int i, int n, const char *name) {
    SDL_LockMutex(g_status.mu);
    g_status.step_i = i;
    g_status.step_n = n;
    str_copy(g_status.step, sizeof g_status.step, name);
    g_status.frac = -1;
    SDL_UnlockMutex(g_status.mu);
    ui_log("== %s", name);
}

static void set_frac(float f) {
    SDL_LockMutex(g_status.mu);
    g_status.frac = f < 0 ? 0 : f > 1 ? 1 : f;
    SDL_UnlockMutex(g_status.mu);
}

static int fail(const char *fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    SDL_LockMutex(g_status.mu);
    if (!g_status.failed) {
        g_status.failed = 1;
        snprintf(g_status.error, sizeof g_status.error, "%s: %s", g_status.step[0] ? g_status.step : "Launcher", msg);
    }
    SDL_UnlockMutex(g_status.mu);
    ui_log("error: %s", msg);
    return -1;
}

// PLUCKOMP_LAUNCHER_KILL=<point> (debug): end the process at once at that point, as a kill would. Points: step:<name>
// at the start of a step, journal:<n> after the nth move of a journal.
static void kill_point(const char *point) {
    const char *want = SDL_getenv("PLUCKOMP_LAUNCHER_KILL");
    if (want && !strcmp(want, point)) {
        launcher_log("PLUCKOMP_LAUNCHER_KILL=%s: ending the process here", point);
        _Exit(99);
    }
}

// ---- small files

typedef struct {
    char base_id[20], update_id[20], display[32];
    long version;
    double romfs_bytes;
} Game;

// The version of every game installed by a launcher that wrote no game/game-version.txt (up to 0.4.1).
#define UNMARKED_VERSION 327680L

// The name players know a version of the game by.
static const char *version_name(long v, char *out, size_t cap) {
    if (v == 0) str_copy(out, cap, "1.0.0");
    else if (v == 65536) str_copy(out, cap, "1.0.1");
    else if (v == 327680) str_copy(out, cap, "2.0.0");
    else if (v == 393216) str_copy(out, cap, "2.0.1");
    else snprintf(out, cap, "v%ld", v);
    return out;
}

// versions/<ver>/game.json. Its target is the version Pluckomp builds. The fields beside it name 2.0.0 for the launchers
// up to 0.4.1, which read only those when they install a newer release (tools/retired.py); a game.json without a target
// is from such a release.
static int read_game(const char *ver, Game *g) {
    char *text = read_file(P("versions/%s/game.json", ver), NULL);
    Json *j = text ? json_parse(text) : NULL;
    free(text);
    memset(g, 0, sizeof *g);
    const char *b = json_str(j, "base_id"), *u = json_str(j, "update_id"), *d = json_str(j, "display");
    Json *v = json_get(j, "version"), *r = json_get(j, "romfs_bytes"), *t = json_get(j, "target");
    if (t) d = json_str(t, "display"), v = json_get(t, "version"), r = json_get(t, "romfs_bytes");
    if (!b || !u || !d || !v) {
        json_free(j);
        return fail("versions/%s/game.json is missing or damaged; unzip the release again", ver);
    }
    str_copy(g->base_id, sizeof g->base_id, b);
    str_copy(g->update_id, sizeof g->update_id, u);
    str_copy(g->display, sizeof g->display, d);
    g->version = (long)v->num;
    g->romfs_bytes = r ? r->num : 11.0 * GIB;
    json_free(j);
    return 0;
}

static void read_current(char *cur, size_t cap, char *prev, size_t pcap) {
    cur[0] = 0;
    if (prev) prev[0] = 0;
    char *text = read_file(P("current.txt"), NULL);
    if (!text) return;
    char *nl = strchr(text, '\n');
    if (nl) *nl = 0;
    str_copy(cur, cap, text);
    if (prev && nl) {
        char *p = nl + 1, *e = strchr(p, '\n');
        if (e) *e = 0;
        str_copy(prev, pcap, p);
    }
    for (char *c = cur; *c; c++)
        if (*c == '\r') *c = 0;
    if (prev)
        for (char *c = prev; *c; c++)
            if (*c == '\r') *c = 0;
    free(text);
}

static int write_current(const char *cur, const char *prev) {
    char text[160];
    int n = snprintf(text, sizeof text, "%s\n%s\n", cur, prev ? prev : "");
    return write_file_atomic(P("current.txt"), text, (size_t)n);
}

// ---- the journal: the commit of an install or update

static void old_name(const char *path, char *out, size_t cap, int n) {
    const char *slash = strrchr(path, '/'), *bs = strrchr(path, '\\');
    if (bs > slash) slash = bs;
    const char *dot = strrchr(path, '.');
    if (!dot || (slash && dot < slash)) dot = path + strlen(path);
    char num[8] = "";
    if (n) snprintf(num, sizeof num, "%d", n);
    snprintf(out, cap, "%.*s.old%s%s", (int)(dot - path), path, num, dot);
}

static int is_old_name(const char *name) {
    const char *p = strstr(name, ".old");
    if (!p) return 0;
    p += 4;
    while (*p >= '0' && *p <= '9') p++;
    return *p == '.' || !*p;
}

// Replays update.journal. Each move is skipped when its source is gone, so a journal half done before a kill is
// finished by running it again. Returns 1 when the launcher itself was replaced.
static int apply_journal(void) {
    char *text = read_file(P("update.journal"), NULL);
    if (!text) return 0;
    launcher_log("update.journal found: finishing it");
    char cur[64] = "", prev[64] = "";
    int moves = 0, replaced_launcher = 0, rc = 0;
    for (char *line = strtok(text, "\n"); line && !rc; line = strtok(NULL, "\n")) {
        char *a = strchr(line, '\t');
        if (!a) continue;
        *a++ = 0;
        char *b = strchr(a, '\t');
        if (b) *b++ = 0;
        if (!strcmp(line, "current")) str_copy(cur, sizeof cur, a);
        else if (!strcmp(line, "previous")) str_copy(prev, sizeof prev, a);
        else if (!strcmp(line, "move") && b) {
            char src[PATH_CAP], dst[PATH_CAP];
            str_copy(src, sizeof src, P("%s", a));
            str_copy(dst, sizeof dst, P("%s", b));
            if (!strcmp(b, LAUNCHER_EXE)) replaced_launcher = 1;
            if (file_exists(src)) {
                if (file_exists(dst)) {
                    // A running program or loaded DLL can be renamed, not overwritten.
                    int ok = 0;
                    for (int n = 0; n < 10 && !ok; n++) {
                        char old[PATH_CAP];
                        old_name(dst, old, sizeof old, n);
                        remove_tree(old);
                        ok = !file_exists(old) && !plat_rename(dst, old);
                    }
                    if (!ok) {
                        rc = fail("cannot move %s aside (is the game running?)", dst);
                        break;
                    }
                }
                if (plat_rename(src, dst)) {
                    rc = fail("cannot move %s to %s", src, dst);
                    break;
                }
            }
            char point[32];
            snprintf(point, sizeof point, "journal:%d", ++moves);
            kill_point(point);
        }
    }
    free(text);
    if (rc) return -1;
    if (cur[0] && write_current(cur, prev)) return fail("cannot write current.txt");
    if (cur[0]) str_copy(g_version, sizeof g_version, cur);
    SDL_RemovePath(P("update.journal"));
    remove_tree(P("game/.stage"));
    remove_tree(P(".stage"));
    launcher_log("journal done: version %s", cur);
    return replaced_launcher;
}

static void remove_old_files(const char *dir) {
    int n = 0;
    char **list = SDL_GlobDirectory(dir, "*.old*", 0, &n);
    for (int i = 0; list && i < n; i++) {
        if (!is_old_name(list[i])) continue;
        char path[PATH_CAP];
        path_join(path, sizeof path, dir, list[i]);
        if (SDL_RemovePath(path)) launcher_log("removed %s", path);
    }
    SDL_free(list);
}

// The toolchain's folder is toolchain/<the first 16 characters of its id>, like the name of its zip. The whole id is
// 64 characters, and with it the toolchain's deepest file passed Windows' MAX_PATH from a 58-character launcher folder
// (issue 5); toolchain.id inside still holds the whole id, which ensure_toolchain checks.
#define TC_NAME_CAP 17

static void tc_name(char *out, const char *id) { str_copy(out, TC_NAME_CAP, id); }

// Keeps the current and previous versions and the toolchains they name: their folders by the short name, and by the
// whole id until ensure_toolchain renames them.
static void cleanup_versions(void) {
    char cur[64], prev[64];
    read_current(cur, sizeof cur, prev, sizeof prev);
    if (!cur[0]) return;
    int n = 0;
    char **list = SDL_GlobDirectory(P("versions"), "*", 0, &n);
    char keep_tc[2][80] = {"", ""};
    for (int i = 0; list && i < n; i++) {
        if (strchr(list[i], '/') || strchr(list[i], '\\')) continue;
        int keep = !strcmp(list[i], cur) || (prev[0] && !strcmp(list[i], prev));
        if (!keep) {
            launcher_log("removing versions/%s", list[i]);
            remove_tree(P("versions/%s", list[i]));
            continue;
        }
        char *tc = read_file(P("versions/%s/toolchain.json", list[i]), NULL);
        Json *j = tc ? json_parse(tc) : NULL;
        const char *id = json_str(j, "id");
        if (id) str_copy(keep_tc[!strcmp(list[i], cur) ? 0 : 1], 80, id);
        json_free(j);
        free(tc);
    }
    SDL_free(list);
    list = SDL_GlobDirectory(P("toolchain"), "*", 0, &n);
    for (int i = 0; list && keep_tc[0][0] && i < n; i++) {
        if (strchr(list[i], '/') || strchr(list[i], '\\')) continue;
        int keep = 0;
        for (int k = 0; k < 2 && !keep; k++) {
            char name[TC_NAME_CAP];
            tc_name(name, keep_tc[k]);
            keep = keep_tc[k][0] && (!strcmp(list[i], keep_tc[k]) || !strcmp(list[i], name));
        }
        if (keep) continue;
        launcher_log("removing toolchain/%s", list[i]);
        remove_tree(P("toolchain/%s", list[i]));
    }
    SDL_free(list);
}

int tasks_installed(void) { return file_exists(P("game/" GAME_EXE)); }

// The version of the installed game: game/game-version.txt, which the journal puts beside it.
static long installed_version(void) {
    char *text = read_file(P("game/game-version.txt"), NULL);
    long v = text ? atol(text) : 0;
    free(text);
    return v > 0 ? v : UNMARKED_VERSION;
}

// Brings what the window says about the installed game up to date.
static void refresh_game(void) {
    Game g;
    char *text = read_file(P("versions/%s/game.json", g_version), NULL);   // read_game fails the task without it
    int have = text && !read_game(g_version, &g), installed = tasks_installed();
    free(text);
    long v = installed ? installed_version() : 0;
    SDL_LockMutex(g_status.mu);
    str_copy(g_status.target, sizeof g_status.target, have ? g.display : "");
    g_status.game[0] = 0;
    if (installed) version_name(v, g_status.game, sizeof g_status.game);
    g_status.outdated = have && installed && v != g.version;
    SDL_UnlockMutex(g_status.mu);
}

// The data work/ holds for a 2.0.0 game: its unpacked files, generated C and build. Deleted once the target is
// installed; the player's own files and the saves are elsewhere.
static void remove_outdated(const Game *g) {
    if (!tasks_installed() || installed_version() != g->version || g->version == UNMARKED_VERSION) return;
    char dirs[3][PATH_CAP];
    str_copy(dirs[0], PATH_CAP, P("work/extract/%s/v%ld", g->update_id, UNMARKED_VERSION));
    str_copy(dirs[1], PATH_CAP, P("work/generated/%s-v%ld", g->update_id, UNMARKED_VERSION));
    str_copy(dirs[2], PATH_CAP, P("work/build/%s-v%ld", g->update_id, UNMARKED_VERSION));
    for (int i = 0; i < 3; i++) {
        if (!dir_exists(dirs[i])) continue;
        ui_log("removing the old game's data: %s", dirs[i]);
        if (remove_tree(dirs[i])) launcher_log("cannot remove all of %s; the next start tries again", dirs[i]);
    }
}

void tasks_startup(void) {
    g_status.mu = SDL_CreateMutex();
    launcher_log("Pluckomp launcher %s in %s", PLUCKOMP_VERSION, g_dir);
    int replaced = apply_journal();
    char cur[64];
    read_current(cur, sizeof cur, NULL, 0);
    if (cur[0] && dir_exists(P("versions/%s", cur))) str_copy(g_version, sizeof g_version, cur);
    else {
        str_copy(g_version, sizeof g_version, PLUCKOMP_VERSION);
        if (dir_exists(P("versions/%s", g_version))) write_current(g_version, NULL);
    }
    if (strcmp(g_version, PLUCKOMP_VERSION))
        launcher_log("note: this launcher is %s, the folder is on %s", PLUCKOMP_VERSION, g_version);
    remove_old_files(g_dir);
    remove_old_files(P("game"));
    cleanup_versions();
    remove_tree(P("mods/.adding"));   // a mod whose adding was cut off (mods.c add)
    if (replaced > 0) g_status.restart = 1;
    refresh_game();
    Game g;
    if (g_status.target[0] && !read_game(g_version, &g)) remove_outdated(&g);   // an install killed after its commit
    launcher_log("version in use: %s, game %s (Pluckomp builds %s)", g_version, g_status.game[0] ? g_status.game : "none",
                 g_status.target);
}

// ---- downloads

typedef struct {
    Buf mem;
    SDL_IOStream *file;
    Sha256 sha;
    uint64_t got;
    int failed;
} Sink;

static int sink(void *ctx, const void *p, size_t n, uint64_t total) {
    Sink *s = ctx;
    if (s->file) {
        if (SDL_WriteIO(s->file, p, n) != n) {
            s->failed = 1;
            return 1;
        }
    } else buf_add(&s->mem, p, n);
    sha256_update(&s->sha, p, n);
    s->got += n;
    if (total) set_frac((float)((double)s->got / (double)total));
    return 0;
}

static Json *get_json(const char *url) {
    Sink s = {0};
    sha256_init(&s.sha);
    char err[512] = "";
    int status = plat_http_get(url, "application/vnd.github+json", sink, &s, err, sizeof err);
    if (status != 200) {
        if (status == 404) fail("not found: %s", url);
        else if (status > 0) fail("%s answered HTTP %d", url, status);
        else fail("%s", err);
        buf_free(&s.mem);
        return NULL;
    }
    Json *j = s.mem.s ? json_parse(s.mem.s) : NULL;
    buf_free(&s.mem);
    if (!j) fail("%s did not answer JSON", url);
    return j;
}

// Downloads url to dest (through dest.part), checks the SHA-256 and size, then renames it into place.
static int download(const char *url, const char *dest, const char *sha256, uint64_t size) {
    char part[PATH_CAP + 8];
    snprintf(part, sizeof part, "%s.part", dest);
    Sink s = {0};
    sha256_init(&s.sha);
    s.file = SDL_IOFromFile(part, "wb");
    if (!s.file) return fail("cannot write %s: %s", part, SDL_GetError());
    ui_log("downloading %s", url);
    char err[512] = "";
    int status = plat_http_get(url, "application/octet-stream", sink, &s, err, sizeof err);
    int closed = SDL_CloseIO(s.file);
    if (s.failed || !closed) {
        SDL_RemovePath(part);
        return fail("out of disk space writing %s", part);
    }
    if (status != 200) {
        SDL_RemovePath(part);
        return status > 0 ? fail("%s answered HTTP %d", url, status) : fail("%s", err);
    }
    char hex[65];
    sha256_hex(&s.sha, hex);
    if (strcmp(hex, sha256) || (size && s.got != size)) {
        SDL_RemovePath(part);
        return fail("the download of %s does not match its SHA-256 (got %s, %llu bytes; expected %s, %llu bytes)", url,
                    hex, (unsigned long long)s.got, sha256, (unsigned long long)size);
    }
    if (plat_rename(part, dest)) return fail("cannot rename %s", part);
    ui_log("checked %s: sha256 %s", dest, hex);
    return 0;
}

static void repo_url(char *out, size_t cap, const char *fmt, const char *arg) {
    char tail[256];
    snprintf(tail, sizeof tail, fmt, arg);
    const char *api = g_settings.api;
    size_t n = strlen(api);
    snprintf(out, cap, "%.*s/repos/%s/%s", (int)(n && api[n - 1] == '/' ? n - 1 : n), api, g_settings.repo, tail);
}

static const char *asset_url(const Json *release, const char *name) {
    Json *assets = json_get(release, "assets");
    for (Json *a = assets ? assets->child : NULL; a; a = a->next) {
        const char *n = json_str(a, "name");
        if (n && !strcmp(n, name)) return json_str(a, "browser_download_url");
    }
    return NULL;
}

// ---- NVIDIA DLSS

int dlss_wanted(void) { return !strcmp(g_settings.dlss, "yes") && plat_ngx_core(); }

static int fetch_dlss(const char *dll) {
    mkdirs(P("game"));
    ui_log("NVIDIA DLSS %s: downloading nvngx_dlss.dll (%llu MB) from NVIDIA", DLSS_VERSION,
           (unsigned long long)(DLSS_SIZE >> 20));
    return download(g_settings.dlss_url[0] ? g_settings.dlss_url : DLSS_URL, dll, DLSS_SHA256, DLSS_SIZE);
}

// The settings panel's Download (main.c ask_dlss, after the player's yes): puts nvngx_dlss.dll into game/.
static int do_dlss(void) {
    step(1, 1, "Downloading NVIDIA DLSS");
    char dll[PATH_CAP];
    str_copy(dll, sizeof dll, P("game/nvngx_dlss.dll"));
    if (!file_exists(dll) && fetch_dlss(dll)) return -1;
    SDL_LockMutex(g_status.mu);
    snprintf(g_status.notice, sizeof g_status.notice, "DLSS is in place. Pick it in the game: Options, PC Settings, Graphics.");
    SDL_UnlockMutex(g_status.mu);
    return 0;
}

// After an install or update and before Play: once the player has said yes, a missing nvngx_dlss.dll is fetched again.
// Any nvngx_dlss.dll already there is kept, the launcher's or the player's own (a newer DLSS). The game runs without
// it (its DLSS falls back to FSR 1), so a failed download is logged, not a failed task: returns -1 then.
static int ensure_dlss(void) {
    char dll[PATH_CAP];
    str_copy(dll, sizeof dll, P("game/nvngx_dlss.dll"));
    if (!tasks_installed() || !dlss_wanted() || file_exists(dll)) return 0;
    float frac;
    SDL_LockMutex(g_status.mu);
    frac = g_status.frac;
    SDL_UnlockMutex(g_status.mu);
    int rc = fetch_dlss(dll);
    // A failure was reported as the task's by download(); the task itself goes on, and its log keeps the reason.
    SDL_LockMutex(g_status.mu);
    g_status.failed = 0;
    g_status.frac = frac;
    SDL_UnlockMutex(g_status.mu);
    return rc ? -1 : 0;
}

// ---- the toolchain

static void zip_progress(uint64_t done, uint64_t total) {
    if (total) set_frac((float)((double)done / (double)total));
}

// The folder of ver's toolchain when it is unpacked: 1, else 0.
static int have_toolchain(const char *ver, char *tc, size_t cap) {
    char *text = read_file(P("versions/%s/toolchain.json", ver), NULL);
    Json *j = text ? json_parse(text) : NULL;
    free(text);
    const char *id = json_str(j, "id");
    int ok = 0;
    if (id) {
        char name[TC_NAME_CAP];
        tc_name(name, id);
        str_copy(tc, cap, P("toolchain/%s", name));
        char *have = read_file(P("toolchain/%s/toolchain.id", name), NULL);
        ok = have && !strncmp(have, id, strlen(id));
        free(have);
    }
    json_free(j);
    return ok;
}

static int ensure_toolchain(const char *ver, char *tc, size_t cap) {
    char *text = read_file(P("versions/%s/toolchain.json", ver), NULL);
    Json *j = text ? json_parse(text) : NULL;
    free(text);
    const char *id = json_str(j, "id"), *asset = json_str(j, "asset"), *sha = json_str(j, "sha256");
    Json *size = json_get(j, "size");
    if (!id || !asset || !sha) {
        json_free(j);
        return fail("versions/%s/toolchain.json is missing or damaged; unzip the release again", ver);
    }
    char name[TC_NAME_CAP];
    tc_name(name, id);
    str_copy(tc, cap, P("toolchain/%s", name));
    // Launchers up to 0.1.7 named the folder by the whole id. Rename such a folder rather than unpack it again.
    if (strcmp(name, id) && !dir_exists(tc) && dir_exists(P("toolchain/%s", id))) {
        if (plat_rename(P("toolchain/%s", id), tc)) launcher_log("cannot rename toolchain/%s to %s", id, name);
        else launcher_log("renamed toolchain/%s to %s", id, name);
    }
    char *have = read_file(P("toolchain/%s/toolchain.id", name), NULL);
    int ok = have && !strncmp(have, id, strlen(id));
    free(have);
    if (ok) {
        ui_log("toolchain %.16s is there", id);
        json_free(j);
        return 0;
    }
    mkdirs(P("downloads"));
    char zip[PATH_CAP];
    str_copy(zip, sizeof zip, P("downloads/%s", asset));
    char hex[65] = "";
    int rc = 0;
    if (!(file_exists(zip) && !sha256_file(zip, hex) && !strcmp(hex, sha))) {
        // The toolchain belongs to the release of this version.
        char url[1024];
        char tag[80];
        snprintf(tag, sizeof tag, "v%s", ver);
        repo_url(url, sizeof url, "releases/tags/%s", tag);
        ui_log("toolchain %.16s: looking for %s in release %s", id, asset, tag);
        Json *rel = get_json(url);
        const char *dl = rel ? asset_url(rel, asset) : NULL;
        if (rel && !dl) rc = fail("release %s has no %s", tag, asset);
        else if (!rel) rc = -1;
        else rc = download(dl, zip, sha, size ? (uint64_t)size->num : 0);
        json_free(rel);
    }
    if (!rc) {
        char partial[PATH_CAP], err[512];
        snprintf(partial, sizeof partial, "%s.partial", tc);
        remove_tree(partial);
        ui_log("unpacking the toolchain");
        if (unzip(zip, partial, zip_progress, err, sizeof err)) rc = fail("%s", err);
        else {
            char *got = read_file(P("toolchain/%s.partial/toolchain.id", name), NULL);
            if (!got || strncmp(got, id, strlen(id))) rc = fail("%s holds another toolchain", asset);
            else if (remove_tree(tc), plat_rename(partial, tc)) rc = fail("cannot rename %s", partial);
            free(got);
        }
        if (!rc) SDL_RemovePath(zip);
    }
    json_free(j);
    return rc;
}

// ---- running the tools

typedef enum { PK_NONE, PK_EXTRACT, PK_GEN, PK_NINJA } Progress;

typedef struct {
    char tail[40][400];
    int n;
} Tail;

static void parse_progress(Progress pk, const char *line, double romfs_bytes) {
    if (pk == PK_EXTRACT) {
        double gib;
        int files;
        if (sscanf(line, " %d files, %lf GiB", &files, &gib) == 2) set_frac((float)(gib * GIB / romfs_bytes));
    } else if (pk == PK_GEN) {
        int a, b;
        if (sscanf(line, "emitted %d/%d chunks", &a, &b) == 2 && b) set_frac((float)a / (float)b);
        else if (sscanf(line, "reusing %d of %d chunks", &a, &b) == 2 && b) set_frac((float)a / (float)b);
    } else if (pk == PK_NINJA) {
        int a, b;
        if (sscanf(line, "[%d/%d]", &a, &b) == 2 && b) set_frac((float)a / (float)b);
    }
}

// The last line holding needle, ignoring case (1-based; 0: none). The last, because a traceback ends with its message.
static int has(const Tail *t, const char *needle) {
    for (int i = t->n - 1; i >= 0; i--) {
        char low[400];
        size_t k = 0;
        for (const char *c = t->tail[i]; *c && k + 1 < sizeof low; c++) low[k++] = (char)SDL_tolower((unsigned char)*c);
        low[k] = 0;
        if (strstr(low, needle)) return i + 1;
    }
    return 0;
}

// Says why a tool failed in words a player can act on, from its exit code and its last lines.
static int explain(const char *what, long long code, const Tail *t) {
    int i;
    unsigned long long c = (unsigned long long)code & 0xffffffffull;
    if (c == 0xC0000017ull || c == 0xC000012Dull || has(t, "memoryerror") || has(t, "out of memory") ||
        has(t, "bad_alloc") || has(t, "cannot allocate memory") || has(t, "not enough memory"))
        return fail("out of memory. %s needs about 1.5 GB per worker and %.1f GB are free now; close other programs "
                    "and try again (log: logs/task.log)",
                    what, (double)plat_avail_memory() / GIB);
    if (has(t, "no space left") || has(t, "not enough space on the disk") || has(t, "errno 28") ||
        has(t, "winerror 112") || has(t, "disk full"))
        return fail("out of disk space on the launcher's drive: %.1f GB free. Free some space and try again",
                    (double)plat_free_disk(g_dir) / GIB);
    if ((i = has(t, "damaged:")))
        return fail("the update in your files is damaged (%s). Dump it again", strstr(t->tail[i - 1], "DAMAGED:") + 9);
    if ((i = has(t, "keys file is not usable")))
        return fail("%s", strstr(t->tail[i - 1], "the keys") ? strstr(t->tail[i - 1], "the keys") : t->tail[i - 1]);
    if ((i = has(t, "keys file")) || (i = has(t, "expected 'name = hex'")) || (i = has(t, "is not hex")))
        return fail("the keys file is not usable: %s", t->tail[i - 1]);
    if ((i = has(t, "title key")) || (i = has(t, "rights id")))
        return fail("a title key is missing (keys file or ticket): %s", t->tail[i - 1]);
    if ((i = has(t, "decompress")))
        return fail("%s", t->tail[i - 1]);
    if ((i = has(t, "error:")))
        return fail("%s failed (exit code %lld): %s", what, code, t->tail[i - 1]);
    return fail("%s failed (exit code %lld): %s", what, code, t->n ? t->tail[t->n - 1] : "no output");
}

static void tail_add(Tail *t, const char *line) {
    if (t->n == 40) {
        memmove(t->tail[0], t->tail[1], sizeof t->tail[0] * 39);
        t->n--;
    }
    str_copy(t->tail[t->n++], sizeof t->tail[0], line);
}

static SDL_EnumerationResult add_size(void *ud, const char *dir, const char *name) {
    char path[PATH_CAP];
    path_join(path, sizeof path, dir, name);
    SDL_PathInfo info;
    if (SDL_GetPathInfo(path, &info)) {
        if (info.type == SDL_PATHTYPE_DIRECTORY) SDL_EnumerateDirectory(path, add_size, ud);
        else *(uint64_t *)ud += info.size;
    }
    return SDL_ENUM_CONTINUE;
}

static uint64_t dir_size(const char *dir) {
    uint64_t n = 0;
    SDL_EnumerateDirectory(dir, add_size, &n);
    return n;
}

// Runs a program with its output in the log, in work/src (cwd NULL) or cwd. Returns 0 once it ran, with its exit code
// in *code, or -1 (failed) when it could not start.
// watch: a folder whose size, against romfs_bytes, is the progress (the RomFS is a few large files, so extract.py's
// own count of files says little).
static int run_cmd(const char *tc, const char *const *argv, const char *cwd, Progress pk, double romfs_bytes, Tail *t,
                   const char *watch, long long *code) {
    Buf cmd = {0};
    for (int i = 0; argv[i]; i++) buf_printf(&cmd, "%s%s", i ? " " : "", argv[i]);
    ui_log("$ %s", cmd.s);
    buf_free(&cmd);

    char path[PATH_CAP * 4], bin[PATH_CAP], tcvar[PATH_CAP + 32], err[256];
    path_join(bin, sizeof bin, tc, "bin");
#ifdef _WIN32
    const char *sysroot = SDL_getenv("SystemRoot") ? SDL_getenv("SystemRoot") : "C:\\Windows";
    snprintf(path, sizeof path, "PATH=%s;%s\\System32;%s", bin, sysroot, sysroot);
    snprintf(tcvar, sizeof tcvar, "PLUCKOMP_TOOLCHAIN=%s", tc);
    const char *env[] = {path, tcvar, NULL};
#else
    // The toolchain is a sysroot of Ubuntu 24.04 packages (installer/toolchain_linux.py): its programs in usr/bin
    // and usr/lib/llvm-20/bin run on the host's glibc and find its other libraries through their own RPATH
    // (toolchain_linux.py set_rpaths). LD_LIBRARY_PATH stays as it was: the host programs the tools start, such as
    // the /bin/sh Ninja runs each command with, would load the toolchain's libraries in place of their own (Arch's bash
    // fails with Ubuntu's libreadline).
    // OPENSSL_MODULES names the toolchain's OpenSSL providers: its libcrypto looks in Ubuntu's
    // /usr/lib/x86_64-linux-gnu/ossl-modules, which SteamOS and other non-Debian systems lack, and cryptography
    // (tools/nx's AES) fails to load without the legacy provider.
    char ossl[PATH_CAP + 64];
    const char *sys = SDL_getenv("PATH");
    snprintf(path, sizeof path, "PATH=%s/usr/bin:%s/usr/lib/llvm-20/bin:%s", tc, tc,
             sys && *sys ? sys : "/usr/bin:/bin");
    snprintf(ossl, sizeof ossl, "OPENSSL_MODULES=%s/usr/lib/x86_64-linux-gnu/ossl-modules", tc);
    snprintf(tcvar, sizeof tcvar, "PLUCKOMP_TOOLCHAIN=%s", tc);
    (void)bin;
    const char *env[] = {path, ossl, tcvar, NULL};
#endif
    PlatProc *proc = plat_run_piped(argv, cwd ? cwd : P("work/src"), env, err, sizeof err);
    if (!proc) return fail("cannot start %s: %s", argv[0], err);
    char chunk[4096], line[4096];
    size_t ln = 0;
    Uint64 polled = 0;
    for (;;) {
        if (watch && SDL_GetTicks() - polled > 1000) {
            polled = SDL_GetTicks();
            uint64_t got = dir_size(watch);
            if (got) set_frac((float)((double)got / romfs_bytes));
        }
        long got = plat_proc_read(proc, chunk, sizeof chunk);
        if (got < 0) break;
        if (!got) {
            SDL_Delay(10);
            continue;
        }
        for (long i = 0; i < got; i++) {
            char c = chunk[i];
            if (c == '\n' || c == '\r') {
                if (ln) {
                    line[ln] = 0;
                    ui_log("%s", line);
                    tail_add(t, line);
                    parse_progress(pk, line, romfs_bytes);
                }
                ln = 0;
            } else if (ln + 1 < sizeof line) line[ln++] = c;
        }
    }
    if (ln) {
        line[ln] = 0;
        ui_log("%s", line);
        tail_add(t, line);
    }
    *code = plat_proc_wait(proc);
    return 0;
}

#ifdef _WIN32
#define PY_REL "bin/python.exe"
#else
#define PY_REL "usr/bin/python3.12"   // Ubuntu's, which finds its library from where it is
#endif

// Runs the toolchain's Python on a script in work/src. -E -s: none of the player's own PYTHON* variables or user site
// packages; -u: lines as they come.
static int run_py(const char *tc, const char *what, const char *script, const char *const *args, Progress pk,
                  double romfs_bytes, Tail *t, const char *watch) {
    const char *argv[40];
    int n = 0;
    char python[PATH_CAP];
    path_join(python, sizeof python, tc, PY_REL);
    argv[n++] = python;
    if (strstr(script, "/versions/")) argv[n++] = "-B";   // scan_files: no __pycache__ in a release's folder
    argv[n++] = "-E";
    argv[n++] = "-s";
    argv[n++] = "-u";
    argv[n++] = "-X";
    argv[n++] = "utf8";
    argv[n++] = script;
    for (int i = 0; args[i] && n < 39; i++) argv[n++] = args[i];
    argv[n] = NULL;
    long long code = 0;
    if (run_cmd(tc, argv, NULL, pk, romfs_bytes, t, watch, &code)) return -1;
    return code ? explain(what, code, t) : 0;
}


// ---- install

static int preflight(const Game *g) {
    const Settings *s = &g_settings;
#ifndef _WIN32
    // The toolchain's programs are Ubuntu 24.04's and run on the host's glibc. The newest symbol version they and
    // their libraries ask for is GLIBC_2.38, the same as the game's (docs/building.md, What the binary needs).
    if (version_cmp(gnu_get_libc_version(), "2.38") < 0)
        return fail("this system's C library is glibc %s, and the build tools and the game need 2.38 or newer. Update "
                    "the system and try again",
                    gnu_get_libc_version());
#endif
#ifdef _WIN32
    size_t dir_len = utf16_len(g_dir);
    if (dir_len > INSTALL_DIR_MAX)
        return fail("the launcher's folder path is %zu characters long, and the install takes at most %d, because "
                    "Windows opens no file whose path is longer than %d. Move the launcher's folder to a shorter path, "
                    "such as C:\\Pluckomp, and try again",
                    dir_len, INSTALL_DIR_MAX, WIN_PATH_MAX);
#endif
    if (!s->base[0]) return fail("choose your base game file (NSP or XCI) first");
    if (!s->keys[0]) return fail("choose your keys file first");
    if (!file_exists(s->base)) return fail("the base game file is not there: %s", s->base);
    if (!file_exists(s->keys)) return fail("the keys file is not there: %s", s->keys);
    // No update file is allowed: a base game XCI or NSP with the update merged in holds the update's title, and
    // check_version says what is missing after the files are read.
    for (int i = 0; i < s->update_count; i++)
        if (!file_exists(s->updates[i])) return fail("the update file is not there: %s", s->updates[i]);
    // 20 GB on a first install (RomFS, generated C, objects, game, toolchain), less once the RomFS is out.
    int romfs = dir_exists(P("work/extract/%s/v%ld/romfs", g->update_id, g->version));
    double need = romfs ? 6.0 : 20.0, free_gb = (double)plat_free_disk(g_dir) / GIB;
    ui_log("free disk %.1f GB (need %.0f), memory %.1f of %.1f GB free", free_gb, need,
           (double)plat_avail_memory() / GIB, (double)plat_total_memory() / GIB);
    if (free_gb < need)
        return fail("out of disk space: the install needs about %.0f GB free on the launcher's drive and %.1f GB are",
                    need, free_gb);
    if ((double)plat_avail_memory() / GIB < 2.5)
        return fail("out of memory: building needs at least 2.5 GB of free memory and %.1f GB are free. Close other "
                    "programs and try again",
                    (double)plat_avail_memory() / GIB);
    return 0;
}

static void toml_str(Buf *b, const char *v) {
    buf_add(b, "\"", 1);
    for (; *v; v++) {
        if (*v == '"' || *v == '\\') buf_add(b, "\\", 1);
        buf_add(b, v, 1);
    }
    buf_add(b, "\"", 1);
}

// tools/extract.py reads its inputs from a config file; this one is written for each run from launcher.toml. [build] is
// the update to extract whatever else the files hold; the extract.py of releases up to 0.4.1 does not look at it.
static int write_extract_config(const Game *g) {
    Buf b = {0};
    buf_printf(&b, "# Written by the launcher from launcher.toml for tools/extract.py.\n[input]\nbase = ");
    toml_str(&b, g_settings.base);
    buf_printf(&b, "\nupdates = [");
    for (int i = 0; i < g_settings.update_count; i++) {
        if (i) buf_add(&b, ", ", 2);
        toml_str(&b, g_settings.updates[i]);
    }
    buf_printf(&b, "]\nkeys = ");
    toml_str(&b, g_settings.keys);
    buf_printf(&b, "\n\n[work]\ndir = ");
    toml_str(&b, P("work"));
    buf_printf(&b, "\n\n[build]\ntitle = \"%s\"\nversion = %ld\n", g->update_id, g->version);
    int rc = write_file(P("work/extract.toml"), b.s, b.n);
    buf_free(&b);
    return rc ? fail("cannot write work/extract.toml") : 0;
}

int tasks_can_scan(void) {
    char tc[PATH_CAP];
    return g_settings.base[0] && g_settings.keys[0] && have_toolchain(g_version, tc, sizeof tc);
}

static void set_files(FilesState state, const char *fmt, ...) {
    char text[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    SDL_LockMutex(g_status.mu);
    g_status.files = state;
    str_copy(g_status.files_text, sizeof g_status.files_text, text);
    SDL_UnlockMutex(g_status.mu);
    ui_log("game files: %s", text[0] ? text : "not known yet");
}

// Asks tools/extract.py --scan (of versions/<ver>) which game and updates the chosen files hold and says in g_status
// whether g's version is there. It reads a list in each file, so it takes no longer than starting Python. Not a check
// that fails a task: the caller decides. Leaves FILES_UNKNOWN when the tool cannot tell (a release without --scan).
static FilesState scan_files(const char *ver, const char *tc, const Game *g) {
    set_files(FILES_UNKNOWN, "");
    mkdirs(P("work/src"));
    char script[PATH_CAP], cfg[PATH_CAP];
    str_copy(script, sizeof script, P("versions/%s/tools/extract.py", ver));
    for (char *c = script; *c; c++)
        if (*c == '\\') *c = '/';
    str_copy(cfg, sizeof cfg, P("work/extract.toml"));
    Tail t = {0};
    int failed = write_extract_config(g) ||
                 run_py(tc, "Reading the game files", script, (const char *[]){"--config", cfg, "--scan", NULL}, PK_NONE,
                        g->romfs_bytes, &t, NULL);
    if (failed) {   // what is wrong goes beside the files, not into the task's error
        SDL_LockMutex(g_status.mu);
        g_status.failed = 0;
        g_status.error[0] = 0;
        SDL_UnlockMutex(g_status.mu);
    }
    int base = 0, right = 0;
    long update = -1;
    char bad[200] = "";
    for (int i = 0; i < t.n; i++) {
        char id[20];
        long v;
        if (sscanf(t.tail[i], "title %19s v%ld", id, &v) == 2) {
            if (!strcmp(id, g->base_id)) base = 1;
            else if (!strcmp(id, g->update_id)) {
                if (v == g->version) right = 1;
                if (v > update) update = v;
            }
        } else if (!strncmp(t.tail[i], "error: ", 7) && !bad[0]) str_copy(bad, sizeof bad, t.tail[i] + 7);
    }
    char name[32];
    // Another version, or something unreadable, beside the right game and update does no harm.
    if (base && right) set_files(FILES_RIGHT, "Update %s found", g->display);
    else if (bad[0]) set_files(FILES_UNREADABLE, "%s", bad);
    else if (failed && !base && update < 0) return FILES_UNKNOWN;
    else if (!base) set_files(FILES_WRONG, "No Pikmin 4 base game in these files");
    else if (update > g->version)
        set_files(FILES_WRONG, "%s is newer than Pluckomp supports: choose %s", version_name(update, name, sizeof name),
                  g->display);
    else if (update < 0) set_files(FILES_WRONG, "Update %s is missing: choose its file", g->display);
    else
        set_files(FILES_WRONG, "These files are %s: choose the %s update", version_name(update, name, sizeof name),
                  g->display);
    return g_status.files;
}

static int do_scan(void) {
    Game g;
    char tc[PATH_CAP];
    if (read_game(g_version, &g)) return -1;
    step(1, 1, "Reading the game files");
    if (!have_toolchain(g_version, tc, sizeof tc)) {
        set_files(FILES_UNKNOWN, "");
        return 0;
    }
    scan_files(g_version, tc, &g);
    return 0;
}

// Copies the saves aside before the first install of another version of the game, which may write them in a way the old
// one cannot read. Every attempt makes it anew: after one that failed, the old game may have been played on.
static int backup_saves(void) {
    if (!tasks_installed()) return 0;
    char name[32], dst[PATH_CAP], part[PATH_CAP + 16];
    version_name(installed_version(), name, sizeof name);
    str_copy(dst, sizeof dst, P("profile/backup-%s", name));
    if (!dir_exists(P("profile/save"))) return 0;
    snprintf(part, sizeof part, "%s.partial", dst);
    remove_tree(part);
    mkdirs(part);
    static const char *const what[] = {"save", "save-tx", "account.uid"};   // runtime/fs_host.c
    for (int i = 0; i < 3; i++) {
        char from[PATH_CAP], to[PATH_CAP];
        str_copy(from, sizeof from, P("profile/%s", what[i]));
        path_join(to, sizeof to, part, what[i]);
        if (dir_exists(from) ? copy_tree(from, to) : file_exists(from) ? copy_file(from, to) : 0)
            return fail("cannot copy your saves to %s (out of disk space?). Nothing was changed", dst);
    }
    if (remove_tree(dst) || plat_rename(part, dst)) return fail("cannot rename %s", part);
    ui_log("saves copied to profile/backup-%s", name);
    return 0;
}

static int check_version(const Game *g) {
    char dir[PATH_CAP];
    str_copy(dir, sizeof dir, P("work/extract/%s/v%ld/manifest.json", g->update_id, g->version));
    if (file_exists(dir)) return 0;
    int n = 0;
    char **list = SDL_GlobDirectory(P("work/extract/%s", g->update_id), "v*", 0, &n);
    char found[256] = "";
    for (int i = 0; list && i < n; i++) {
        if (strchr(list[i], '/') || strchr(list[i], '\\')) continue;
        size_t k = strlen(found);
        char name[32];
        snprintf(found + k, sizeof found - k, "%s%s", k ? ", " : "", version_name(atol(list[i] + 1), name, sizeof name));
    }
    SDL_free(list);
    if (found[0])
        return fail("unsupported game version: your files are Pikmin 4 %s; Pluckomp supports only %s. Choose the %s "
                    "update",
                    found, g->display, g->display);
    if (!dir_exists(P("work/extract/%s", g->base_id)))
        return fail("the base game file holds no Pikmin 4 (title %s)", g->base_id);
    return fail("no Pikmin 4 update among your files; Pluckomp needs the %s update: choose its file as the update, or a "
                "base game file with it merged in",
                g->display);
}

// What an install puts into game/ from the build, and what an update takes of the new launcher. On Linux the game
// carries SDL3, libvpx and Opus with their licences (tools/build_game.py BUNDLED_SOS, BUNDLED_LICENSES), and the
// launcher its SDL3 (installer/build_launcher.py).
#ifdef _WIN32
static const char *const GAME_FILES[] = {GAME_EXE, "SDL3.dll", "libiconv-2.dll", NULL};
static const char *const LAUNCHER_FILES[] = {LAUNCHER_EXE, "SDL3.dll", "libiconv-2.dll", "README.txt", NULL};
#else
static const char *const GAME_FILES[] = {GAME_EXE,           "libSDL3.so.0",        "libvpx.so.9",
                                         "libopus.so.0",     "licenses/SDL3.txt",   "licenses/libvpx.txt",
                                         "licenses/opus.txt", NULL};
static const char *const LAUNCHER_FILES[] = {LAUNCHER_EXE, "libSDL3.so.0", "README.txt", NULL};
#endif

// Builds the game from versions/<ver>/ into work/, then commits it into game/ (and, with stage, a new launcher).
static int build_and_install(const char *ver, int first, int total, const char *launcher_stage, const char *prev) {
    Game g;
    if (read_game(ver, &g)) return -1;
    int i = first;
    step(i++, total, "Checking settings and space");
    kill_point("step:check");
    if (preflight(&g)) return -1;

    step(i++, total, "Toolchain");
    kill_point("step:toolchain");
    char tc[PATH_CAP];
    if (ensure_toolchain(ver, tc, sizeof tc)) return -1;
    int changed = 0;
    mkdirs(P("work"));
    if (sync_tree(P("versions/%s", ver), P("work/src"), &changed)) return fail("cannot sync work/src: %s", SDL_GetError());
    ui_log("work/src synced from versions/%s: %d files changed", ver, changed);
    if (write_extract_config(&g)) return -1;

    char exefs[PATH_CAP], romfs[PATH_CAP], gen[PATH_CAP], out[PATH_CAP], cfg[PATH_CAP];
    str_copy(exefs, sizeof exefs, P("work/extract/%s/v%ld/exefs", g.update_id, g.version));
    str_copy(romfs, sizeof romfs, P("work/extract/%s/v%ld/romfs", g.update_id, g.version));
    str_copy(gen, sizeof gen, P("work/generated/%s-v%ld", g.update_id, g.version));
    str_copy(out, sizeof out, P("work/build/%s-v%ld", g.update_id, g.version));
    str_copy(cfg, sizeof cfg, P("work/extract.toml"));
    Tail t = {0};

    step(i++, total, "Checking the game files");
    kill_point("step:exefs");
    if (scan_files(ver, tc, &g) == FILES_WRONG || g_status.files == FILES_UNREADABLE)
        return fail("%s. Pluckomp supports only Pikmin 4 %s", g_status.files_text, g.display);
    int failed = run_py(tc, "Checking the game files", "tools/extract.py",
                        (const char *[]){"--config", cfg, "--no-romfs", NULL}, PK_NONE, g.romfs_bytes, &t, NULL);
    if (failed && !dir_exists(P("work/extract/%s/v%ld", g.update_id, g.version)) &&
        dir_exists(P("work/extract/%s", g.update_id))) {
        // Another version of the update also fails the hash check; the version is what the player needs to hear.
        SDL_LockMutex(g_status.mu);
        g_status.failed = 0;
        SDL_UnlockMutex(g_status.mu);
        return check_version(&g);
    }
    if (failed) return -1;
    if (check_version(&g)) return -1;

    step(i++, total, "Extracting the game data");
    kill_point("step:extract");
    t.n = 0;
    char partial[PATH_CAP];
    str_copy(partial, sizeof partial, P("work/extract/%s/v%ld.partial/romfs", g.update_id, g.version));
    if (run_py(tc, "Extracting", "tools/extract.py", (const char *[]){"--config", cfg, NULL}, PK_EXTRACT,
               g.romfs_bytes, &t, partial))
        return -1;

    step(i++, total, "Generating C from the game code");
    kill_point("step:generate");
    t.n = 0;
    if (run_py(tc, "The generator", "recomp/gen.py", (const char *[]){"--exefs", exefs, "--out", gen, NULL}, PK_GEN,
               g.romfs_bytes, &t, NULL))
        return -1;

    step(i++, total, "Compiling the game");
    kill_point("step:compile");
    t.n = 0;
    if (run_py(tc, "The compile", "tools/build_game.py",
               (const char *[]){"--gen", gen, "--out", out, "--exefs", exefs, "--romfs", romfs, NULL}, PK_NINJA,
               g.romfs_bytes, &t, NULL))
        return -1;

    step(i++, total, "Shader translator");
    kill_point("step:translator");
    // Prebuilt in the release: building it takes the .NET SDK and MSVC (docs/architecture.md, Launcher).
    char xl[PATH_CAP], xid[PATH_CAP];   // held over many P() calls, which reuse their buffers
    str_copy(xl, sizeof xl, P("versions/%s/xlate/" XLATE_EXE, ver));
    str_copy(xid, sizeof xid, P("versions/%s/xlate/pluckomp_xlate.id", ver));
    if (!file_exists(xl) || !file_exists(xid)) return fail("versions/%s/xlate/ has no translator; unzip the release again", ver);
    ui_log("translator from versions/%s/xlate", ver);

    step(i++, total, "Installing");
    kill_point("step:install");
    if (tasks_installed() && installed_version() != g.version && backup_saves()) return -1;
    remove_tree(P("game/.stage"));
    remove_tree(P(".stage"));
    mkdirs(P("game/.stage"));
    char mark[PATH_CAP], mark_text[32];
    str_copy(mark, sizeof mark, P("work/game-version.txt"));
    int mark_n = snprintf(mark_text, sizeof mark_text, "%ld\n", g.version);
    if (write_file(mark, mark_text, (size_t)mark_n)) return fail("cannot write %s", mark);
    struct {
        char from[PATH_CAP], to[PATH_CAP];
    } files[16];
    int nf = 0;
    for (int k = 0; GAME_FILES[k]; k++) {
        path_join(files[nf].from, PATH_CAP, out, GAME_FILES[k]);
        snprintf(files[nf++].to, PATH_CAP, "game/%s", GAME_FILES[k]);
    }
    str_copy(files[nf].from, PATH_CAP, xl);
    str_copy(files[nf++].to, PATH_CAP, "game/" XLATE_EXE);
    str_copy(files[nf].from, PATH_CAP, xid);
    str_copy(files[nf++].to, PATH_CAP, "game/pluckomp_xlate.id");
    str_copy(files[nf].from, PATH_CAP, mark);
    str_copy(files[nf++].to, PATH_CAP, "game/game-version.txt");
    if (launcher_stage) {
        for (int k = 0; LAUNCHER_FILES[k]; k++) {
            path_join(files[nf].from, PATH_CAP, launcher_stage, LAUNCHER_FILES[k]);
            if (!file_exists(files[nf].from)) continue;
            str_copy(files[nf++].to, PATH_CAP, LAUNCHER_FILES[k]);
        }
    }
    Buf j = {0};
    buf_printf(&j, "# Written by the launcher: the moves that install version %s. Finished on the next start if "
                   "they were stopped.\n",
               ver);
    for (int k = 0; k < nf; k++) {
        char staged[PATH_CAP];
        const char *name = strrchr(files[k].to, '/') ? strrchr(files[k].to, '/') + 1 : files[k].to;
        snprintf(staged, sizeof staged, "%s/%s", strncmp(files[k].to, "game/", 5) ? ".stage" : "game/.stage", name);
        if (copy_file(files[k].from, P("%s", staged))) {
            buf_free(&j);
            return fail("cannot copy %s (out of disk space?)", files[k].from);
        }
        // A copy is not executable on Linux: the programs get their mode back before they are moved into place.
        if ((!strcmp(name, GAME_EXE) || !strcmp(name, XLATE_EXE) || !strcmp(name, LAUNCHER_EXE)) &&
            plat_make_executable(P("%s", staged))) {
            buf_free(&j);
            return fail("cannot make %s executable", staged);
        }
        // The folder a move goes into (game/licenses/ on Linux) must be there before the journal runs.
        char parent[PATH_CAP];
        str_copy(parent, sizeof parent, P("%s", files[k].to));
        *strrchr(parent, '/') = 0;
        mkdirs(parent);
        buf_printf(&j, "move\t%s\t%s\n", staged, files[k].to);
    }
    buf_printf(&j, "current\t%s\n", ver);
    if (prev && prev[0]) buf_printf(&j, "previous\t%s\n", prev);
    kill_point("step:commit");
    int rc = write_file_atomic(P("update.journal"), j.s, j.n);   // the commit point
    buf_free(&j);
    if (rc) return fail("cannot write update.journal");
    ui_log("committed version %s", ver);
    if (apply_journal() < 0) return -1;
    remove_outdated(&g);
    mkdirs(P("profile"));
    return 0;
}

static int do_install(void) {
    char prev[64];
    read_current(prev, sizeof prev, NULL, 0);
    if (!dir_exists(P("versions/%s", g_version)))
        return fail("this folder has no versions/%s: unzip the whole release archive here", g_version);
    if (build_and_install(g_version, 1, 8, NULL, NULL)) return -1;
    int dlss = ensure_dlss();
    SDL_LockMutex(g_status.mu);
    snprintf(g_status.notice, sizeof g_status.notice,
             dlss ? "Installed, without DLSS: its download failed. Press Play." : "Installed. Press Play.");
    SDL_UnlockMutex(g_status.mu);
    return 0;
}

// ---- update

static int check_latest(char *ver, size_t cap, Json **release) {
    char url[1024];
    repo_url(url, sizeof url, "releases/latest%s", "");
    ui_log("checking %s", url);
    Json *rel = get_json(url);
    if (!rel) return -1;
    const char *tag = json_str(rel, "tag_name");
    if (!tag) {
        json_free(rel);
        return fail("the latest release has no tag");
    }
    str_copy(ver, cap, tag[0] == 'v' ? tag + 1 : tag);
    SDL_LockMutex(g_status.mu);
    str_copy(g_status.latest, sizeof g_status.latest, ver);
    g_status.update_available = version_cmp(ver, g_version) > 0;
    SDL_UnlockMutex(g_status.mu);
    ui_log("latest release %s, this folder %s", ver, g_version);
    *release = rel;
    return 0;
}

static int do_check(void) {
    step(1, 1, "Checking for updates");
    char ver[64];
    Json *rel = NULL;
    if (check_latest(ver, sizeof ver, &rel)) return -1;
    json_free(rel);
    SDL_LockMutex(g_status.mu);
    if (g_status.update_available) snprintf(g_status.notice, sizeof g_status.notice, "Version %s is out.", ver);
    else snprintf(g_status.notice, sizeof g_status.notice, "Up to date (%s).", g_version);
    SDL_UnlockMutex(g_status.mu);
    return 0;
}

static int do_update(void) {
    const int total = 11;
    step(1, total, "Checking for updates");
    kill_point("step:update-check");
    char ver[64];
    Json *rel = NULL;
    if (check_latest(ver, sizeof ver, &rel)) return -1;
    if (version_cmp(ver, g_version) <= 0) {
        json_free(rel);
        SDL_LockMutex(g_status.mu);
        snprintf(g_status.notice, sizeof g_status.notice, "Up to date (%s).", g_version);
        SDL_UnlockMutex(g_status.mu);
        return 0;
    }
    if (!tasks_installed()) {
        json_free(rel);
        return fail("install the game first; the update rebuilds an installed game");
    }
    // An update builds the target too. Files without it would stop it only after the download.
    Game now;
    char now_tc[PATH_CAP];
    if (g_status.outdated && !read_game(g_version, &now) && have_toolchain(g_version, now_tc, sizeof now_tc) &&
        scan_files(g_version, now_tc, &now) == FILES_WRONG) {
        json_free(rel);
        return fail("Pluckomp supports only Pikmin 4 %s. %s in Game files, then update", now.display, g_status.files_text);
    }
    // release.json names each asset's SHA-256; nothing downloaded is used before it matches.
    const char *manifest_url = asset_url(rel, "release.json");
    char zipname[160];
    snprintf(zipname, sizeof zipname, "Pluckomp-%s-" PLAT_NAME ".zip", ver);
    const char *zip_url = asset_url(rel, zipname);
    if (!manifest_url || !zip_url) {
        json_free(rel);
        return fail("release %s has no release.json or %s", ver, zipname);
    }
    char murl[1024], zurl[1024];
    str_copy(murl, sizeof murl, manifest_url);
    str_copy(zurl, sizeof zurl, zip_url);
    json_free(rel);
    Json *man = get_json(murl);
    if (!man) return -1;
    const char *mver = json_str(man, "version");
    Json *asset = json_get(json_get(man, "assets"), zipname);
    const char *sha = json_str(asset, "sha256");
    Json *size = json_get(asset, "size");
    if (!mver || strcmp(mver, ver) || !sha) {
        json_free(man);
        return fail("release.json of %s does not describe %s", ver, zipname);
    }
    char sha_copy[80];
    str_copy(sha_copy, sizeof sha_copy, sha);
    uint64_t zsize = size ? (uint64_t)size->num : 0;
    json_free(man);

    step(2, total, "Downloading");
    kill_point("step:download");
    mkdirs(P("downloads"));
    char zip[PATH_CAP];
    str_copy(zip, sizeof zip, P("downloads/%s", zipname));
    char hex[65] = "";
    if (!(file_exists(zip) && !sha256_file(zip, hex) && !strcmp(hex, sha_copy)))
        if (download(zurl, zip, sha_copy, zsize)) return -1;

    step(3, total, "Unpacking");
    kill_point("step:unpack");
    char stage[PATH_CAP], err[512];
    str_copy(stage, sizeof stage, P("downloads/stage-%s", ver));
    remove_tree(stage);
    if (unzip(zip, stage, zip_progress, err, sizeof err)) return fail("%s", err);
    char staged_ver[PATH_CAP], launcher[PATH_CAP];
    snprintf(staged_ver, sizeof staged_ver, "%s/versions/%s", stage, ver);
    snprintf(launcher, sizeof launcher, "%s/" LAUNCHER_EXE, stage);
    if (!dir_exists(staged_ver) || !file_exists(launcher)) return fail("%s does not hold version %s", zipname, ver);
    remove_tree(P("versions/%s", ver));
    mkdirs(P("versions"));
    if (plat_rename(staged_ver, P("versions/%s", ver))) {
        // Different drives or a folder rename refused: copy instead.
        if (copy_tree(staged_ver, P("versions/%s", ver))) return fail("cannot put versions/%s in place", ver);
    }
    char prev[64];
    str_copy(prev, sizeof prev, g_version);
    if (build_and_install(ver, 4, total, stage, prev)) return -1;
    remove_tree(stage);
    SDL_RemovePath(zip);
    int dlss = ensure_dlss();
    SDL_LockMutex(g_status.mu);
    snprintf(g_status.notice, sizeof g_status.notice, "Updated to %s%s.", ver,
             dlss ? ", without DLSS: its download failed" : "");
    g_status.restart = 1;
    g_status.update_available = 0;
    SDL_UnlockMutex(g_status.mu);
    return 0;
}

// ---- mods

// Whether the game in game/ knows --mods. It was built from versions/<g_version>, unless it still waits for the switch
// to another version of Pikmin 4, which an older Pluckomp built. A game without mod support would refuse to start.
int tasks_game_has_mods(void) {
    return tasks_installed() && !g_status.outdated && file_exists(P("versions/%s/runtime/mods.h", g_version));
}

static int do_mod(void) {
    char added[400], err[1600];
    step(1, 1, "Adding mods");
    int bad = mods_add_queued(zip_progress, added, sizeof added, err, sizeof err);
    if (added[0]) {
        SDL_LockMutex(g_status.mu);
        snprintf(g_status.notice, sizeof g_status.notice, "Added %s", added);
        SDL_UnlockMutex(g_status.mu);
    }
    return bad ? fail("%s", err) : 0;
}

// ---- play

static int do_play(void) {
    Game g;
    if (read_game(g_version, &g)) return -1;
    step(1, 1, "Playing");
    if (!tasks_installed()) return fail("the game is not installed yet: press Install");
    const char *args[48];
    int n = 0;
    char exefs[PATH_CAP], romfs[PATH_CAP], profile[PATH_CAP], mods[PATH_CAP];
    long v = installed_version();   // not the target's while an older game waits for the switch
    str_copy(exefs, sizeof exefs, P("work/extract/%s/v%ld/exefs", g.update_id, v));
    str_copy(romfs, sizeof romfs, P("work/extract/%s/v%ld/romfs", g.update_id, v));
    str_copy(profile, sizeof profile, P("profile"));
    mkdirs(profile);
    args[n++] = "--exefs", args[n++] = exefs, args[n++] = "--romfs", args[n++] = romfs;
    args[n++] = "--profile", args[n++] = profile;
    str_copy(mods, sizeof mods, P("mods"));
    if (tasks_game_has_mods()) args[n++] = "--mods", args[n++] = mods;
    for (int i = 0; g_game_args[i] && n < 47; i++) args[n++] = g_game_args[i];
    args[n] = NULL;
    if (ensure_dlss()) {
        SDL_LockMutex(g_status.mu);
        snprintf(g_status.notice, sizeof g_status.notice, "DLSS could not be downloaded; FSR stands in for it.");
        SDL_UnlockMutex(g_status.mu);
    }
    char exe[PATH_CAP];
    str_copy(exe, sizeof exe, P("game/" GAME_EXE));
    ui_log("starting %s", exe);
    long long code = 0;
    if (plat_spawn_detached(exe, args, P("game"), 1, &code)) return fail("cannot start %s", exe);
    ui_log("the game exited with code %lld", code);
    if (code == 0) return 0;
    // The game's own log says why; show its last lines.
    size_t len = 0;
    char *log = read_file(P("game/logs/pluckomp.log"), &len);
    const char *from = log ? log + len : NULL;
    for (int lines = 0; log && from > log && lines < 13;)
        if (*--from == '\n') lines++;
    if (from && *from == '\n') from++;
    char msg[1600];
    snprintf(msg, sizeof msg, "the game stopped with exit code %lld (0x%llx). The end of game/logs/pluckomp.log:\n%s",
             code, (unsigned long long)code & 0xffffffffull, from ? from : "(no log)");
    free(log);
    return fail("%s", msg);
}

// ---- task plumbing

static const char *task_name(TaskKind k) {
    return k == TASK_INSTALL ? "install" : k == TASK_UPDATE ? "update" : k == TASK_CHECK ? "check"
           : k == TASK_DLSS  ? "dlss"
           : k == TASK_SCAN  ? "scan"
           : k == TASK_MOD   ? "mod"
                             : "play";
}

int task_run(TaskKind kind) {
    SDL_LockMutex(g_status.mu);
    g_status.running = kind;
    g_status.failed = 0;
    g_status.error[0] = g_status.notice[0] = g_status.step[0] = 0;
    g_status.step_i = g_status.step_n = 0;
    g_status.frac = -1;
    SDL_UnlockMutex(g_status.mu);
    settings_load(&g_settings, g_settings_path);
    if (kind == TASK_INSTALL || kind == TASK_UPDATE) {
        mkdirs(P("logs"));
        g_task_log = plat_fopen_shared(P("logs/task.log"), "w");
    }
    launcher_log("task %s started (version %s)", task_name(kind), g_version);
    int rc = kind == TASK_INSTALL ? do_install()
             : kind == TASK_UPDATE ? do_update()
             : kind == TASK_CHECK  ? do_check()
             : kind == TASK_DLSS   ? do_dlss()
             : kind == TASK_SCAN   ? do_scan()
             : kind == TASK_MOD    ? do_mod()
                                   : do_play();
    launcher_log("task %s %s", task_name(kind), rc ? "failed" : "done");
    if (rc) launcher_log("%s", g_status.error);
    refresh_game();
    if (g_task_log) fclose(g_task_log);
    g_task_log = NULL;
    SDL_LockMutex(g_status.mu);
    g_status.running = TASK_NONE;
    SDL_UnlockMutex(g_status.mu);
    return rc;
}

static int SDLCALL thread_main(void *kind) {
    task_run((TaskKind)(intptr_t)kind);
    return 0;
}

int task_start(TaskKind kind) {
    if (g_status.running) return -1;
    task_wait();
    g_status.running = kind;   // before the thread runs, so a second click does nothing
    g_thread = SDL_CreateThread(thread_main, "task", (void *)(intptr_t)kind);
    return g_thread ? 0 : -1;
}

void task_wait(void) {
    if (g_thread) SDL_WaitThread(g_thread, NULL);
    g_thread = NULL;
}

int relaunch(void) {
    char exe[PATH_CAP];
    path_join(exe, sizeof exe, g_dir, LAUNCHER_EXE);
    // The new launcher waits for us to end (main, --after): while we run, our log is open, so it could not rotate it,
    // and our exe and DLLs are loaded, so its cleanup could not remove them as *.old.
    char pid[24];
    SDL_snprintf(pid, sizeof pid, "%lu", plat_pid());
    const char *args[] = {"--after", pid, NULL};
    return plat_spawn_detached(exe, args, g_dir, 0, NULL);
}
