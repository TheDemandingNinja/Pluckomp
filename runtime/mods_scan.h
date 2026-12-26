// Player mods: what is in the mods folder, which of it the game can use, and the player's order and switches
// (mods_scan.c). The game (runtime/mods.c) and the launcher (installer/src/mods.c) both compile it, so the launcher
// shows what the game will do. It reads files only through ModsIo and keeps no state of its own. docs/mods.md is the
// player's side of it.
//
// One folder per mod. In it, wherever they lie:
//   .../romfs/<path>           a loose file: replaces the game's file at that path, or adds one
//   *.pak, with *.utoc/*.ucas  an Unreal container set, which the game's own pak loader mounts over its data
//   exefs/, *.ips, *.pchtxt    code: not supported, the whole mod stays off
#pragma once
#include <stddef.h>
#include <stdint.h>

#define MODS_PAKS "Carrot4/Content/Paks/"   // where the game looks for its paks, in the RomFS

typedef struct {
    // cb(name, is a folder, size, ctx) for each file and folder of dir; cb returns 0 to stop
    void (*list)(const char *dir, int (*cb)(const char *name, int folder, uint64_t size, void *ctx), void *ctx);
    int64_t (*read)(const char *path, void *buf, uint32_t n, uint64_t off);   // bytes read, -1 on an error
} ModsIo;

typedef struct { char *rel, *path; uint64_t size; } ModFile;   // its RomFS path, its host path

enum { PAK_PAK, PAK_UTOC, PAK_UCAS, PAK_PARTS };
extern const char *const mods_pak_ext[PAK_PARTS];   // ".pak", ...
typedef struct {
    char *path[PAK_PARTS];      // host paths; NULL: the set has no such file
    uint64_t size[PAK_PARTS];
    char *stem;                 // its path in the mod without the extension
    int priority;               // what Unreal gives the name: 0 without _P, 1 for _P, n + 1 for _<n>_P
    uint64_t container;         // the .utoc's container id
    uint8_t *chunks;            // its chunk ids, 12 bytes each, sorted; the container header's left out
    uint32_t nchunks;
} ModPak;

typedef struct {
    char *name;                 // the folder's name, UTF-8
    int on;                     // the player's switch
    char problem[256];          // why the game cannot use it: it stays off. "" none
    char note[512];             // what else to know (mods_check): what it overrides, warnings. "" none
    int warn;                   // note holds a warning
    ModFile *files;
    int nfiles;
    ModPak *paks;               // lowest first
    int npaks;
    uint64_t bytes;             // of all the files used
} Mod;

typedef struct {
    Mod *m;                     // the top one first: it wins what two mods both change
    int n;
    int on;                     // the switch over all mods
} ModList;

// The mods in dir, ordered and switched by state (the text of mods.txt, NULL when there is none).
void mods_scan(ModList *l, const ModsIo *io, const char *dir, const char *state);
void mods_check(ModList *l);                          // the notes again, after a switch or the order changed
int mods_active(const ModList *l, const Mod *m);      // the game uses it
char *mods_state(const ModList *l);                   // mods.txt's text; free()
uint64_t mods_fingerprint(const ModList *l);          // names the active mods and their files; 0 when none is active
void mods_free(ModList *l);
