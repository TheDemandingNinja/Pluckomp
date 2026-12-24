// Strings, files, SHA-256, a small JSON reader and a zip reader for the launcher.
#include "launcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#ifndef _WIN32
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// ---- strings

void buf_add(Buf *b, const void *p, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->n + n + 1) cap *= 2;
        b->s = realloc(b->s, cap);
        b->cap = cap;
    }
    memcpy(b->s + b->n, p, n);
    b->n += n;
    b->s[b->n] = 0;
}

void buf_printf(Buf *b, const char *fmt, ...) {
    char tmp[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) buf_add(b, tmp, (size_t)n < sizeof tmp ? (size_t)n : sizeof tmp - 1);
}

void buf_free(Buf *b) {
    free(b->s);
    *b = (Buf){0};
}

size_t str_copy(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
    return n;
}

void path_join(char *dst, size_t cap, const char *a, const char *b) {
    char tmp[PATH_CAP * 2];
    size_t n = strlen(a);
    int sep = n && (a[n - 1] == '/' || a[n - 1] == '\\');
    snprintf(tmp, sizeof tmp, "%s%s%s", a, sep ? "" : "/", b);
    str_copy(dst, cap, tmp);
}

// UTF-16 code units in a UTF-8 string: one per lead byte, two for the four-byte sequences (surrogate pairs). Windows
// measures MAX_PATH in these, and a folder with accented letters has more bytes than units.
size_t utf16_len(const char *utf8) {
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)utf8; *p; p++) {
        if ((*p & 0xC0) == 0x80) continue;
        n += *p >= 0xF0 ? 2 : 1;
    }
    return n;
}

int version_cmp(const char *a, const char *b) {
    if (*a == 'v') a++;
    if (*b == 'v') b++;
    while (*a || *b) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
        if ((*a && (*a < '0' || *a > '9')) || (*b && (*b < '0' || *b > '9'))) return strcmp(a, b);
    }
    return 0;
}

// ---- files

int file_exists(const char *path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

int dir_exists(const char *path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

int mkdirs(const char *path) { return dir_exists(path) || SDL_CreateDirectory(path) ? 0 : -1; }

// Sets SDL's error to "<what> <path>: <SDL's current error>" and returns -1. SDL_SetError formats into the buffer that
// SDL_GetError returns, so the cause is copied out first; passing SDL_GetError() straight to SDL_SetError garbles it.
static int fail_path(const char *what, const char *path) {
    char cause[512];
    str_copy(cause, sizeof cause, SDL_GetError());
    SDL_SetError("%s %s: %s", what, path, cause);
    return -1;
}

typedef struct {
    char (*names)[PATH_CAP];
    int n, cap;
    bool ok;  // false when the folder could not be read; names then holds what was read before the failure
} NameList;

static SDL_EnumerationResult collect(void *ud, const char *dir, const char *name) {
    (void)dir;
    NameList *l = ud;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->names = realloc(l->names, sizeof *l->names * (size_t)l->cap);
    }
    str_copy(l->names[l->n++], PATH_CAP, name);
    return SDL_ENUM_CONTINUE;
}

static NameList list_dir(const char *path) {
    NameList l = {0};
    l.ok = SDL_EnumerateDirectory(path, collect, &l);
    return l;
}

int remove_tree(const char *path) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info)) return 0;
    if (info.type == SDL_PATHTYPE_DIRECTORY) {
        NameList l = list_dir(path);
        for (int i = 0; i < l.n; i++) {
            char sub[PATH_CAP];
            path_join(sub, sizeof sub, path, l.names[i]);
            remove_tree(sub);
        }
        free(l.names);
    }
    return SDL_RemovePath(path) ? 0 : -1;
}

// SDL_CopyFile, tried again a few times: a virus scanner may hold a file it has just seen being written.
static bool copy_retry(const char *from, const char *to) {
    for (int i = 0; i < 6; i++) {
        if (SDL_CopyFile(from, to)) return true;
        SDL_Delay(100u << i);
    }
    return false;
}

