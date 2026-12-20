// The launcher's drawing (launcher.h, draw.c): anti-aliased rounded rectangles, outlines and soft shadows, icons and
// TrueType text, all over SDL's renderer in the window's logical units.
//
// SDL draws triangles without anti-aliasing, so every curved edge comes from a texture: a rounded square whose corners
// are computed with coverage at the screen's own pixel size, stretched as nine slices over the rectangle (the corners
// 1:1, the edges and middle stretched). Text is Baloo 2 (installer/fonts/, SIL Open Font License), rasterised with
// stb_truetype into one glyph atlas at the pixel size it is shown at, so it stays sharp on a high-DPI screen where a
// logical unit is more than one pixel.
#include "launcher.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/stb_truetype.h"
#pragma clang diagnostic pop

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
static const unsigned char font_ttf[] = {
#embed "../fonts/Baloo2-SemiBold.ttf"
};
#pragma clang diagnostic pop

static SDL_Renderer *R;
static float PX = 1;   // pixels per logical unit

// ---- shape textures: a rounded square, an outline of one, or a blurred one, keyed by their pixel sizes

typedef struct {
    int radius, stroke, blur;   // pixels; stroke 0 fills
    int size;                   // the texture's side: 2 * (radius + blur) + 2
    SDL_Texture *tex;
} Shape;
#define SHAPES 96
static Shape shapes[SHAPES];
static int shape_n;

static float smooth01(float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

static Shape *shape(int radius, int stroke, int blur) {
    if (radius < 1) radius = 1;
    for (int i = 0; i < shape_n; i++)
        if (shapes[i].radius == radius && shapes[i].stroke == stroke && shapes[i].blur == blur) return &shapes[i];
    if (shape_n == SHAPES) {   // full: start again (a few textures a frame at worst)
        for (int i = 0; i < shape_n; i++) SDL_DestroyTexture(shapes[i].tex);
        shape_n = 0;
    }
    int c = radius + blur, size = 2 * c + 2;
    uint32_t *px = malloc((size_t)size * size * 4);
    if (!px) return NULL;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            // Distance from the pixel's centre to the rounded square's edge (negative inside). The square spans the
            // texture less the blur margin; its corner circles are centred c pixels in from each side.
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
            float qx = fx < c ? c - fx : fx > size - c ? fx - (size - c) : 0;
            float qy = fy < c ? c - fy : fy > size - c ? fy - (size - c) : 0;
            float d = sqrtf(qx * qx + qy * qy) - (float)radius;
            float a;
            if (blur) a = 1.0f - smooth01((d + blur) / (2.0f * blur));
            else {
                float outer = 0.5f - d;
                a = outer < 0 ? 0 : outer > 1 ? 1 : outer;
                if (stroke) {
                    float inner = 0.5f - (d + (float)stroke);
                    a -= inner < 0 ? 0 : inner > 1 ? 1 : inner;
                }
            }
            uint32_t al = (uint32_t)(a * 255.0f + 0.5f);
            px[y * size + x] = al << 24 | 0xFFFFFFu;
        }
    SDL_Texture *t = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
    if (t) {
        SDL_UpdateTexture(t, NULL, px, size * 4);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    }
    free(px);
    if (!t) return NULL;
    shapes[shape_n] = (Shape){radius, stroke, blur, size, t};
    return &shapes[shape_n++];
}

static SDL_FColor fcol(SDL_Color c) { return (SDL_FColor){c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f}; }

static SDL_FColor lerp_col(SDL_FColor a, SDL_FColor b, float t) {
    return (SDL_FColor){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

// The texture's nine slices over r: corners of c logical units, colours from top to bottom.
static void nine(const Shape *s, SDL_FRect r, SDL_Color top, SDL_Color bottom) {
    if (!s || r.w <= 0 || r.h <= 0) return;
    float c = (float)(s->size / 2 - 1) / PX;   // the corner, logical
    float cx = c > r.w / 2 ? r.w / 2 : c, cy = c > r.h / 2 ? r.h / 2 : c;
    float xs[4] = {r.x, r.x + cx, r.x + r.w - cx, r.x + r.w}, ys[4] = {r.y, r.y + cy, r.y + r.h - cy, r.y + r.h};
    float t = (float)s->size, k = (float)(s->size / 2 - 1);
    float us[4] = {0, k / t, (k + 2) / t, 1};
    SDL_FColor ct = fcol(top), cb = fcol(bottom);
    SDL_Vertex v[16];
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++)
            v[j * 4 + i] = (SDL_Vertex){{xs[i], ys[j]}, lerp_col(ct, cb, (ys[j] - r.y) / r.h), {us[i], us[j]}};
    int idx[54], n = 0;
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) {
            int a = j * 4 + i;
            idx[n++] = a, idx[n++] = a + 1, idx[n++] = a + 5, idx[n++] = a, idx[n++] = a + 5, idx[n++] = a + 4;
        }
    SDL_RenderGeometry(R, s->tex, v, 16, idx, n);
}

