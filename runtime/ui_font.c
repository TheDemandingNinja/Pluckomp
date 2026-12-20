// The CPU panels' font (ui_font.h): a TrueType reader for the system's UI font (Segoe UI on Windows, Noto Sans,
// DejaVu Sans or Liberation Sans elsewhere), and a rasteriser that turns a glyph's outline into anti-aliased coverage.
//
// The reader takes the tables a glyph needs and nothing else: cmap (format 4 or 12) to find a character's glyph,
// hmtx for its advance, loca and glyf for its outline (simple and composite glyphs), head, maxp, hhea and OS/2 for the
// sizes. Fonts with CFF outlines are skipped. Text is not shaped, kerned or hinted; at the sizes the panels use (20 to
// 40 pixels an em) unhinted outlines read cleanly.
//
// The rasteriser accumulates each line's signed area into a buffer and sums it along the rows, which gives exact
// coverage of the outline per pixel (the accumulation rasteriser of font-rs, raster.rs, written again in C here).
// Curves are flattened to lines first.
//
// Without any of the fonts the 5x7 bitmap font of the first panels stands in: each of its pixels becomes a square of
// the outline, so it scales and blends like the real font.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "ui_font.h"

// ---- the bitmap font: 5x7 glyphs, a row per byte, the leftmost pixel in bit 4, one character every 6 pixels
static const struct { char c; uint8_t rows[7]; } bitmap_glyphs[] = {
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'a', {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}}, {'b', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}},
    {'c', {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}}, {'d', {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}},
    {'e', {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}}, {'f', {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}},
    {'g', {0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E}}, {'h', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'i', {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}}, {'j', {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}},
    {'k', {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}}, {'l', {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'m', {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}}, {'n', {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'o', {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}}, {'p', {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}},
    {'q', {0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01}}, {'r', {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}},
    {'s', {0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E}}, {'t', {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}},
    {'u', {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}}, {'v', {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'w', {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}}, {'x', {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}},
    {'y', {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}}, {'z', {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}}, {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {'/', {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}}, {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}}, {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
    {',', {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}}, {'\'', {0x0C, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}},
    {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}}, {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
    {';', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08}}, {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
    {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}}, {'@', {0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E}},
    {'#', {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}}, {'&', {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}},
    {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}}, {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
    {'*', {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}}, {'"', {0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00}},
    {'$', {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}}, {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}},
    {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}}, {'\\', {0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00}},
    {'~', {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}}, {'^', {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}},
    {'`', {0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00}}, {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
};
#define BITMAP_EM 10.0f   // the bitmap font's em in its pixels: capitals 7 high, so cap height 0.7 em like a real face

static const uint8_t *bitmap_glyph(uint32_t c) {
    for (size_t i = 0; i < sizeof bitmap_glyphs / sizeof *bitmap_glyphs; i++)
        if ((uint32_t)(uint8_t)bitmap_glyphs[i].c == c) return bitmap_glyphs[i].rows;
    return NULL;
}

// ---- the TrueType faces
typedef struct {
    uint8_t *data;
    uint32_t size, glyf, loca, hmtx, cmap;   // cmap: the chosen subtable
    int cmap_fmt, upem, loca_long, glyphs, hmetrics;
    float cap;                               // capital height in ems
} Face;

static Face faces[UI_FACES];
static int have_ttf;   // faces[UI_FACE_REGULAR] holds a TrueType face; faces[UI_FACE_BOLD] may repeat it
static volatile int32_t loaded;
static PlatMutex load_lock = PLAT_MUTEX_INIT;

static uint32_t u8(const Face *f, uint32_t o) { return o < f->size ? f->data[o] : 0; }
static uint32_t u16(const Face *f, uint32_t o) { return u8(f, o) << 8 | u8(f, o + 1); }
static int32_t s16(const Face *f, uint32_t o) { return (int16_t)u16(f, o); }
static uint32_t u32(const Face *f, uint32_t o) { return u16(f, o) << 16 | u16(f, o + 2); }

// The offset of table tag in the font at base (a TrueType Collection's first font), 0 when it has none
static uint32_t table(const Face *f, uint32_t base, const char *tag) {
    uint32_t want = (uint32_t)tag[0] << 24 | (uint32_t)tag[1] << 16 | (uint32_t)tag[2] << 8 | (uint32_t)tag[3];
    uint32_t n = u16(f, base + 4);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t r = base + 12 + 16 * i;
        if (u32(f, r) == want) return u32(f, r + 8) < f->size ? u32(f, r + 8) : 0;
    }
    return 0;
}