int copy_file(const char *from, const char *to) {
    char dir[PATH_CAP];
    str_copy(dir, sizeof dir, to);
    char *cut = strrchr(dir, '/'), *cut2 = strrchr(dir, '\\');
    if (cut2 > cut) cut = cut2;
    if (cut) {
        *cut = 0;
        mkdirs(dir);
    }
    return copy_retry(from, to) ? 0 : -1;
}

int write_file(const char *path, const void *data, size_t n) {
    SDL_IOStream *io = SDL_IOFromFile(path, "wb");
    if (!io) return -1;
    size_t w = SDL_WriteIO(io, data, n);
    bool ok = SDL_FlushIO(io);
    return SDL_CloseIO(io) && ok && w == n ? 0 : -1;
}

int write_file_atomic(const char *path, const void *data, size_t n) {
    char tmp[PATH_CAP + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (write_file(tmp, data, n)) return -1;
    return plat_rename(tmp, path);
}

char *read_file(const char *path, size_t *n) {
    size_t size = 0;
    char *data = SDL_LoadFile(path, &size);
    if (!data) return NULL;
    char *out = malloc(size + 1);   // SDL_LoadFile memory goes back through SDL_free; hand out malloc memory
    memcpy(out, data, size);
    out[size] = 0;
    SDL_free(data);
    if (n) *n = size;
    return out;
}

static int same_content(const char *a, const char *b) {
    SDL_PathInfo ia, ib;
    if (!SDL_GetPathInfo(a, &ia) || !SDL_GetPathInfo(b, &ib) || ib.type != SDL_PATHTYPE_FILE || ia.size != ib.size)
        return 0;
    size_t na, nb;
    char *da = read_file(a, &na), *db = read_file(b, &nb);
    int same = da && db && na == nb && !memcmp(da, db, na);
    free(da);
    free(db);
    return same;
}

// Copies a file with the time of the copy as its date, with copy_retry's tries. SDL_CopyFile keeps the source's date on
// Windows, and files that an unzip program took out of a release are dated 1980 (installer/make_release.py): older than
// the objects of the version before, so Ninja would keep those.
static bool copy_dated_now(const char *from, const char *to) {
    for (int i = 0; i < 6; i++) {
        size_t n;
        char *data = read_file(from, &n);
        bool ok = data && !write_file(to, data, n);
        free(data);
        if (ok) return true;
        SDL_Delay(100u << i);
    }
    return false;
}

// Every failure names the path it was on: the message ends up in the launcher's window and logs/task.log.
static int sync_dir(const char *src, const char *dst, int *changed) {
    if (mkdirs(dst)) return fail_path("cannot create", dst);
    int rc = 0;
    NameList l = list_dir(src);
    if (!l.ok) {
        free(l.names);
        return fail_path("cannot read", src);
    }
    for (int i = 0; i < l.n && !rc; i++) {
        char s[PATH_CAP], d[PATH_CAP];
        path_join(s, sizeof s, src, l.names[i]);
        path_join(d, sizeof d, dst, l.names[i]);
        if (dir_exists(s)) rc = sync_dir(s, d, changed);
        else if (!same_content(s, d)) {
            // Dated now, so Ninja sees the change even when the release's file is older than what was built before.
            if (!copy_dated_now(s, d)) rc = fail_path("cannot copy to", d);
            (*changed)++;
        }
    }
    free(l.names);
    if (rc) return rc;
    l = list_dir(dst);
    if (!l.ok) {
        free(l.names);
        return fail_path("cannot read", dst);
    }
    for (int i = 0; i < l.n && !rc; i++) {
        char s[PATH_CAP], d[PATH_CAP];
        path_join(s, sizeof s, src, l.names[i]);
        path_join(d, sizeof d, dst, l.names[i]);
        SDL_PathInfo info;
        if (!strcmp(l.names[i], "__pycache__") || SDL_GetPathInfo(s, &info)) continue;
        if (remove_tree(d)) rc = fail_path("cannot remove", d);
        (*changed)++;
    }
    free(l.names);
    return rc;
}

int sync_tree(const char *src, const char *dst, int *changed) {
    *changed = 0;
    return sync_dir(src, dst, changed);
}

int copy_tree(const char *src, const char *dst) {
    int changed;
    return sync_tree(src, dst, &changed);
}

// ---- SHA-256 (FIPS 180-4)

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
    0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
    0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
    0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(Sha256 *s, const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d, s->h[4] += e, s->h[5] += f, s->h[6] += g, s->h[7] += h;
}

void sha256_init(Sha256 *s) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, iv, sizeof iv);
    s->len = 0;
    s->fill = 0;
}

