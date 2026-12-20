// The painting of the CPU panels (ui_paint.h), shared by menu.c, osk.c and fps_overlay.c: shapes with anti-aliased
// edges and round corners from their signed distance, and text from ui_font.c's glyphs, blended into the canvas with
// premultiplied alpha.
#include <math.h>
#include <string.h>

#include "ui_font.h"
#include "ui_paint.h"

float ui_panel_size(int pw, int ph, int sw, int sh, int *w, int *h) {
    float s = (float)sh / UI_SCALE_H, sx = (float)sw * 0.96f / (float)pw, sy = (float)sh * 0.96f / (float)ph;
    if (s > sx) s = sx;
    if (s > sy) s = sy;
    if (s < 0.75f) return 0;   // too small to read
    *w = (int)((float)pw * s);
    *h = (int)((float)ph * s);
    return (float)*w / (float)pw;
}

// c at a / 255 over pixel p
static inline void blend(const Canvas *cv, uint8_t *p, Rgb c, unsigned a) {
    if (!a) return;
    unsigned ia = 255 - a, c0 = cv->bgra ? c.b : c.r, c2 = cv->bgra ? c.r : c.b;
    p[0] = (uint8_t)((c0 * a + p[0] * ia + 127) / 255);
    p[1] = (uint8_t)((c.g * a + p[1] * ia + 127) / 255);
    p[2] = (uint8_t)((c2 * a + p[2] * ia + 127) / 255);
    p[3] = (uint8_t)((255 * a + p[3] * ia + 127) / 255);
}

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// ---- recording (ui_record): each call mixes what it would paint into *rec, FNV-1a, and paints nothing
static _Thread_local uint64_t *rec;

void ui_record(uint64_t *sig) { rec = sig; }

static void mix(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h = *rec;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull;
    *rec = h;
}

void ui_clear(const Canvas *cv) {
    if (rec) {
        mix("c", 1);
        return;
    }
    memset(cv->px, 0, (size_t)cv->w * cv->h * 4);
}

// The rounded box (x, y, w, h, r) in units, as pixels: its coverage at each pixel blended in, minus that of the box
// t pixels inside it when t > 0 (an outline). The distance to the edge only grows away from the box's middle, so each
// row is an edge run at either end around a run of whole pixels: the edges are measured pixel by pixel, the whole run
// is filled at once (an outline leaves it as it is).
static void shape(const Canvas *cv, float x, float y, float w, float h, float r, float t, Rgb c, float alpha) {
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (rec) {
        float args[7] = {x, y, w, h, r, t, alpha};
        mix("s", 1), mix(args, sizeof args), mix(&c, sizeof c);
        return;
    }
    float s = cv->scale, x0 = x * s, y0 = y * s, x1 = (x + w) * s, y1 = (y + h) * s;
    float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hx = (x1 - x0) / 2, hy = (y1 - y0) / 2, R = r * s;
    if (R > hx) R = hx;
    if (R > hy) R = hy;
    int px0 = (int)floorf(x0), py0 = (int)floorf(y0), px1 = (int)ceilf(x1), py1 = (int)ceilf(y1);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > cv->w) px1 = cv->w;
    if (py1 > cv->h) py1 = cv->h;
    float a255 = clamp01(alpha) * 255, whole = -0.5f - (t > 0 ? t : 0);   // d at or below whole: a whole pixel
    unsigned a = (unsigned)(a255 + 0.5f);
    uint8_t solid[4] = {cv->bgra ? c.b : c.r, c.g, cv->bgra ? c.r : c.b, 255};
    for (int py = py0; py < py1; py++) {
        float qy = fabsf((float)py + 0.5f - cy) - (hy - R);
        uint8_t *row = cv->px + ((size_t)py * cv->w) * 4;
        int lo = px0, hi = px1 - 1;
        for (int side = 0; side < 2; side++)
            for (;;) {
                int px = side ? hi : lo;
                if (lo > hi) break;
                float qx = fabsf((float)px + 0.5f - cx) - (hx - R), d;
                if (qx > 0 && qy > 0) d = sqrtf(qx * qx + qy * qy) - R;
                else d = (qx > qy ? qx : qy) - R;
                if (d <= whole) break;
                float cov = clamp01(0.5f - d);
                if (t > 0) cov -= clamp01(0.5f - (d + t));
                if (cov > 0) blend(cv, row + (size_t)px * 4, c, (unsigned)(cov * a255 + 0.5f));
                if (side) hi--;
                else lo++;
            }
        if (t > 0 || lo > hi) continue;
        if (a >= 255)
            for (int px = lo; px <= hi; px++) memcpy(row + (size_t)px * 4, solid, 4);
        else
            for (int px = lo; px <= hi; px++) blend(cv, row + (size_t)px * 4, c, a);
    }
}

