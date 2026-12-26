// Player mods: the scan of the mods folder, shared by the game and the launcher (mods_scan.h). One subfolder per mod
// and the places a mod keeps its files in follow TotK Recomp's runtime/mods.c (MIT, Copyright (c) 2026 Valiantsin
// Dzerakh); the containers, the checks and the state file are Pikmin 4's.
//
// A container the engine cannot read may stop the game, so each set is checked here first, against what Unreal Engine
// 4.26 reads: the pak footer's magic, version, encryption and compression names, and the .utoc's version, flags,
// compression names and sizes. The game has no key for encrypted paks and no Oodle.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mods_scan.h"

#define PAK_MAGIC 0x5a6f12e1u
#define PAK_VERSION 11             // the game's own pak
#define UTOC_VERSION 2             // the game's own .utoc
#define UTOC_PARTITIONS 3          // UE 4.27's, which only adds splitting the .ucas; unsplit, the game reads it as its own
#define UTOC_MAX (256u << 20)      // the game's is 11 MB
#define GAME_CONTAINER 0xeb02b5e9c5d79f4aull   // Carrot4-Switch.utoc's container id
#define PATH_MAX_LEN 4096
#define DEPTH_MAX 24

const char *const mods_pak_ext[PAK_PARTS] = {".pak", ".utoc", ".ucas"};

static void *grow(void *p, size_t n, size_t size) {   // room for element n of an array that doubles
    if (n & (n - 1)) return p;
    p = realloc(p, (n ? 2 * n : 1) * size);
    if (!p) abort();
    return p;
}