static int px_of(float v) { return (int)(v * PX + 0.5f); }

void draw_rrect(SDL_FRect r, float radius, SDL_Color c) { nine(shape(px_of(radius), 0, 0), r, c, c); }

void draw_rrect_grad(SDL_FRect r, float radius, SDL_Color top, SDL_Color bottom) {
    nine(shape(px_of(radius), 0, 0), r, top, bottom);
}

void draw_rrect_line(SDL_FRect r, float radius, float width, SDL_Color c) {
    int w = px_of(width);
    nine(shape(px_of(radius), w < 1 ? 1 : w, 0), r, c, c);
}

void draw_shadow(SDL_FRect r, float radius, float blur, float dy, SDL_Color c) {
    int b = px_of(blur);
    if (b < 1) b = 1;
    float m = (float)b / PX;
    nine(shape(px_of(radius), 0, b), (SDL_FRect){r.x - m, r.y - m + dy, r.w + 2 * m, r.h + 2 * m}, c, c);
}

void draw_circle(float cx, float cy, float radius, SDL_Color c) {
    draw_rrect((SDL_FRect){cx - radius, cy - radius, 2 * radius, 2 * radius}, radius, c);
}

void draw_rect(SDL_FRect r, SDL_Color c) {
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(R, &r);
}

void draw_grad(SDL_FRect r, SDL_Color top, SDL_Color bottom) {
    SDL_FColor a = fcol(top), b = fcol(bottom);
    SDL_Vertex v[4] = {{{r.x, r.y}, a, {0, 0}}, {{r.x + r.w, r.y}, a, {0, 0}},
                       {{r.x + r.w, r.y + r.h}, b, {0, 0}}, {{r.x, r.y + r.h}, b, {0, 0}}};
    int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(R, NULL, v, 4, idx, 6);
}

// ---- icons: white masks art.c paints, cached by icon and pixel size

typedef struct { int icon, size; SDL_Texture *tex; } IconTex;
#define ICONS 48
static IconTex icons[ICONS];
static int icon_n;

void draw_icon(int icon, float cx, float cy, float size, SDL_Color c) {
    int sp = px_of(size);
    SDL_Texture *t = NULL;
    for (int i = 0; i < icon_n && !t; i++)
        if (icons[i].icon == icon && icons[i].size == sp) t = icons[i].tex;
    if (!t) {
        if (icon_n == ICONS) {
            for (int i = 0; i < icon_n; i++) SDL_DestroyTexture(icons[i].tex);
            icon_n = 0;
        }
        t = art_icon(R, icon, sp);
        if (!t) return;
        icons[icon_n++] = (IconTex){icon, sp, t};
    }
    SDL_SetTextureColorMod(t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t, c.a);
    float x = roundf((cx - size / 2) * PX) / PX, y = roundf((cy - size / 2) * PX) / PX;
    SDL_RenderTexture(R, t, NULL, &(SDL_FRect){x, y, (float)sp / PX, (float)sp / PX});
}

// ---- text

static stbtt_fontinfo font;
static int font_ok;
static float font_cap;   // the capital height in em (an 'H''s box), for centring text on a line

#define ATLAS 2048
static SDL_Texture *atlas;
static int shelf_x, shelf_y, shelf_h;
typedef struct {
    uint32_t cp;
    int size;          // pixels per em
    int x, y, w, h;    // in the atlas
    int ox, oy;        // the bitmap's offset from the pen, pixels
    float adv;         // pixels
    int used;
} Glyph;
#define GLYPHS 4096    // a power of two: an open-addressed table
static Glyph glyphs[GLYPHS];

static void atlas_clear(void) {
    memset(glyphs, 0, sizeof glyphs);
    shelf_x = shelf_y = shelf_h = 0;
    if (atlas) {   // transparent, so a glyph's padding stays clear
        void *zero = calloc(ATLAS * ATLAS, 4);
        if (zero) SDL_UpdateTexture(atlas, NULL, zero, ATLAS * 4);
        free(zero);
    }
}