static uint32_t glyph_index(const Face *f, uint32_t cp) {
    uint32_t t = f->cmap;
    if (f->cmap_fmt == 12) {
        uint32_t n = u32(f, t + 12);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t g = t + 16 + 12 * i, start = u32(f, g), end = u32(f, g + 4);
            if (cp >= start && cp <= end) return u32(f, g + 8) + (cp - start);
        }
        return 0;
    }
    if (cp > 0xffff) return 0;
    uint32_t segs2 = u16(f, t + 6), ends = t + 14, starts = ends + segs2 + 2, deltas = starts + segs2,
             ranges = deltas + segs2;
    for (uint32_t i = 0; i < segs2; i += 2) {
        if (u16(f, ends + i) < cp) continue;
        uint32_t start = u16(f, starts + i), delta = u16(f, deltas + i), ro = u16(f, ranges + i);
        if (cp < start) return 0;
        if (!ro) return (cp + delta) & 0xffff;
        uint32_t g = u16(f, ranges + i + ro + 2 * (cp - start));
        return g ? (g + delta) & 0xffff : 0;
    }
    return 0;
}

static int face_open(Face *f, const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *data = n > 12 && n < (64l << 20) ? malloc((size_t)n) : NULL;
    int ok = data && fread(data, 1, (size_t)n, fp) == (size_t)n;
    fclose(fp);
    if (!ok) { free(data); return 0; }
    Face t = {data, (uint32_t)n};
    uint32_t base = u32(&t, 0) == 0x74746366 ? u32(&t, 12) : 0;   // 'ttcf': the collection's first font
    uint32_t tag = u32(&t, base);
    uint32_t head = table(&t, base, "head"), maxp = table(&t, base, "maxp"), hhea = table(&t, base, "hhea"),
             cmap = table(&t, base, "cmap"), os2 = table(&t, base, "OS/2");
    t.glyf = table(&t, base, "glyf");
    t.loca = table(&t, base, "loca");
    t.hmtx = table(&t, base, "hmtx");
    if ((tag != 0x00010000 && tag != 0x74727565) || !head || !maxp || !hhea || !cmap || !t.glyf || !t.loca || !t.hmtx) {
        free(data);   // CFF outlines ('OTTO') or tables missing
        return 0;
    }
    t.upem = (int)u16(&t, head + 18);
    t.loca_long = s16(&t, head + 50) != 0;
    t.glyphs = (int)u16(&t, maxp + 4);
    t.hmetrics = (int)u16(&t, hhea + 34);
    // A Unicode subtable: Windows full repertoire (format 12), Windows BMP or Unicode (format 4 or 12)
    int best = 0;
    for (uint32_t i = 0, n2 = u16(&t, cmap + 2); i < n2; i++) {
        uint32_t r = cmap + 4 + 8 * i, plat = u16(&t, r), enc = u16(&t, r + 2), sub = cmap + u32(&t, r + 4);
        int fmt = (int)u16(&t, sub), rank = 0;
        if (fmt == 12 && (plat == 3 && enc == 10)) rank = 4;
        else if (fmt == 12 && plat == 0) rank = 3;
        else if (fmt == 4 && plat == 3 && enc == 1) rank = 2;
        else if (fmt == 4 && plat == 0) rank = 1;
        if (rank > best) best = rank, t.cmap = sub, t.cmap_fmt = fmt;
    }
    if (!best || t.upem < 16 || !t.hmetrics || !t.glyphs) { free(data); return 0; }
    // The capital height: OS/2 sCapHeight (version 2 on), else the top of 'H'
    int cap = os2 && u16(&t, os2) >= 2 ? s16(&t, os2 + 88) : 0;
    if (cap <= 0) {
        uint32_t g = glyph_index(&t, 'H'), o = t.loca_long ? u32(&t, t.loca + 4 * g) : u16(&t, t.loca + 2 * g) * 2;
        cap = s16(&t, t.glyf + o + 8);
    }
    t.cap = cap > 0 ? (float)cap / (float)t.upem : 0.7f;
    *f = t;
    return 1;
}