static char *dup(const char *s, size_t n) {
    char *p = malloc(n + 1);
    if (!p) abort();
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static int same_ci(const char *a, const char *b, size_t n) {   // ASCII case only, like the engine's own compares
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

static int ends_ci(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && same_ci(s + n - t, tail, t);
}

static int is_ci(const char *s, size_t n, const char *word) { return n == strlen(word) && same_ci(s, word, n); }

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

#define PROBLEM(m, ...) ((m)->problem[0] ? 0 : snprintf((m)->problem, sizeof (m)->problem, __VA_ARGS__))

// ---- the files of one mod

typedef struct {
    const ModsIo *io;
    Mod *m;
    char path[PATH_MAX_LEN];   // the folder being listed
    size_t root;               // where the path inside the mod starts in path
    int depth;
} Walk;

// Files the systems and archivers leave behind, which no mod means.
static int junk(const char *name) {
    static const char *const names[] = {"desktop.ini", "Thumbs.db", ".DS_Store", "__MACOSX"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (is_ci(name, strlen(name), names[i])) return 1;
    return !strncmp(name, "._", 2);
}

// A title id other than Pikmin 4's (the base game's, which mods use, or the update's) as a folder of rel.
static int other_title(const char *rel, char out[17]) {
    for (const char *p = rel; *p;) {
        size_t n = strcspn(p, "/"), hex = 0;
        while (hex < n && isxdigit((unsigned char)p[hex])) hex++;
        if (n == 16 && hex == 16 && p[0] == '0' && p[1] == '1' && !same_ci(p, "0100B7C00933A000", 16) &&
            !same_ci(p, "0100B7C00933A800", 16)) {
            memcpy(out, p, 16);
            out[16] = 0;
            return 1;
        }
        p += n + (p[n] == '/');
    }
    return 0;
}

// The path after the first folder of rel called name, or NULL.
static const char *after_folder(const char *rel, const char *name) {
    for (const char *p = rel;;) {
        size_t n = strcspn(p, "/");
        if (!p[n]) return NULL;
        if (is_ci(p, n, name)) return p + n + 1;
        p += n + 1;
    }
}

static int priority_of(const char *stem) {   // FPakPlatformFile::Mount's reading of a pak's name
    size_t n = strlen(stem);
    if (n < 2 || !same_ci(stem + n - 2, "_P", 2)) return 0;
    size_t end = n - 2, at = end;
    while (at && isdigit((unsigned char)stem[at - 1])) at--;
    return at < end && at && stem[at - 1] == '_' && end - at < 9 ? atoi(stem + at) + 1 : 1;
}

static void add_pak(Mod *m, int part, const char *path, const char *rel, uint64_t size) {
    size_t n = strlen(rel) - strlen(mods_pak_ext[part]);
    ModPak *p = NULL;
    for (int i = 0; i < m->npaks && !p; i++)
        if (strlen(m->paks[i].stem) == n && !memcmp(m->paks[i].stem, rel, n)) p = &m->paks[i];
    if (!p) {
        m->paks = grow(m->paks, (size_t)m->npaks, sizeof *m->paks);
        p = &m->paks[m->npaks++];
        memset(p, 0, sizeof *p);
        p->stem = dup(rel, n);
        p->priority = priority_of(p->stem);
    }
    if (p->path[part]) return;   // names that differ in the extension's case only
    p->path[part] = dup(path, strlen(path));
    p->size[part] = size;
}

static int walk_cb(const char *name, int folder, uint64_t size, void *ctx) {
    Walk *w = ctx;
    Mod *m = w->m;
    if (junk(name)) return 1;
    size_t was = strlen(w->path), n = strlen(name);
    if (was + 1 + n + 1 > sizeof w->path) return 1;
    w->path[was] = '/';
    memcpy(w->path + was + 1, name, n + 1);
    const char *rel = w->path + w->root;
    char title[17];
    if (folder) {
        if (other_title(rel, title)) PROBLEM(m, "It is made for another game (title %s).", title);
        else if (w->depth < DEPTH_MAX) {
            w->depth++;
            w->io->list(w->path, walk_cb, w);
            w->depth--;
        }
        w->path[was] = 0;
        return 1;
    }
    const char *in_romfs = after_folder(rel, "romfs"), *in_exefs = after_folder(rel, "exefs");
    int part = 0;
    while (part < PAK_PARTS && !ends_ci(name, mods_pak_ext[part])) part++;
    if (ends_ci(name, ".ips") || ends_ci(name, ".pchtxt") ||
        (in_exefs && (is_ci(name, n, "main") || is_ci(name, n, "sdk") || is_ci(name, n, "rtld") ||
                      (n >= 6 && same_ci(name, "subsdk", 6))))) {
        PROBLEM(m, "It changes the game's code (%s), which Pluckomp cannot do yet.", name);
    } else if (part < PAK_PARTS &&
               !(in_romfs && !strncmp(in_romfs, MODS_PAKS, sizeof MODS_PAKS - 1) &&
                 (!strncmp(in_romfs + sizeof MODS_PAKS - 1, "Carrot4-Switch.", 15) ||
                  !strncmp(in_romfs + sizeof MODS_PAKS - 1, "global.", 7)))) {
        add_pak(m, part, w->path, rel, size);
    } else if (in_romfs) {   // also a whole replacement of one of the game's own containers
        m->files = grow(m->files, (size_t)m->nfiles, sizeof *m->files);
        m->files[m->nfiles++] = (ModFile){dup(in_romfs, strlen(in_romfs)), dup(w->path, strlen(w->path)), size};
        m->bytes += size;
    }
    w->path[was] = 0;
    return 1;
}

// ---- the containers

// The names of compression methods, len bytes each: the first the game cannot read, or NULL.
static const char *bad_method(const uint8_t *p, uint32_t n, uint32_t len, char out[33]) {
    for (uint32_t i = 0; i < n; i++, p += len) {
        size_t k = 0;
        while (k < len && k < 32 && p[k]) k++;
        if (!k || is_ci((const char *)p, k, "Zlib") || is_ci((const char *)p, k, "Gzip") ||
            is_ci((const char *)p, k, "LZ4") || is_ci((const char *)p, k, "None"))
            continue;
        for (size_t j = 0; j < k; j++) out[j] = isprint(p[j]) ? (char)p[j] : '?';
        out[k] = 0;
        return out;
    }
    return NULL;
}

// The pak's footer. Its magic lies 44 bytes and five compression names (version 8 and later; version 8's first form
// had four) before the end, or 44 bytes alone; version 9 has one more byte. The byte before it says "encrypted".
static void check_pak(const ModsIo *io, Mod *m, const ModPak *p, const char *leaf) {
    static const int at[] = {204, 205, 172, 44};
    uint8_t end[256];
    uint64_t size = p->size[PAK_PAK];
    uint32_t n = size < sizeof end ? (uint32_t)size : (uint32_t)sizeof end;
    if (io->read(p->path[PAK_PAK], end, n, size - n) != n) {
        PROBLEM(m, "%s.pak cannot be read.", leaf);
        return;
    }
    for (size_t i = 0; i < sizeof at / sizeof *at; i++) {
        if (n < (uint32_t)at[i] + 1) continue;
        const uint8_t *f = end + n - at[i];
        if (rd32(f) != PAK_MAGIC) continue;
        uint32_t version = rd32(f + 4);
        uint64_t off = rd64(f + 8), len = rd64(f + 16);
        char method[33];
        if (version > PAK_VERSION)
            PROBLEM(m, "%s.pak is made for a newer Unreal Engine than the game's 4.26.", leaf);
        else if (f[-1])
            PROBLEM(m, "%s.pak is encrypted, and the game has no key for it.", leaf);
        else if (off > size || len > size - off)
            PROBLEM(m, "%s.pak is damaged or cut short.", leaf);
        else if (at[i] != 44 && bad_method(f + at[i] - (at[i] - 44) / 32 * 32, (uint32_t)(at[i] - 44) / 32, 32, method))
            PROBLEM(m, "%s.pak is compressed with %s, which the game cannot read.", leaf, method);
        return;
    }
    PROBLEM(m, "%s.pak is not an Unreal pak, or it is damaged or cut short.", leaf);
}

static int by_chunk(const void *a, const void *b) { return memcmp(a, b, 12); }

// FIoStoreTocHeader (version at 16, then from 20: header size, entries, compression blocks, a block entry's size,
// method names, a name's length; container id at 56, flags at 80), the chunk ids, 10 bytes per entry, the blocks and
// the method names. A block entry: its offset in the .ucas in 40 bits, then its size there in 24.
static void check_utoc(const ModsIo *io, Mod *m, ModPak *p, const char *leaf) {
    uint64_t size = p->size[PAK_UTOC];
    uint8_t *b = size >= 144 && size <= UTOC_MAX ? malloc((size_t)size) : NULL;
    if (!b || io->read(p->path[PAK_UTOC], b, (uint32_t)size, 0) != (int64_t)size ||
        memcmp(b, "-==--==--==--==-", 16)) {
        PROBLEM(m, "%s.utoc is not an Unreal container, or it is damaged.", leaf);
        free(b);
        return;
    }
    uint32_t head = rd32(b + 20), n = rd32(b + 24), blocks = rd32(b + 28), block_size = rd32(b + 32),
             methods = rd32(b + 36), method_len = rd32(b + 40);
    uint64_t ids = head, block_at = ids + 22ull * n, method_at = block_at + (uint64_t)blocks * block_size;
    char method[33];
    if (b[16] > UTOC_VERSION && (b[16] != UTOC_PARTITIONS || rd32(b + 52) > 1)) {
        PROBLEM(m, "%s.utoc is made for a newer Unreal Engine than the game's 4.26.", leaf);
    } else if (b[80] & 2) {
        PROBLEM(m, "%s.utoc is encrypted, and the game has no key for it.", leaf);
    } else if (block_size != 12 || method_len > 256 || methods > 64 ||
               method_at + (uint64_t)methods * method_len > size) {
        PROBLEM(m, "%s.utoc is damaged or cut short.", leaf);
    } else if (bad_method(b + method_at, methods, method_len, method)) {
        PROBLEM(m, "%s.utoc is compressed with %s, which the game cannot read.", leaf, method);
    } else {
        uint64_t end = 0;
        for (uint32_t i = 0; i < blocks; i++) {
            const uint8_t *e = b + block_at + 12ull * i;
            uint64_t stop = (rd64(e) & 0xffffffffffull) + (rd32(e + 5) & 0xffffff);
            if (stop > end) end = stop;
        }
        if (end > p->size[PAK_UCAS]) PROBLEM(m, "%s.ucas is damaged or cut short.", leaf);
        p->container = rd64(b + 56);
        p->chunks = malloc(12ull * n + 1);
        if (!p->chunks) abort();
        for (uint32_t i = 0; i < n; i++)
            if (b[ids + 12ull * i + 11] != 10)   // EIoChunkType::ContainerHeader: each container has its own
                memcpy(p->chunks + 12ull * p->nchunks++, b + ids + 12ull * i, 12);
        qsort(p->chunks, p->nchunks, 12, by_chunk);
    }
    free(b);
}

static int by_priority(const void *a, const void *b) {
    const ModPak *x = a, *y = b;
    return x->priority != y->priority ? (x->priority > y->priority) - (x->priority < y->priority)
                                      : strcmp(x->stem, y->stem);
}

static int by_rel(const void *a, const void *b) { return strcmp(((const ModFile *)a)->rel, ((const ModFile *)b)->rel); }

static void scan_mod(const ModsIo *io, const char *dir, Mod *m) {
    Walk w = {.io = io, .m = m};
    if (snprintf(w.path, sizeof w.path, "%s/%s", dir, m->name) >= (int)sizeof w.path) return;
    w.root = strlen(w.path) + 1;
    io->list(w.path, walk_cb, &w);
    if (m->nfiles) qsort(m->files, (size_t)m->nfiles, sizeof *m->files, by_rel);
    if (m->npaks) qsort(m->paks, (size_t)m->npaks, sizeof *m->paks, by_priority);
    for (int i = 0; i < m->npaks; i++) {
        ModPak *p = &m->paks[i];
        const char *leaf = strrchr(p->stem, '/');
        leaf = leaf ? leaf + 1 : p->stem;
        for (int k = 0; k < PAK_PARTS; k++) m->bytes += p->size[k];
        if (!p->path[PAK_PAK]) PROBLEM(m, "%s.pak is missing: its .utoc and .ucas do not load without it.", leaf);
        else if (!p->path[PAK_UTOC] != !p->path[PAK_UCAS])
            PROBLEM(m, "%s%s is missing.", leaf, mods_pak_ext[p->path[PAK_UTOC] ? PAK_UCAS : PAK_UTOC]);
        else {
            check_pak(io, m, p, leaf);
            if (p->path[PAK_UTOC]) check_utoc(io, m, p, leaf);
        }
    }
    if (!m->nfiles && !m->npaks) PROBLEM(m, "It has no romfs folder and no .pak files.");
}

// ---- the list and mods.txt

static int list_cb(const char *name, int folder, uint64_t size, void *ctx) {
    (void)size;
    ModList *l = ctx;
    // A name with a line break would break mods.txt; the launcher unpacks into a folder that starts with a dot.
    if (!folder || name[0] == '.' || junk(name) || strpbrk(name, "\r\n")) return 1;
    l->m = grow(l->m, (size_t)l->n, sizeof *l->m);
    memset(&l->m[l->n], 0, sizeof *l->m);
    l->m[l->n].on = 1;
    l->m[l->n++].name = dup(name, strlen(name));
    return 1;
}

static int by_name(const void *a, const void *b) { return strcmp(((const Mod *)a)->name, ((const Mod *)b)->name); }

// Lines "+ <name>" and "- <name>", the top mod first, and "mods = off". Folders it does not name are new: they stay
// on and above the others.
static void apply_state(ModList *l, const char *text) {
    Mod *named = calloc((size_t)l->n + 1, sizeof *named);
    if (!named) abort();
    int k = 0;
    if (!strncmp(text, "\xef\xbb\xbf", 3)) text += 3;
    for (const char *p = text; *p;) {
        size_t n = strcspn(p, "\n"), len = n;
        while (len && (p[len - 1] == '\r')) len--;
        if (len >= 4 && same_ci(p, "mods", 4)) {
            const char *v = p + 4;
            while (v < p + len && (*v == ' ' || *v == '=')) v++;
            if (is_ci(v, (size_t)(p + len - v), "off")) l->on = 0;
        } else if (len > 2 && (p[0] == '+' || p[0] == '-') && p[1] == ' ') {
            for (int i = 0; i < l->n; i++)
                if (l->m[i].name && strlen(l->m[i].name) == len - 2 && !memcmp(l->m[i].name, p + 2, len - 2)) {
                    named[k] = l->m[i];
                    named[k++].on = p[0] == '+';
                    l->m[i].name = NULL;   // moved
                    break;
                }
        }
        p += n + (p[n] == '\n');
    }
    int left = 0;
    for (int i = 0; i < l->n; i++)
        if (l->m[i].name) l->m[left++] = l->m[i];
    if (k) memcpy(l->m + left, named, (size_t)k * sizeof *named);
    free(named);
}

void mods_scan(ModList *l, const ModsIo *io, const char *dir, const char *state) {
    *l = (ModList){.on = 1};
    io->list(dir, list_cb, l);
    if (l->n) qsort(l->m, (size_t)l->n, sizeof *l->m, by_name);
    if (state) apply_state(l, state);
    for (int i = 0; i < l->n; i++) scan_mod(io, dir, &l->m[i]);
    mods_check(l);
}

char *mods_state(const ModList *l) {
    static const char head[] = "# Pluckomp's mods, the top one first: it wins what two mods both change.\n"
                               "# + is on, - is off. Mods this list does not name are on, above the others.\n";
    size_t n = sizeof head + 16;
    for (int i = 0; i < l->n; i++) n += strlen(l->m[i].name) + 3;
    char *s = malloc(n);
    if (!s) abort();
    size_t at = (size_t)snprintf(s, n, "%smods = %s\n", head, l->on ? "on" : "off");
    for (int i = 0; i < l->n; i++) at += (size_t)snprintf(s + at, n - at, "%c %s\n", l->m[i].on ? '+' : '-', l->m[i].name);
    return s;
}

int mods_active(const ModList *l, const Mod *m) { return l->on && m->on && !m->problem[0]; }

// ---- what two mods both change

static int shared_files(const Mod *a, const Mod *b) {
    int n = 0;
    for (int i = 0, j = 0; i < a->nfiles && j < b->nfiles;) {
        int c = strcmp(a->files[i].rel, b->files[j].rel);
        n += !c;
        if (c <= 0) i++;
        if (c >= 0) j++;
    }
    return n;
}

static int shared_chunks(const Mod *a, const Mod *b) {
    int n = 0;
    for (int x = 0; x < a->npaks; x++)
        for (int y = 0; y < b->npaks; y++) {
            const ModPak *p = &a->paks[x], *q = &b->paks[y];
            for (uint32_t i = 0, j = 0; i < p->nchunks && j < q->nchunks;) {
                int c = memcmp(p->chunks + 12ull * i, q->chunks + 12ull * j, 12);
                n += !c;
                if (c <= 0) i++;
                if (c >= 0) j++;
            }
        }
    return n;
}

static int same_container(const Mod *a, const Mod *b) {
    for (int x = 0; x < a->npaks; x++)
        for (int y = 0; y < b->npaks; y++)
            if (a->paks[x].path[PAK_UTOC] && b->paks[y].path[PAK_UTOC] && a->paks[x].container == b->paks[y].container)
                return 1;
    return 0;
}

static void note(Mod *m, int warn, const char *text) {
    size_t at = strlen(m->note);
    if (at + strlen(text) + 2 > sizeof m->note) return;   // the first ones say enough
    snprintf(m->note + at, sizeof m->note - at, "%s%s", at ? " " : "", text);
    m->warn |= warn;
}

void mods_check(ModList *l) {
    char s[400];
    for (int i = 0; i < l->n; i++) {
        Mod *m = &l->m[i];
        m->note[0] = 0, m->warn = 0;
        if (!mods_active(l, m)) continue;
        for (int k = 0; k < m->nfiles; k++)
            if (ends_ci(m->files[k].rel, ".pak") || ends_ci(m->files[k].rel, ".utoc") || ends_ci(m->files[k].rel, ".ucas")) {
                note(m, 1, "It replaces the game's own data files whole: it must be made for game version 2.0.1.");
                break;
            }
        for (int k = 0; k < m->npaks; k++)
            if (m->paks[k].path[PAK_UTOC] && m->paks[k].container == GAME_CONTAINER) {
                note(m, 1, "It uses the game's own container id, which may hide the game's data.");
                break;
            }
    }
    for (int i = 0; i < l->n; i++)
        for (int j = i + 1; j < l->n; j++) {
            Mod *a = &l->m[i], *b = &l->m[j];
            if (!mods_active(l, a) || !mods_active(l, b)) continue;
            int n = shared_files(a, b) + shared_chunks(a, b);
            if (n) {
                snprintf(s, sizeof s, "Wins over %.200s in %d file%s.", b->name, n, n == 1 ? "" : "s");
                note(a, 0, s);
                snprintf(s, sizeof s, "%.200s, higher in the list, replaces %d of its files.", a->name, n);
                note(b, 1, s);
            }
            if (same_container(a, b)) {
                snprintf(s, sizeof s, "It has the same container id as %.200s, so the game may load only one of them.", b->name);
                note(a, 1, s);
                snprintf(s, sizeof s, "It has the same container id as %.200s, so the game may load only one of them.", a->name);
                note(b, 1, s);
            }
        }
}

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x100000001b3ull;
    return h;
}

uint64_t mods_fingerprint(const ModList *l) {
    uint64_t h = 0xcbf29ce484222325ull;
    int any = 0;
    for (int i = 0; i < l->n; i++) {
        const Mod *m = &l->m[i];
        if (!mods_active(l, m)) continue;
        any = 1;
        h = fnv(h, m->name, strlen(m->name) + 1);
        for (int k = 0; k < m->nfiles; k++) {
            h = fnv(h, m->files[k].rel, strlen(m->files[k].rel) + 1);
            h = fnv(h, &m->files[k].size, 8);
        }
        for (int k = 0; k < m->npaks; k++) {
            h = fnv(h, m->paks[k].stem, strlen(m->paks[k].stem) + 1);
            h = fnv(h, m->paks[k].size, sizeof m->paks[k].size);
        }
    }
    return any ? h | 1 : 0;
}

void mods_free(ModList *l) {
    for (int i = 0; i < l->n; i++) {
        Mod *m = &l->m[i];
        for (int k = 0; k < m->nfiles; k++) free(m->files[k].rel), free(m->files[k].path);
        for (int k = 0; k < m->npaks; k++) {
            for (int j = 0; j < PAK_PARTS; j++) free(m->paks[k].path[j]);
            free(m->paks[k].stem);
            free(m->paks[k].chunks);
        }
        free(m->files);
        free(m->paks);
        free(m->name);
    }
    free(l->m);
    *l = (ModList){0};
}