static const Glyph *glyph(uint32_t cp, int size) {
    uint32_t h = (cp * 2654435761u) ^ (uint32_t)size * 40503u;
    for (int probe = 0; probe < GLYPHS; probe++) {
        Glyph *g = &glyphs[(h + (uint32_t)probe) & (GLYPHS - 1)];
        if (g->used && g->cp == cp && g->size == size) return g;
        if (g->used) continue;
        if (!stbtt_FindGlyphIndex(&font, (int)cp) && cp != ' ') return cp == '?' ? NULL : glyph('?', size);
        float sc = stbtt_ScaleForMappingEmToPixels(&font, (float)size);
        int adv, lsb, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&font, (int)cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&font, (int)cp, sc, sc, &x0, &y0, &x1, &y1);
        int w = x1 - x0, gh = y1 - y0;
        if (shelf_x + w + 2 > ATLAS) shelf_x = 0, shelf_y += shelf_h + 2, shelf_h = 0;
        if (shelf_y + gh + 2 > ATLAS) {   // the atlas is full: start it again
            atlas_clear();
            return glyph(cp, size);
        }
        *g = (Glyph){cp, size, shelf_x + 1, shelf_y + 1, w, gh, x0, y0, (float)adv * sc, 1};
        if (w > 0 && gh > 0) {
            unsigned char *mono = malloc((size_t)w * gh);
            uint32_t *rgba = malloc((size_t)w * gh * 4);
            if (mono && rgba) {
                stbtt_MakeCodepointBitmap(&font, mono, w, gh, w, sc, sc, (int)cp);
                // Light text on dark panels reads thin with linear coverage: a little gamma fills the edges out.
                for (int i = 0; i < w * gh; i++)
                    rgba[i] = (uint32_t)(powf(mono[i] / 255.0f, 0.8f) * 255.0f + 0.5f) << 24 | 0xFFFFFFu;
                SDL_UpdateTexture(atlas, &(SDL_Rect){g->x, g->y, w, gh}, rgba, w * 4);
            }
            free(mono);
            free(rgba);
        }
        shelf_x += w + 2;
        if (gh > shelf_h) shelf_h = gh;
        return g;
    }
    atlas_clear();
    return NULL;
}

static uint32_t utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    uint32_t c = *p++;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (extra) c &= 0x3F >> extra;
    for (; extra && (*p & 0xC0) == 0x80; extra--) c = c << 6 | (*p++ & 0x3F);
    *s = (const char *)p;
    return extra ? '?' : c;
}

float text_width(float size, const char *s) {
    if (!font_ok) return 0;
    int sp = px_of(size);
    float sc = stbtt_ScaleForMappingEmToPixels(&font, (float)sp), w = 0;
    uint32_t prev = 0;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        const Glyph *g = glyph(cp, sp);
        if (prev) w += (float)stbtt_GetCodepointKernAdvance(&font, (int)prev, (int)cp) * sc;
        if (g) w += g->adv;
        prev = cp;
    }
    return w / PX;
}

// Draws s with its baseline at y; returns the x after it.
float text_draw(float x, float y, float size, SDL_Color c, const char *s) {
    if (!font_ok || !*s) return x;
    int sp = px_of(size);
    float sc = stbtt_ScaleForMappingEmToPixels(&font, (float)sp);
    float pen = roundf(x * PX), base = roundf(y * PX);
    SDL_FColor fc = fcol(c);
    SDL_Vertex v[4 * 128];
    int idx[6 * 128], nv = 0, ni = 0;
    uint32_t prev = 0;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        const Glyph *g = glyph(cp, sp);
        if (prev) pen += (float)stbtt_GetCodepointKernAdvance(&font, (int)prev, (int)cp) * sc;
        prev = cp;
        if (!g) continue;
        if (g->w > 0 && g->h > 0) {
            float x0 = (roundf(pen) + (float)g->ox) / PX, y0 = (base + (float)g->oy) / PX;
            float x1 = x0 + (float)g->w / PX, y1 = y0 + (float)g->h / PX;
            float u0 = (float)g->x / ATLAS, v0 = (float)g->y / ATLAS;
            float u1 = (float)(g->x + g->w) / ATLAS, v1 = (float)(g->y + g->h) / ATLAS;
            v[nv + 0] = (SDL_Vertex){{x0, y0}, fc, {u0, v0}};
            v[nv + 1] = (SDL_Vertex){{x1, y0}, fc, {u1, v0}};
            v[nv + 2] = (SDL_Vertex){{x1, y1}, fc, {u1, v1}};
            v[nv + 3] = (SDL_Vertex){{x0, y1}, fc, {u0, v1}};
            int q[6] = {nv, nv + 1, nv + 2, nv, nv + 2, nv + 3};
            memcpy(idx + ni, q, sizeof q);
            nv += 4, ni += 6;
            if (nv == 4 * 128) {
                SDL_RenderGeometry(R, atlas, v, nv, idx, ni);
                nv = ni = 0;
            }
        }
        pen += g->adv;
    }
    if (nv) SDL_RenderGeometry(R, atlas, v, nv, idx, ni);
    return pen / PX;
}