void ui_fill(const Canvas *cv, float x, float y, float w, float h, Rgb c) { shape(cv, x, y, w, h, 0, 0, c, 1); }

void ui_round(const Canvas *cv, float x, float y, float w, float h, float r, Rgb c, float alpha) {
    shape(cv, x, y, w, h, r, 0, c, alpha);
}

void ui_round_line(const Canvas *cv, float x, float y, float w, float h, float r, float t, Rgb c, float alpha) {
    float tp = t * cv->scale;
    shape(cv, x, y, w, h, r, tp < 1 ? 1 : tp, c, alpha);   // never thinner than a pixel
}

// ---- text
static const struct { int face; float cap; } styles[] = {
    [UI_FONT_BODY] = {UI_FACE_REGULAR, 5.0f}, [UI_FONT_BOLD] = {UI_FACE_BOLD, 5.0f},
    [UI_FONT_TITLE] = {UI_FACE_BOLD, 6.2f},   [UI_FONT_SMALL] = {UI_FACE_REGULAR, 4.2f},
    [UI_FONT_SMALL_BOLD] = {UI_FACE_BOLD, 4.2f},
};

static float em_units(int font) { return styles[font].cap / ui_font_cap(styles[font].face); }

// The next character of UTF-8 text s, advancing s; a broken sequence is one character per byte
static uint32_t next_cp(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (more) {
        uint32_t v = c & (0x3f >> more);
        int i = 0;
        for (; i < more && (p[i] & 0xc0) == 0x80; i++) v = v << 6 | (p[i] & 0x3f);
        if (i == more) c = v, p += more;
    }
    *s = (const char *)p;
    return c;
}

float ui_text_wn(const char *s, int n, int font) {
    float w = 0;
    const char *end = s + n;
    while (*s && s < end) w += ui_font_advance(styles[font].face, next_cp(&s));
    return w * em_units(font);
}

float ui_text_wf(const char *s, int font) { return ui_text_wn(s, (int)strlen(s), font); }
int ui_text_w(const char *s) { return (int)ceilf(ui_text_wf(s, UI_FONT_BODY)); }

void ui_text_ex(const Canvas *cv, float x, float y, const char *s, Rgb c, int font) {
    if (rec) {
        float args[2] = {x, y};
        mix("t", 1), mix(args, sizeof args), mix(&c, sizeof c), mix(&font, sizeof font), mix(s, strlen(s) + 1);
        return;
    }
    int face = styles[font].face;
    float em = em_units(font) * cv->scale, pen = x * cv->scale;
    int base = (int)lroundf((y + 3.5f + styles[font].cap / 2) * cv->scale);
    while (*s) {
        uint32_t cp = next_cp(&s);
        float whole = floorf(pen);
        int phase = (int)((pen - whole) * 4) & 3;
        const UiGlyph *g = ui_font_glyph(face, cp, em, phase);
        int gx = (int)whole + g->left, gy = base + g->top;
        for (int row = 0; row < g->h; row++) {
            int py = gy + row;
            if (py < 0 || py >= cv->h) continue;
            const uint8_t *src = g->cov + (size_t)row * g->w;
            uint8_t *dst = cv->px + ((size_t)py * cv->w) * 4;
            for (int col = 0; col < g->w; col++) {
                int px = gx + col;
                if (px >= 0 && px < cv->w && src[col]) blend(cv, dst + (size_t)px * 4, c, src[col]);
            }
        }
        pen += ui_font_advance(face, cp) * em;
    }
}

void ui_text_at(const Canvas *cv, float x, float y, const char *s, Rgb c) { ui_text_ex(cv, x, y, s, c, UI_FONT_BODY); }

void ui_text_c(const Canvas *cv, float x, float w, float y, const char *s, Rgb c, int font) {
    ui_text_ex(cv, x + (w - ui_text_wf(s, font)) / 2, y, s, c, font);
}

int ui_has_glyph(char c) { return ui_font_has((uint8_t)c); }