void sha256_update(Sha256 *s, const void *data, size_t n) {
    const uint8_t *p = data;
    s->len += n;
    while (n) {
        size_t take = 64 - s->fill < n ? 64 - s->fill : n;
        memcpy(s->buf + s->fill, p, take);
        s->fill += take, p += take, n -= take;
        if (s->fill == 64) {
            sha_block(s, s->buf);
            s->fill = 0;
        }
    }
}

void sha256_hex(Sha256 *s, char out[65]) {
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80, zero = 0, len[8];
    sha256_update(s, &pad, 1);
    while (s->fill != 56) sha256_update(s, &zero, 1);
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(s, len, 8);
    for (int i = 0; i < 8; i++) snprintf(out + 8 * i, 9, "%08x", s->h[i]);
}

int sha256_file(const char *path, char out[65]) {
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (!io) return -1;
    Sha256 s;
    sha256_init(&s);
    static char chunk[1 << 20];
    size_t n;
    while ((n = SDL_ReadIO(io, chunk, sizeof chunk)) > 0) sha256_update(&s, chunk, n);
    SDL_CloseIO(io);
    sha256_hex(&s, out);
    return 0;
}

// ---- JSON (RFC 8259), enough for the GitHub API and our own manifests

typedef struct {
    const char *p;
    int depth;
} JP;

