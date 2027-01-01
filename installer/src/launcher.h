// Pluckomp launcher: installs the game from the player's own files, starts it and updates it, all in the folder the
// launcher sits in (docs/architecture.md, Launcher).
#pragma once
#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "../../runtime/mods_scan.h"

#ifndef PLUCKOMP_VERSION
#define PLUCKOMP_VERSION "0.0.0"
#endif
#ifndef PLUCKOMP_REPO
#define PLUCKOMP_REPO "hydradosantos-code/Pluckomp-no-AVX2"
#endif
#define PLUCKOMP_API "https://api.github.com"

// NVIDIA's DLSS model library, which the game's DLSS upscaler (runtime/vk_dlss.c) needs beside pluckomp.exe. NVIDIA
// distributes it under its RTX SDK license, so the repository and the release do not carry it: the launcher downloads
// it from NVIDIA's own repository, pinned to a commit and checked against its SHA-256, when the player asks for it in
// the settings panel and says yes (main.c ask_dlss). The tag is v310.9.16, the version runtime/vk_dlss.c was checked with.
#define DLSS_VERSION "310.9.16"
#define DLSS_URL                                                                                                \
    "https://raw.githubusercontent.com/NVIDIA/DLSS/9981c6350dc58c0ce21f024fd65e31e851c31689/lib/Windows_x86_64/rel/" \
    "nvngx_dlss.dll"
#define DLSS_SHA256 "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e"
#define DLSS_SIZE 58956912ull
#define DLSS_LICENSE_URL "https://github.com/NVIDIA/DLSS/blob/9981c6350dc58c0ce21f024fd65e31e851c31689/LICENSE.txt"

// The files a release and an install hold, by platform. Linux has no Windows-style extensions, and its game and
// launcher bundle the shared libraries SteamOS and older distributions lack (tools/build_game.py BUNDLED_SOS).
#ifdef _WIN32
#define LAUNCHER_EXE "Pluckomp.exe"
#define GAME_EXE "pluckomp.exe"
#define XLATE_EXE "pluckomp_xlate.exe"
#define PLAT_NAME "windows-x64"
#else
#define LAUNCHER_EXE "Pluckomp"
#define GAME_EXE "pluckomp"
#define XLATE_EXE "pluckomp_xlate"
#define PLAT_NAME "linux-x64"
#endif

#define PATH_CAP 1024
#define MAX_UPDATES 8
// Windows' MAX_PATH less the terminating NUL: the longest path a program without long path support can open, and
// the toolchain's Python and Clang open files without it unless the player has turned long paths on.
#define WIN_PATH_MAX 259
// The longest launcher folder the install takes. The deepest path an install makes is the folder, then
// /toolchain/<id 16>.partial/ (36 characters) and the toolchain's deepest file (118 for the 07c1e954 toolchain), so
// 105 would fit; 100 leaves room for a few more characters in later toolchains.
#define INSTALL_DIR_MAX 100

// ---- util.c: strings, files, SHA-256, JSON, zip

typedef struct {
    char *s;
    size_t n, cap;
} Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_printf(Buf *b, const char *fmt, ...);
void buf_free(Buf *b);

size_t str_copy(char *dst, size_t cap, const char *src);
void path_join(char *dst, size_t cap, const char *a, const char *b);   // a + "/" + b
size_t utf16_len(const char *utf8);                                     // the length Windows counts for a path
int version_cmp(const char *a, const char *b);                          // dotted numbers, an optional leading v

int file_exists(const char *path);
int dir_exists(const char *path);
int mkdirs(const char *path);                // every missing parent too; 0 on success
int remove_tree(const char *path);           // a file or a whole directory; 0 when it is gone
int copy_file(const char *from, const char *to);
int write_file(const char *path, const void *data, size_t n);
int write_file_atomic(const char *path, const void *data, size_t n);   // path.tmp, then renamed over path
char *read_file(const char *path, size_t *n);                         // NUL-terminated; free()
// Makes dst a copy of src, rewriting only files whose content differs and deleting files src does not have (except
// __pycache__/). *changed counts the files written or removed.
int sync_tree(const char *src, const char *dst, int *changed);
int copy_tree(const char *src, const char *dst);

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    size_t fill;
} Sha256;
void sha256_init(Sha256 *s);
void sha256_update(Sha256 *s, const void *p, size_t n);
void sha256_hex(Sha256 *s, char out[65]);
int sha256_file(const char *path, char out[65]);

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;
typedef struct Json Json;
struct Json {
    JType type;
    char *key;    // member name inside an object
    char *str;    // J_STR
    double num;   // J_NUM, J_BOOL
    Json *child;  // first element or member
    Json *next;   // next sibling
};
Json *json_parse(const char *text);   // NULL when malformed
void json_free(Json *j);
Json *json_get(const Json *obj, const char *key);
const char *json_str(const Json *obj, const char *key);   // NULL unless a string