// The first of paths that opens, into face
static int face_find(Face *f, const char *const *paths, int n) {
    for (int i = 0; i < n; i++) {
        char path[512];
#ifdef _WIN32
        const char *win = getenv("WINDIR");
        snprintf(path, sizeof path, "%s\\Fonts\\%s", win && *win ? win : "C:\\Windows", paths[i]);
#else
        snprintf(path, sizeof path, "%s", paths[i]);
#endif
        if (face_open(f, path)) return 1;
    }
    return 0;
}

int ui_font_load(void) {
    if (__atomic_load_n(&loaded, __ATOMIC_ACQUIRE)) return have_ttf;
    plat_mutex_lock(&load_lock);
    if (!loaded) {
#ifdef _WIN32
        static const char *const regular[] = {"segoeui.ttf", "arial.ttf"};
        static const char *const bold[] = {"seguisb.ttf", "segoeuib.ttf", "arialbd.ttf"};
#else
        static const char *const regular[] = {
            "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/google-noto/NotoSans-Regular.ttf", "/usr/share/fonts/opentype/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu/DejaVuSans.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
            "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
            "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"};
        static const char *const bold[] = {
            "/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf", "/usr/share/fonts/noto/NotoSans-SemiBold.ttf",
            "/usr/share/fonts/google-noto/NotoSans-SemiBold.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
            "/usr/share/fonts/noto/NotoSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
            "/usr/share/fonts/liberation-sans/LiberationSans-Bold.ttf",
            "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"};
#endif
        have_ttf = face_find(&faces[UI_FACE_REGULAR], regular, (int)(sizeof regular / sizeof *regular));
        if (have_ttf && !face_find(&faces[UI_FACE_BOLD], bold, (int)(sizeof bold / sizeof *bold)))
            faces[UI_FACE_BOLD] = faces[UI_FACE_REGULAR];
        __atomic_store_n(&loaded, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&load_lock);
    return have_ttf;
}

float ui_font_cap(int face) { return ui_font_load() ? faces[face].cap : 0.7f; }

float ui_font_advance(int face, uint32_t cp) {
    if (!ui_font_load()) return 6.0f / BITMAP_EM;
    const Face *f = &faces[face];
    uint32_t g = glyph_index(f, cp), m = g < (uint32_t)f->hmetrics ? g : (uint32_t)f->hmetrics - 1;
    return (float)u16(f, f->hmtx + 4 * m) / (float)f->upem;
}

int ui_font_has(uint32_t cp) {
    if (cp == ' ') return 1;
    return ui_font_load() ? glyph_index(&faces[UI_FACE_REGULAR], cp) != 0 : bitmap_glyph(cp) != NULL;
}

// ---- outlines: lines in pixels, y down, the pen at (0, 0) on the baseline
typedef struct { float x0, y0, x1, y1; } Line;
typedef struct {
    Line *v;
    int n, cap;
    float k, ox;              // font units to pixels, and the pen's phase
    float m[6];               // the current composite transform, in font units: x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5
} Outline;

static void add_line(Outline *o, float x0, float y0, float x1, float y1) {
    if (o->n == o->cap) {
        int cap = o->cap ? o->cap * 2 : 256;
        Line *v = realloc(o->v, (size_t)cap * sizeof *v);
        if (!v) return;
        o->v = v, o->cap = cap;
    }
    o->v[o->n++] = (Line){x0, y0, x1, y1};
}

// Font units (x, y) through the transform to pixels
static void to_px(const Outline *o, float x, float y, float *px, float *py) {
    float tx = o->m[0] * x + o->m[2] * y + o->m[4], ty = o->m[1] * x + o->m[3] * y + o->m[5];
    *px = tx * o->k + o->ox;
    *py = -ty * o->k;
}

static void add_font_line(Outline *o, float x0, float y0, float x1, float y1) {
    float a, b, c, d;
    to_px(o, x0, y0, &a, &b);
    to_px(o, x1, y1, &c, &d);
    add_line(o, a, b, c, d);
}

// The quadratic curve from (x0, y0) through control (cx, cy) to (x1, y1), in font units, as lines a tenth of a pixel
// from it at most
static void add_quad(Outline *o, float x0, float y0, float cx, float cy, float x1, float y1) {
    float ax, ay, bx, by, ex, ey;
    to_px(o, x0, y0, &ax, &ay);
    to_px(o, cx, cy, &bx, &by);
    to_px(o, x1, y1, &ex, &ey);
    float ddx = ax - 2 * bx + ex, ddy = ay - 2 * by + ey;
    int n = 1 + (int)sqrtf(sqrtf(ddx * ddx + ddy * ddy) * 1.25f);
    if (n > 24) n = 24;
    float px = ax, py = ay;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float qx = u * u * ax + 2 * u * t * bx + t * t * ex, qy = u * u * ay + 2 * u * t * by + t * t * ey;
        add_line(o, px, py, qx, qy);
        px = qx, py = qy;
    }
}