// The baseline that centres capitals on cy.
float text_base(float cy, float size) { return cy + font_cap * size / 2; }

void text_center(float cx, float cy, float size, SDL_Color c, const char *s) {
    text_draw(cx - text_width(size, s) / 2, text_base(cy, size), size, c, s);
}

void text_right(float rx, float cy, float size, SDL_Color c, const char *s) {
    text_draw(rx - text_width(size, s), text_base(cy, size), size, c, s);
}

// s cut to max_w with "..." where it is cut: at the start (keep_end, for paths, whose file name matters more than the
// drive) or at the end.
const char *text_fit(float size, const char *s, float max_w, int keep_end, char *buf, size_t cap) {
    if (text_width(size, s) <= max_w) return s;
    size_t n = strlen(s);
    for (size_t cut = 1; cut < n; cut++) {
        if (keep_end) {
            const char *from = s + cut;
            while ((*from & 0xC0) == 0x80) from++;
            snprintf(buf, cap, "\xE2\x80\xA6%s", from);
        } else {
            size_t keep = n - cut;
            while (keep && (s[keep] & 0xC0) == 0x80) keep--;
            snprintf(buf, cap, "%.*s\xE2\x80\xA6", (int)keep, s);
        }
        if (text_width(size, buf) <= max_w) return buf;
    }
    return "";
}

// s wrapped to max_w from the baseline y, lines line_h apart, at most max_lines (the last cut with "..."); draw 0 only
// measures. Returns the number of lines.
int text_wrap(float x, float y, float max_w, float size, float line_h, SDL_Color c, const char *s, int max_lines,
              int draw) {
    char line[512], fit[512];
    int lines = 0;
    while (*s && lines < max_lines) {
        while (*s == ' ') s++;
        const char *nl = strchr(s, '\n');
        size_t avail = nl ? (size_t)(nl - s) : strlen(s), take = avail, last_space = 0;
        // The longest run of words that fits.
        for (size_t i = 1; i <= avail; i++) {
            if (i < avail && s[i] != ' ') continue;
            snprintf(line, sizeof line, "%.*s", (int)i, s);
            if (text_width(size, line) > max_w) {
                take = last_space ? last_space : i;
                break;
            }
            last_space = i;
        }
        if (take >= sizeof line) take = sizeof line - 1;
        snprintf(line, sizeof line, "%.*s", (int)take, s);
        s += take;
        while (*s == ' ') s++;
        if (*s == '\n') s++;
        lines++;
        if (draw) {
            const char *t = line;
            if (lines == max_lines && *s) {
                snprintf(fit, sizeof fit, "%s %s", line, s);
                t = text_fit(size, fit, max_w, 0, line, sizeof line);
            }
            text_draw(x, y, size, c, t);
        }
        y += line_h;
    }
    return lines;
}

// ---- set-up

static void drop_caches(void) {
    for (int i = 0; i < shape_n; i++) SDL_DestroyTexture(shapes[i].tex);
    for (int i = 0; i < icon_n; i++) SDL_DestroyTexture(icons[i].tex);
    shape_n = icon_n = 0;
    atlas_clear();
}

void draw_init(SDL_Renderer *r) {
    R = r;
    font_ok = stbtt_InitFont(&font, font_ttf, stbtt_GetFontOffsetForIndex(font_ttf, 0));
    if (!font_ok) launcher_log("the built-in font did not load: text is not drawn");
    int x0, y0, x1, y1;
    if (font_ok && stbtt_GetCodepointBox(&font, 'H', &x0, &y0, &x1, &y1))
        font_cap = (float)y1 * stbtt_ScaleForMappingEmToPixels(&font, 1.0f);
    else font_cap = 0.7f;
    atlas = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, ATLAS, ATLAS);
    SDL_SetTextureBlendMode(atlas, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(atlas, SDL_SCALEMODE_LINEAR);
    atlas_clear();
}

void draw_set_scale(float px) {
    if (px <= 0 || fabsf(px - PX) < 0.001f) return;
    PX = px;
    drop_caches();
}

float draw_scale(void) { return PX; }