// Unpacks a zip archive (stored or deflate, no zip64) into dir. Refuses names that leave dir. progress(done, total)
// gets the uncompressed bytes written so far.
int unzip(const char *zip, const char *dir, void (*progress)(uint64_t, uint64_t), char *err, size_t errcap);

// ---- settings.c: launcher.toml

typedef struct {
    char base[PATH_CAP];
    char updates[MAX_UPDATES][PATH_CAP];
    int update_count;
    char keys[PATH_CAP];
    char api[256];
    char repo[128];
    char dlss[8];          // "yes" once the player has downloaded DLSS (main.c ask_dlss): fetched again if missing
    char dlss_url[512];    // where nvngx_dlss.dll comes from; empty: DLSS_URL (tests point it at a local server)
} Settings;
void settings_load(Settings *s, const char *path);
int settings_save(const Settings *s, const char *path);

// ---- plat_win.c, plat_linux.c: what SDL does not give

void plat_init(void);                                       // the job that ends our children with us
uint64_t plat_free_disk(const char *path);                  // bytes free for the caller on path's volume
uint64_t plat_avail_memory(void);                           // physical memory free now
uint64_t plat_total_memory(void);
int plat_ngx_core(void);                                    // NVIDIA's driver has its NGX core (DLSS can run)
int plat_rename(const char *from, const char *to);          // replaces to; 0 on success
int plat_make_executable(const char *path);                 // Linux: mode 0755 (a copy loses it); 0 on success
// HTTP(S) GET. sink gets each piece of the body; it returns 0 to go on. Returns the HTTP status, or -1 with err set.
typedef int (*HttpSink)(void *ctx, const void *p, size_t n, uint64_t total);
int plat_http_get(const char *url, const char *accept, HttpSink sink, void *ctx, char *err, size_t errcap);
// Starts a program outside our job (it outlives the launcher). wait: block and return its exit code.
int plat_spawn_detached(const char *exe, const char *const *args, const char *cwd, int wait, long long *exit_code);
// Starts a console program inside our job (Linux: its own process group, ended with us) with no console window (its own children share that hidden console), stdin
// empty and stdout and stderr together on a pipe. env: "NAME=value" entries that replace ours, NULL-ended. NULL on
// failure, with err set.
typedef struct PlatProc PlatProc;
PlatProc *plat_run_piped(const char *const *argv, const char *cwd, const char *const *env, char *err, size_t errcap);
long plat_proc_read(PlatProc *p, char *buf, size_t cap);    // bytes read, 0 when none are ready yet, -1 at the end
long long plat_proc_wait(PlatProc *p);                      // waits, frees p and returns the exit code
void plat_open_folder(const char *path);
unsigned long plat_pid(void);
int plat_wait_pid(unsigned long pid, unsigned ms);           // 0 once that process has ended (or is not there)
#include <stdio.h>
FILE *plat_fopen_shared(const char *path, const char *mode);   // others may read and rename it meanwhile

// ---- tasks.c: install, update, play

typedef enum { TASK_NONE, TASK_INSTALL, TASK_UPDATE, TASK_CHECK, TASK_PLAY, TASK_DLSS, TASK_SCAN, TASK_MOD } TaskKind;

// What the chosen game files hold (tasks.c scan_files). FILES_WRONG: read, without the version Pluckomp builds.
typedef enum { FILES_UNKNOWN, FILES_RIGHT, FILES_WRONG, FILES_UNREADABLE } FilesState;

#define LOG_LINES 200
typedef struct {
    SDL_Mutex *mu;
    TaskKind running;
    char step[160];
    int step_i, step_n;
    float frac;                // within the step, 0..1; < 0 when unknown
    char lines[LOG_LINES][200];
    int line_head, line_count;
    int failed;
    char error[2048];
    char notice[512];
    char latest[64];           // newest release seen by the last check
    int update_available;
    int restart;               // the launcher was replaced: start the new one and quit
    char target[32];           // the game version Pluckomp builds, as "2.0.1"
    char game[32];             // the version of the installed game, empty when none is installed
    int outdated;              // a game is installed and it is not the target
    FilesState files;
    char files_text[200];      // what the last look at the chosen files found, for the player
} Status;

extern Status g_status;
extern char g_dir[PATH_CAP];       // the launcher's folder, no trailing separator
extern Settings g_settings;
extern char g_settings_path[PATH_CAP];
extern char g_version[64];         // the version in use (current.txt), may differ from PLUCKOMP_VERSION briefly
extern const char *g_game_args[32];   // extra arguments for the game (after -- on our command line)