static uint32_t glyph_offset(const Face *f, uint32_t g, uint32_t *len) {
    if (g >= (uint32_t)f->glyphs) { *len = 0; return 0; }
    uint32_t a = f->loca_long ? u32(f, f->loca + 4 * g) : u16(f, f->loca + 2 * g) * 2;
    uint32_t b = f->loca_long ? u32(f, f->loca + 4 * g + 4) : u16(f, f->loca + 2 * g + 2) * 2;
    *len = b > a ? b - a : 0;
    return f->glyf + a;
}

#define MAX_POINTS 2048

static void outline_glyph(const Face *f, Outline *o, uint32_t g, int depth) {
    uint32_t len, p = glyph_offset(f, g, &len);
    if (len < 10 || p + len > f->size || depth > 8) return;
    int contours = s16(f, p);
    if (contours < 0) {   // composite: each part with its offset and scale
        uint32_t q = p + 10;
        float saved[6];
        memcpy(saved, o->m, sizeof saved);
        for (int more = 1; more && q + 4 <= p + len;) {
            uint32_t flags = u16(f, q), part = u16(f, q + 2);
            q += 4;
            float dx = 0, dy = 0, a = 1, b = 0, c = 0, d = 1;
            if (flags & 1) {   // ARG_1_AND_2_ARE_WORDS
                if (flags & 2) dx = (float)s16(f, q), dy = (float)s16(f, q + 2);
                q += 4;
            } else {
                if (flags & 2) dx = (float)(int8_t)u8(f, q), dy = (float)(int8_t)u8(f, q + 1);
                q += 2;
            }
            if (flags & 8) a = d = (float)s16(f, q) / 16384.0f, q += 2;   // WE_HAVE_A_SCALE
            else if (flags & 0x40) a = (float)s16(f, q) / 16384.0f, d = (float)s16(f, q + 2) / 16384.0f, q += 4;
            else if (flags & 0x80) {   // WE_HAVE_A_TWO_BY_TWO
                a = (float)s16(f, q) / 16384.0f, b = (float)s16(f, q + 2) / 16384.0f;
                c = (float)s16(f, q + 4) / 16384.0f, d = (float)s16(f, q + 6) / 16384.0f;
                q += 8;
            }
            // the part's transform after the parent's
            o->m[0] = saved[0] * a + saved[2] * b;
            o->m[1] = saved[1] * a + saved[3] * b;
            o->m[2] = saved[0] * c + saved[2] * d;
            o->m[3] = saved[1] * c + saved[3] * d;
            o->m[4] = saved[0] * dx + saved[2] * dy + saved[4];
            o->m[5] = saved[1] * dx + saved[3] * dy + saved[5];
            outline_glyph(f, o, part, depth + 1);
            more = (flags & 0x20) != 0;
        }
        memcpy(o->m, saved, sizeof saved);
        return;
    }
    if (!contours) return;
    int points = (int)u16(f, p + 10 + 2 * (uint32_t)(contours - 1)) + 1;
    if (points <= 0 || points > MAX_POINTS) return;
    static uint8_t fl[MAX_POINTS];
    static float xs[MAX_POINTS], ys[MAX_POINTS];
    uint32_t q = p + 10 + 2 * (uint32_t)contours;
    q += 2 + u16(f, q);   // the instructions
    for (int i = 0; i < points;) {
        uint8_t v = (uint8_t)u8(f, q++);
        int rep = v & 8 ? (int)u8(f, q++) : 0;
        for (int r = 0; r <= rep && i < points; r++) fl[i++] = v;
    }
    int x = 0, y = 0;
    for (int i = 0; i < points; i++) {
        if (fl[i] & 2) x += fl[i] & 16 ? (int)u8(f, q) : -(int)u8(f, q), q++;
        else if (!(fl[i] & 16)) x += s16(f, q), q += 2;
        xs[i] = (float)x;
    }
    for (int i = 0; i < points; i++) {
        if (fl[i] & 4) y += fl[i] & 32 ? (int)u8(f, q) : -(int)u8(f, q), q++;
        else if (!(fl[i] & 32)) y += s16(f, q), q += 2;
        ys[i] = (float)y;
    }
    // each contour: lines between points on the curve, curves through those off it (two in a row imply one on it
    // halfway between them)
    for (int c = 0, first = 0; c < contours; c++) {
        int last = (int)u16(f, p + 10 + 2 * (uint32_t)c);
        if (last >= points || last < first) break;
        int n = last - first + 1, start = 0;
        while (start < n && !(fl[first + start] & 1)) start++;
        float sx, sy;   // where the contour starts, on the curve
        if (start < n) sx = xs[first + start], sy = ys[first + start];
        else sx = (xs[first] + xs[first + (n > 1)]) / 2, sy = (ys[first] + ys[first + (n > 1)]) / 2, start = 0;
        float px = sx, py = sy, cx = 0, cy = 0;
        int ctrl = 0;
        for (int k = 1; k <= n; k++) {
            int i = first + (start + k) % n;
            float qx = xs[i], qy = ys[i];
            if (k == n) qx = sx, qy = sy;   // back to the start, which is on the curve
            if (fl[i] & 1 || k == n) {
                if (ctrl) add_quad(o, px, py, cx, cy, qx, qy);
                else add_font_line(o, px, py, qx, qy);
                px = qx, py = qy, ctrl = 0;
            } else {
                if (ctrl) {
                    float mx = (cx + qx) / 2, my = (cy + qy) / 2;
                    add_quad(o, px, py, cx, cy, mx, my);
                    px = mx, py = my;
                }
                cx = qx, cy = qy, ctrl = 1;
            }
        }
        first = last + 1;
    }
}