static void skip_ws(JP *jp) {
    while (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\n' || *jp->p == '\r') jp->p++;
}

static void put_utf8(Buf *b, unsigned cp) {
    char u[4];
    int n;
    if (cp < 0x80) u[0] = (char)cp, n = 1;
    else if (cp < 0x800) u[0] = (char)(0xC0 | cp >> 6), u[1] = (char)(0x80 | (cp & 63)), n = 2;
    else if (cp < 0x10000)
        u[0] = (char)(0xE0 | cp >> 12), u[1] = (char)(0x80 | ((cp >> 6) & 63)), u[2] = (char)(0x80 | (cp & 63)), n = 3;
    else
        u[0] = (char)(0xF0 | cp >> 18), u[1] = (char)(0x80 | ((cp >> 12) & 63)), u[2] = (char)(0x80 | ((cp >> 6) & 63)),
        u[3] = (char)(0x80 | (cp & 63)), n = 4;
    buf_add(b, u, (size_t)n);
}

static char *parse_string(JP *jp) {
    if (*jp->p != '"') return NULL;
    jp->p++;
    Buf b = {0};
    buf_add(&b, "", 0);
    while (*jp->p && *jp->p != '"') {
        char c = *jp->p++;
        if (c != '\\') {
            buf_add(&b, &c, 1);
            continue;
        }
        c = *jp->p++;
        const char *map = "\"\"\\\\//b\bf\fn\nr\rt\t";
        const char *m = strchr(map, c);
        if (c && m && (m - map) % 2 == 0) {
            buf_add(&b, m + 1, 1);
        } else if (c == 'u') {
            unsigned cp = (unsigned)strtoul((char[5]){jp->p[0], jp->p[1], jp->p[2], jp->p[3], 0}, NULL, 16);
            jp->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && jp->p[0] == '\\' && jp->p[1] == 'u') {
                unsigned lo = (unsigned)strtoul((char[5]){jp->p[2], jp->p[3], jp->p[4], jp->p[5], 0}, NULL, 16);
                jp->p += 6;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            put_utf8(&b, cp);
        } else {
            free(b.s);
            return NULL;
        }
    }
    if (*jp->p != '"') {
        free(b.s);
        return NULL;
    }
    jp->p++;
    return b.s;
}

static Json *parse_value(JP *jp);

static Json *parse_items(JP *jp, Json *j, char close, int members) {
    jp->p++;
    skip_ws(jp);
    Json **tail = &j->child;
    if (*jp->p == close) {
        jp->p++;
        return j;
    }
    for (;;) {
        skip_ws(jp);
        char *key = NULL;
        if (members) {
            if (!(key = parse_string(jp))) return NULL;
            skip_ws(jp);
            if (*jp->p++ != ':') {
                free(key);
                return NULL;
            }
        }
        Json *v = parse_value(jp);
        if (!v) {
            free(key);
            return NULL;
        }
        v->key = key;
        *tail = v;
        tail = &v->next;
        skip_ws(jp);
        if (*jp->p == ',') {
            jp->p++;
            continue;
        }
        if (*jp->p == close) {
            jp->p++;
            return j;
        }
        return NULL;
    }
}

static Json *parse_value(JP *jp) {
    skip_ws(jp);
    if (++jp->depth > 64) return NULL;
    Json *j = calloc(1, sizeof *j), *ok = j;
    char c = *jp->p;
    if (c == '{') j->type = J_OBJ, ok = parse_items(jp, j, '}', 1);
    else if (c == '[') j->type = J_ARR, ok = parse_items(jp, j, ']', 0);
    else if (c == '"') j->type = J_STR, ok = (j->str = parse_string(jp)) ? j : NULL;
    else if (!strncmp(jp->p, "true", 4)) j->type = J_BOOL, j->num = 1, jp->p += 4;
    else if (!strncmp(jp->p, "false", 5)) j->type = J_BOOL, jp->p += 5;
    else if (!strncmp(jp->p, "null", 4)) j->type = J_NULL, jp->p += 4;
    else if (c == '-' || (c >= '0' && c <= '9')) {
        char *end;
        j->type = J_NUM;
        j->num = strtod(jp->p, &end);
        jp->p = end;
    } else ok = NULL;
    jp->depth--;
    if (!ok) {
        json_free(j);
        return NULL;
    }
    return j;
}

Json *json_parse(const char *text) {
    JP jp = {text, 0};
    Json *j = parse_value(&jp);
    return j;
}

void json_free(Json *j) {
    while (j) {
        Json *next = j->next;
        json_free(j->child);
        free(j->key);
        free(j->str);
        free(j);
        j = next;
    }
}

Json *json_get(const Json *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (Json *m = obj->child; m; m = m->next)
        if (m->key && !strcmp(m->key, key)) return m;
    return NULL;
}

const char *json_str(const Json *obj, const char *key) {
    Json *v = json_get(obj, key);
    return v && v->type == J_STR ? v->str : NULL;
}

// ---- zip (APPNOTE.TXT 6.3: end of central directory, central and local headers; stored and deflate entries)

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }

static int safe_name(const char *name) {
    if (!*name || name[0] == '/' || name[0] == '\\' || strchr(name, ':') || strchr(name, '\\')) return 0;
    for (const char *p = name; *p;) {
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == 2 && p[0] == '.' && p[1] == '.') return 0;
        p += n + (e ? 1 : 0);
        if (!e) break;
    }
    return 1;
}

#define ZERR(...) (snprintf(err, errcap, __VA_ARGS__), rc = -1)

#ifndef _WIN32
// A symbolic link entry (Unix mode S_IFLNK; its data is the target), unpacked as a file at path: replaced by the link.
// The Linux toolchain keeps its packages' links (installer/toolchain_linux.py). Only a relative target that stays
// inside the archive's folder is made, so no later entry can be written outside it through a link.
static int make_link(const char *path, const char *name, char *err, size_t errcap) {
    int rc = 0;
    size_t n = 0;
    char *to = read_file(path, &n);
    if (!to || !n || to[0] == '/' || strlen(to) != n) {
        free(to);
        return ZERR("refusing link %s", name);
    }
    // The depth of the link's folder inside the archive, then each part of the target.
    int depth = 0;
    for (const char *c = name; *c; c++)
        if (*c == '/') depth++;
    for (const char *p = to; *p && depth >= 0;) {
        const char *e = strchr(p, '/');
        size_t k = e ? (size_t)(e - p) : strlen(p);
        if (k == 2 && p[0] == '.' && p[1] == '.') depth--;
        else if (k && !(k == 1 && p[0] == '.')) depth++;
        p += k + (e ? 1 : 0);
        if (!e) break;
    }
    if (depth < 0) ZERR("refusing link %s -> %s: it leaves the folder", name, to);
    else if (unlink(path) || symlink(to, path)) ZERR("cannot make link %s: %s", path, strerror(errno));
    free(to);
    return rc;
}
#endif