void tasks_startup(void);           // finish a journal, clean up, read current.txt
int tasks_installed(void);          // game/GAME_EXE is there
int tasks_game_has_mods(void);      // the installed game was built with mod support: Play may pass --mods
int dlss_wanted(void);              // the player said yes to DLSS and the driver can run it
int tasks_can_scan(void);           // files are chosen and the toolchain that reads them is there
int task_start(TaskKind kind);      // on a thread; 0 when started
int task_run(TaskKind kind);        // on this thread; 0 on success
void task_wait(void);
void ui_log(const char *fmt, ...);  // a line in the window's log, logs/launcher.log and the task log
void launcher_log(const char *fmt, ...);
int relaunch(void);                 // start LAUNCHER_EXE from g_dir

// ---- art.c: the window's art and icons, painted at start (no image files)

enum {
    ICON_PLAY, ICON_SPROUT, ICON_FOLDER, ICON_GEAR, ICON_REFRESH, ICON_DOWNLOAD, ICON_CHECK, ICON_LEFT, ICON_RIGHT,
    ICON_CLOSE, ICON_ALERT, ICON_INFO, ICON_KEY, ICON_CART, ICON_LAYERS, ICON_BACK,
    ICON_UP, ICON_DOWN,
};
// The garden scene, w x h pixels at s pixels per logical unit (the window is 1280 x 720 units).
SDL_Texture *art_background(SDL_Renderer *ren, int w, int h, float s);
SDL_Texture *art_icon(SDL_Renderer *ren, int icon, int size);   // a white mask, size pixels square

// ---- draw.c: anti-aliased shapes and Baloo 2 text over the renderer, in logical units

void draw_init(SDL_Renderer *r);
void draw_set_scale(float px);   // pixels per logical unit; shapes and glyphs are made again at the new size
float draw_scale(void);
void draw_rect(SDL_FRect r, SDL_Color c);
void draw_grad(SDL_FRect r, SDL_Color top, SDL_Color bottom);
void draw_rrect(SDL_FRect r, float radius, SDL_Color c);
void draw_rrect_grad(SDL_FRect r, float radius, SDL_Color top, SDL_Color bottom);
void draw_rrect_line(SDL_FRect r, float radius, float width, SDL_Color c);
void draw_shadow(SDL_FRect r, float radius, float blur, float dy, SDL_Color c);
void draw_circle(float cx, float cy, float radius, SDL_Color c);
void draw_icon(int icon, float cx, float cy, float size, SDL_Color c);
float text_width(float size, const char *s);
float text_draw(float x, float baseline, float size, SDL_Color c, const char *s);   // returns the x after it
float text_base(float cy, float size);                                             // the baseline centring caps on cy
void text_center(float cx, float cy, float size, SDL_Color c, const char *s);
void text_right(float rx, float cy, float size, SDL_Color c, const char *s);
const char *text_fit(float size, const char *s, float max_w, int keep_end, char *buf, size_t cap);
int text_wrap(float x, float baseline, float max_w, float size, float line_h, SDL_Color c, const char *s, int max_lines,
              int draw);

// ---- mods.c: the mods folder and profile/mods.txt on the Mods page. All but mods_add_queued: the window's thread

void mods_refresh(void);                  // reads both again
const ModList *mods_list(void);
int mods_switch(int i, int on);           // one mod, or all of them with i < 0; saved at once, 0 on success
int mods_move(int i, int d);              // up (-1) or down (1); the same
void mods_queue(const char *path);        // a .zip, folder or .pak to add with TASK_MOD; any thread
int mods_waiting(void);                   // how many are queued
// TASK_MOD: adds what is queued. added: their names; err: a line for each that was not, whose number it returns.
int mods_add_queued(void (*progress)(uint64_t, uint64_t), char *added, size_t acap, char *err, size_t ecap);

// ---- prefs.c: the game's PC settings (profile/settings.ini) on the Settings page; t is a tab, r a row of it

void prefs_load(void);   // reads settings.ini again; changes not applied stay
int prefs_tabs(void);
const char *prefs_tab_name(int t);
int prefs_rows(int t);
const char *prefs_label(int t, int r);
const char *prefs_help(int t, int r, char *buf, size_t cap);
const char *prefs_value(int t, int r, char *buf, size_t cap);
void prefs_position(int t, int r, int *i, int *n);
const char *prefs_unused(int t, int r);   // why the row does nothing with the values shown, else NULL
int prefs_pending(int t, int r);
int prefs_typing(int t, int r);           // the frame limit being typed, else 0
int prefs_is_fps(int t, int r);
void prefs_step(int t, int r, int d, int wrap);
void prefs_type(int t, int r, int digit); // digit < 0: backspace
void prefs_typing_done(void);
void prefs_reset_tab(int t);
int prefs_pending_count(void);
void prefs_discard(void);
int prefs_apply(void);                    // 1 when saved
const char *prefs_file_value(const char *name);   // name's value in settings.ini as last read, else NULL