// The bitmap font's glyph c: a square per pixel, in units of BITMAP_EM to the em with the baseline under its last row
static void outline_bitmap(Outline *o, uint32_t c) {
    const uint8_t *rows = bitmap_glyph(c);
    if (!rows) return;
    for (int r = 0; r < 7; r++)
        for (int col = 0; col < 5; col++) {
            if (!(rows[r] & (0x10 >> col))) continue;
            float x0 = (float)col, x1 = x0 + 1, y0 = (float)(7 - r), y1 = y0 - 1;
            add_font_line(o, x0, y0, x1, y0);
            add_font_line(o, x1, y0, x1, y1);
            add_font_line(o, x1, y1, x0, y1);
            add_font_line(o, x0, y1, x0, y0);
        }
}

// ---- the rasteriser
// Adds line (x0, y0)-(x1, y1) to acc, rows of stride floats: in each pixel row it crosses, the signed area it leaves to
// its right in each pixel, as the difference from the pixel before (summed along the row later).
static void raster_line(float *acc, int stride, int h, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    float dir = 1;
    if (y0 > y1) {
        float t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        dir = -1;
    }
    float dxdy = (x1 - x0) / (y1 - y0), x = x0;
    if (y0 < 0) x -= y0 * dxdy, y0 = 0;
    if (y1 > (float)h) y1 = (float)h;
    for (int row = (int)y0; (float)row < y1; row++) {
        float top = (float)row > y0 ? (float)row : y0, bottom = (float)(row + 1) < y1 ? (float)(row + 1) : y1;
        float d = (bottom - top) * dir, xnext = x + (bottom - top) * dxdy;
        float a = x < xnext ? x : xnext, b = x < xnext ? xnext : x;
        if (a < 0) a = 0;
        if (b < 0) b = 0;
        float *line = acc + (size_t)row * stride;
        int ai = (int)a, bi = (int)ceilf(b);
        if (bi > stride - 2) bi = stride - 2;
        if (ai > bi) ai = bi;
        if (bi <= ai + 1) {   // within one pixel: split d by where the line's middle falls in it
            float mid = 0.5f * (a + b) - (float)ai;
            line[ai] += d - d * mid;
            line[ai + 1] += d * mid;
        } else {               // across pixels: a triangle in the first, a trapezoid step in each, one in the last
            float s = 1 / (b - a), fa = a - (float)ai, a0 = 0.5f * s * (1 - fa) * (1 - fa);
            float fb = b - (float)bi + 1, am = 0.5f * s * fb * fb;
            line[ai] += d * a0;
            if (bi == ai + 2) {
                line[ai + 1] += d * (1 - a0 - am);
            } else {
                float a1 = s * (1.5f - fa);
                line[ai + 1] += d * (a1 - a0);
                for (int i = ai + 2; i < bi - 1; i++) line[i] += d * s;
                float a2 = a1 + (float)(bi - ai - 3) * s;
                line[bi - 1] += d * (1 - a2 - am);
            }
            line[bi] += d * am;
        }
        x = xnext;
    }
}