int unzip(const char *zip, const char *dir, void (*progress)(uint64_t, uint64_t), char *err, size_t errcap) {
    int rc = 0;
    SDL_IOStream *io = SDL_IOFromFile(zip, "rb");
    if (!io) return ZERR("cannot open %s: %s", zip, SDL_GetError());
    Sint64 size = SDL_GetIOSize(io);
    size_t tail_n = size < 65557 ? (size_t)size : 65557;
    uint8_t *tail = malloc(tail_n), *eocd = NULL;
    SDL_SeekIO(io, size - (Sint64)tail_n, SDL_IO_SEEK_SET);
    if (SDL_ReadIO(io, tail, tail_n) != tail_n) tail_n = 0;
    for (size_t i = tail_n >= 22 ? tail_n - 22 : 0; tail_n >= 22; i--) {
        if (rd32(tail + i) == 0x06054b50) {
            eocd = tail + i;
            break;
        }
        if (!i) break;
    }
    uint8_t *cd = NULL;
    if (!eocd) {
        ZERR("%s is not a zip archive", zip);
        goto done;
    }
    uint32_t entries = rd16(eocd + 10), cd_size = rd32(eocd + 12), cd_off = rd32(eocd + 16);
    if (entries == 0xFFFF || cd_off == 0xFFFFFFFF) {
        ZERR("%s needs zip64, which the launcher does not read", zip);
        goto done;
    }
    cd = malloc(cd_size);
    SDL_SeekIO(io, cd_off, SDL_IO_SEEK_SET);
    if (SDL_ReadIO(io, cd, cd_size) != cd_size) {
        ZERR("%s: central directory cut short", zip);
        goto done;
    }
    uint64_t total = 0, done_bytes = 0;
    uint32_t longest = 0, longest_pos = 0;
    for (uint32_t i = 0, pos = 0; i < entries && pos + 46 <= cd_size; i++) {
        total += rd32(cd + pos + 24);
        uint32_t nlen = rd16(cd + pos + 28);
        if (nlen > longest && pos + 46 + nlen <= cd_size) longest = nlen, longest_pos = pos;
        pos += 46 + rd16(cd + pos + 28) + rd16(cd + pos + 30) + rd16(cd + pos + 32);
    }
    // Windows opens no file whose path is longer than WIN_PATH_MAX, so refuse before writing anything: an archive cut
    // off halfway says nothing about why. Issue 5 was a 65-character install folder, which put the toolchain's
    // deepest file at 261.
#ifdef _WIN32
    if (longest) {
        char name[PATH_CAP], target[PATH_CAP];
        uint32_t n = longest < sizeof name ? longest : (uint32_t)sizeof name - 1;
        memcpy(name, cd + longest_pos + 46, n);
        name[n] = 0;
        path_join(target, sizeof target, dir, name);
        size_t len = utf16_len(target);
        if (len > WIN_PATH_MAX) {
            ZERR("the folder is too deep for Windows: %s would be %zu characters long, and Windows allows %d. Move the "
                 "launcher's folder to a shorter path, such as C:\\Pluckomp, and try again",
                 target, len, WIN_PATH_MAX);
            goto done;
        }
    }
#else
    (void)longest_pos;
#endif
    static uint8_t in[1 << 16], out[1 << 16];
    for (uint32_t i = 0, pos = 0; i < entries && !rc; i++) {
        if (pos + 46 > cd_size || rd32(cd + pos) != 0x02014b50) {
            ZERR("%s: damaged central directory", zip);
            break;
        }
        const uint8_t *e = cd + pos;
        uint32_t method = rd16(e + 10), crc = rd32(e + 16), csize = rd32(e + 20), usize = rd32(e + 24);
        uint32_t nlen = rd16(e + 28), local = rd32(e + 42);
        char name[PATH_CAP];
        if (nlen >= sizeof name) {
            ZERR("%s: name too long", zip);
            break;
        }
        memcpy(name, e + 46, nlen);
        name[nlen] = 0;
        pos += 46 + nlen + rd16(e + 30) + rd16(e + 32);
        if (!safe_name(name)) {
            ZERR("%s: refusing entry %s", zip, name);
            break;
        }
        char target[PATH_CAP];
        path_join(target, sizeof target, dir, name);
        if (name[nlen - 1] == '/') {
            mkdirs(target);
            continue;
        }
        if (method != 0 && method != 8) {
            ZERR("%s: %s uses compression method %u", zip, name, method);
            break;
        }
        uint8_t lh[30];
        SDL_SeekIO(io, local, SDL_IO_SEEK_SET);
        if (SDL_ReadIO(io, lh, 30) != 30 || rd32(lh) != 0x04034b50) {
            ZERR("%s: damaged entry %s", zip, name);
            break;
        }
        SDL_SeekIO(io, local + 30 + rd16(lh + 26) + rd16(lh + 28), SDL_IO_SEEK_SET);
        char parent[PATH_CAP];
        str_copy(parent, sizeof parent, target);
        *strrchr(parent, '/') = 0;
        mkdirs(parent);
        SDL_IOStream *o = SDL_IOFromFile(target, "wb");
        if (!o) {
            ZERR("cannot write %s: %s", target, SDL_GetError());
            break;
        }
        z_stream z = {0};
        if (method == 8) inflateInit2(&z, -MAX_WBITS);
        uLong got_crc = crc32(0, NULL, 0);
        uint32_t left = csize, written = 0;
        int zrc = Z_OK;
        while (!rc && (left || (method == 8 && zrc != Z_STREAM_END))) {
            size_t take = left < sizeof in ? left : sizeof in;
            if (take && SDL_ReadIO(io, in, take) != take) {
                ZERR("%s: %s cut short", zip, name);
                break;
            }
            left -= (uint32_t)take;
            if (method == 0) {
                got_crc = crc32(got_crc, in, (uInt)take);
                if (SDL_WriteIO(o, in, take) != take) ZERR("cannot write %s (disk full?)", target);
                written += (uint32_t)take;
                continue;
            }
            z.next_in = in;
            z.avail_in = (uInt)take;
            do {
                z.next_out = out;
                z.avail_out = sizeof out;
                zrc = inflate(&z, Z_NO_FLUSH);
                // Z_BUF_ERROR is no damage: the last call used up the input just as it filled out, so this one had
                // nothing to do (issue 27). More input follows, or the check after this loop reports an entry that ends early.
                if (zrc != Z_OK && zrc != Z_STREAM_END && zrc != Z_BUF_ERROR) {
                    ZERR("%s: %s does not inflate", zip, name);
                    break;
                }
                size_t n = sizeof out - z.avail_out;
                got_crc = crc32(got_crc, out, (uInt)n);
                if (n && SDL_WriteIO(o, out, n) != n) ZERR("cannot write %s (disk full?)", target);
                written += (uint32_t)n;
            } while (!rc && z.avail_out == 0);
            if (!take && zrc != Z_STREAM_END && !rc) ZERR("%s: %s ends early", zip, name);
        }
        if (method == 8) inflateEnd(&z);
        if (!SDL_CloseIO(o) && !rc) ZERR("cannot write %s (disk full?)", target);
        if (!rc && (written != usize || got_crc != crc)) ZERR("%s: %s fails its CRC", zip, name);
#ifndef _WIN32
        // Unix mode bits, from an archive made on Unix (or saying so): links, and programs to keep executable.
        if (!rc && rd16(e + 4) >> 8 == 3) {
            unsigned mode = rd32(e + 38) >> 16;
            if ((mode & 0170000) == 0120000) rc = make_link(target, name, err, errcap);
            else if (mode & 0111 && chmod(target, 0755)) ZERR("cannot make %s executable", target);
        }
#endif
        done_bytes += usize;
        if (progress) progress(done_bytes, total);
    }
done:
    free(cd);
    free(tail);
    SDL_CloseIO(io);
    return rc;
}