// The outline's coverage into g (its bitmap allocated); 0 when it covers nothing
static int rasterise(const Outline *o, UiGlyph *g) {
    if (!o->n) return 0;
    float minx = o->v[0].x0, maxx = minx, miny = o->v[0].y0, maxy = miny;
    for (int i = 0; i < o->n; i++) {
        const Line *l = &o->v[i];
        minx = fminf(minx, fminf(l->x0, l->x1)), maxx = fmaxf(maxx, fmaxf(l->x0, l->x1));
        miny = fminf(miny, fminf(l->y0, l->y1)), maxy = fmaxf(maxy, fmaxf(l->y0, l->y1));
    }
    int left = (int)floorf(minx), top = (int)floorf(miny), w = (int)ceilf(maxx) - left + 1,
        h = (int)ceilf(maxy) - top + 1;
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024) return 0;
    int stride = w + 2;
    float *acc = calloc((size_t)stride * h + 1, sizeof *acc);
    uint8_t *cov = malloc((size_t)w * h);
    if (!acc || !cov) { free(acc); free(cov); return 0; }
    for (int i = 0; i < o->n; i++) {
        const Line *l = &o->v[i];
        raster_line(acc, stride, h, l->x0 - (float)left, l->y0 - (float)top, l->x1 - (float)left, l->y1 - (float)top);
    }
    for (int y = 0; y < h; y++) {
        float sum = 0;
        const float *line = acc + (size_t)y * stride;
        for (int x = 0; x < w; x++) {
            sum += line[x];
            float c = fabsf(sum);
            cov[(size_t)y * w + x] = (uint8_t)(c >= 1 ? 255 : c * 255 + 0.5f);
        }
    }
    free(acc);
    *g = (UiGlyph){w, h, left, top, cov};
    return 1;
}

// ---- the glyph cache: open addressing, emptied when three quarters full
typedef struct { uint32_t key0, key1; UiGlyph g; int used; } Slot;
#define CACHE_SLOTS 2048
static Slot cache[CACHE_SLOTS];
static int cache_used;

const UiGlyph *ui_font_glyph(int face, uint32_t cp, float em, int phase) {
    static const UiGlyph empty;
    int ttf = ui_font_load();
    uint32_t size = (uint32_t)(em * 8 + 0.5f);   // eighths of a pixel
    if (!size || size > 0xffffff) return &empty;
    uint32_t k0 = cp, k1 = size << 8 | (uint32_t)(phase & 3) << 1 | (uint32_t)(face & 1);
    uint32_t h = (k0 * 2654435761u ^ k1 * 2246822519u) & (CACHE_SLOTS - 1);
    for (;; h = (h + 1) & (CACHE_SLOTS - 1)) {
        if (!cache[h].used) break;
        if (cache[h].key0 == k0 && cache[h].key1 == k1) return &cache[h].g;
    }
    if (cache_used >= CACHE_SLOTS * 3 / 4) {
        for (int i = 0; i < CACHE_SLOTS; i++) free((void *)cache[i].g.cov);
        memset(cache, 0, sizeof cache);
        cache_used = 0;
        h = (k0 * 2654435761u ^ k1 * 2246822519u) & (CACHE_SLOTS - 1);
    }
    Outline o = {.k = (float)size / 8 / (ttf ? (float)faces[face].upem : BITMAP_EM), .ox = (float)(phase & 3) / 4,
                 .m = {1, 0, 0, 1, 0, 0}};
    if (ttf) outline_glyph(&faces[face], &o, glyph_index(&faces[face], cp), 0);
    else outline_bitmap(&o, cp);
    Slot *s = &cache[h];
    *s = (Slot){k0, k1, {0}, 1};
    rasterise(&o, &s->g);
    free(o.v);
    cache_used++;
    return &s->g;
}
