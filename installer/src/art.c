// The launcher's art (launcher.h, art.c), painted here on the CPU at the window's pixel size rather than shipped as an
// image: a sunlit garden seen from the ground, as a very small explorer would see it. Haze and a low sun, soft bokeh,
// a backlit giant leaf with dew, clovers, grass, flowers in red, yellow, blue, purple and white, and seedlings. All of
// it is original, made of the shapes below; nothing comes from the game.
//
// Every shape is a signed distance (negative inside) in logical units: its coverage of a pixel comes from that
// distance, so edges are smooth at any pixel density, and a soft edge (a blur) is the same distance over more pixels.
// The scene is drawn once at start into a texture; main.c adds drifting pollen on top each frame.
//
// art_icon paints the interface's icons the same way, as white masks draw.c tints.
#include "launcher.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { float r, g, b; } Col;
typedef struct {
    float *px;   // RGB, linear 0..1 floats (straight colour, the canvas is opaque)
    int w, h;
    float s;     // pixels per logical unit
} Canvas;

typedef float (*Sdf)(float x, float y, const void *arg);

static uint32_t seed = 0x2F6B1D35u;
static float rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (float)(seed & 0xFFFFFF) / (float)0x1000000;
}
static float rr(float a, float b) { return a + (b - a) * rnd(); }

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float smooth(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0, 1);
    return t * t * (3 - 2 * t);
}
static Col mix(Col a, Col b, float t) { return (Col){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
static Col rgb(int r, int g, int b) { return (Col){r / 255.0f, g / 255.0f, b / 255.0f}; }

// A colour that may run from c0 at (x0, y0) to c1 at (x1, y1); flat when the two points are the same.
typedef struct { Col c0, c1; float x0, y0, x1, y1; } Paint;
static Paint flat(Col c) { return (Paint){c, c, 0, 0, 0, 0}; }
static Paint ramp(Col c0, float x0, float y0, Col c1, float x1, float y1) { return (Paint){c0, c1, x0, y0, x1, y1}; }

enum { BLEND_OVER, BLEND_ADD };

// Paints the shape sd over the logical box (bx0, by0)-(bx1, by1): soft is the width of its edge in logical units (0: a
// crisp anti-aliased edge), alpha its opacity.
static void paint(Canvas *cv, float bx0, float by0, float bx1, float by1, Sdf sd, const void *arg, float soft, Paint p,
                  float alpha, int blend) {
    int x0 = (int)floorf(bx0 * cv->s), y0 = (int)floorf(by0 * cv->s);
    int x1 = (int)ceilf(bx1 * cv->s), y1 = (int)ceilf(by1 * cv->s);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > cv->w) x1 = cv->w;
    if (y1 > cv->h) y1 = cv->h;
    float edge = soft * cv->s > 1 ? soft * cv->s : 1;   // pixels
    float gx = p.x1 - p.x0, gy = p.y1 - p.y0, gl = gx * gx + gy * gy;
    for (int y = y0; y < y1; y++) {
        float ly = ((float)y + 0.5f) / cv->s;
        float *row = cv->px + (size_t)y * cv->w * 3;
        for (int x = x0; x < x1; x++) {
            float lx = ((float)x + 0.5f) / cv->s;
            float d = sd(lx, ly, arg) * cv->s;
            if (!(d < edge / 2)) continue;   // outside, or not a number
            float a = (1.0f - smooth(-edge / 2, edge / 2, d)) * alpha;
            if (a <= 0) continue;
            Col c = p.c0;
            if (gl > 0) c = mix(p.c0, p.c1, clampf(((lx - p.x0) * gx + (ly - p.y0) * gy) / gl, 0, 1));
            float *o = row + x * 3;
            if (blend == BLEND_ADD) o[0] += c.r * a, o[1] += c.g * a, o[2] += c.b * a;
            else o[0] += (c.r - o[0]) * a, o[1] += (c.g - o[1]) * a, o[2] += (c.b - o[2]) * a;
        }
    }
}

// ---- shapes

typedef struct { float x, y, r; } Disc;
static float sd_disc(float x, float y, const void *a) {
    const Disc *d = a;
    return hypotf(x - d->x, y - d->y) - d->r;
}
static void disc(Canvas *cv, float x, float y, float r, float soft, Paint p, float alpha, int blend) {
    Disc d = {x, y, r};
    float m = r + soft;
    paint(cv, x - m, y - m, x + m, y + m, sd_disc, &d, soft, p, alpha, blend);
}

typedef struct { float ax, ay, bx, by, r; } Seg;
static float sd_seg(float x, float y, const void *a) {
    const Seg *s = a;
    float px = x - s->ax, py = y - s->ay, dx = s->bx - s->ax, dy = s->by - s->ay;
    float t = clampf((px * dx + py * dy) / (dx * dx + dy * dy + 1e-9f), 0, 1);
    return hypotf(px - dx * t, py - dy * t) - s->r;
}
static void seg(Canvas *cv, float ax, float ay, float bx, float by, float r, float soft, Paint p, float alpha) {
    Seg s = {ax, ay, bx, by, r};
    float m = r + soft;
    paint(cv, fminf(ax, bx) - m, fminf(ay, by) - m, fmaxf(ax, bx) + m, fmaxf(ay, by) + m, sd_seg, &s, soft, p, alpha,
          BLEND_OVER);
}

// A leaf or a blade of grass from its base (ax, ay) to its tip (bx, by): w is its widest half-width, bend how far its
// middle bows to the left of the base-to-tip line. A leaf is widest a little below the middle; a blade at its base.
enum { LEAF, BLADE, PETAL };
typedef struct { float ax, ay, bx, by, w, bend; int kind; float len, ux, uy; } Leaf;

static float leaf_hw(const Leaf *l, float t) {
    if (l->kind == BLADE) return l->w * powf(1 - t, 0.9f);
    // sinf at the tip can come out a hair below 0, which powf would make NaN.
    if (l->kind == PETAL) return l->w * powf(fmaxf(sinf((float)M_PI * powf(t, 0.6f)), 0), 0.45f);   // a round tip
    return l->w * powf(fmaxf(sinf((float)M_PI * t), 0), 0.85f) * (1 - 0.3f * t);
}

static float sd_leaf(float x, float y, const void *a) {
    const Leaf *l = a;
    float px = x - l->ax, py = y - l->ay;
    float u = px * l->ux + py * l->uy, v = -px * l->uy + py * l->ux;   // along the leaf, and across it
    float t = u / l->len;
    if (t < 0 || t > 1) {   // beyond the base or the tip: the distance to that end
        float ex = t < 0 ? 0 : l->len;
        return l->kind == BLADE && t < 0 ? hypotf(u, fmaxf(fabsf(v) - l->w, 0)) : hypotf(u - ex, v);
    }
    float off = l->bend * 4 * t * (1 - t), hw = leaf_hw(l, t);
    float dt = 0.01f, slope = (leaf_hw(l, fminf(t + dt, 1)) - leaf_hw(l, fmaxf(t - dt, 0))) / (2 * dt * l->len);
    return (fabsf(v - off) - hw) / sqrtf(1 + slope * slope);
}

static Leaf make_leaf(float ax, float ay, float bx, float by, float w, float bend, int kind) {
    Leaf l = {ax, ay, bx, by, w, bend, kind, 0, 0, 0};
    l.len = hypotf(bx - ax, by - ay);
    l.ux = (bx - ax) / l.len, l.uy = (by - ay) / l.len;
    return l;
}

static void leaf_box(const Leaf *l, float soft, float b[4]) {
    float m = l->w + fabsf(l->bend) + soft + 1;
    b[0] = fminf(l->ax, l->bx) - m, b[1] = fminf(l->ay, l->by) - m;
    b[2] = fmaxf(l->ax, l->bx) + m, b[3] = fmaxf(l->ay, l->by) + m;
}

static void draw_leaf(Canvas *cv, const Leaf *l, float soft, Paint p, float alpha) {
    float b[4];
    leaf_box(l, soft, b);
    paint(cv, b[0], b[1], b[2], b[3], sd_leaf, l, soft, p, alpha, BLEND_OVER);
}

// A point on the leaf's middle line at t (0 base, 1 tip), and the direction across it.
static void leaf_at(const Leaf *l, float t, float *x, float *y) {
    float off = l->bend * 4 * t * (1 - t), u = t * l->len;
    *x = l->ax + l->ux * u - l->uy * off;
    *y = l->ay + l->uy * u + l->ux * off;
}

// A leaf with its middle vein and side veins, lighter than the blade, as a backlit leaf shows them.
static void veined_leaf(Canvas *cv, const Leaf *l, float soft, Col base, Col tip, Col vein, float alpha) {
    draw_leaf(cv, l, soft, ramp(base, l->ax, l->ay, tip, l->bx, l->by), alpha);
    float vw = fmaxf(l->w * 0.035f, 0.6f);
    for (int i = 0; i < 12; i++) {   // the middle vein, in pieces along its curve
        float x0, y0, x1, y1;
        leaf_at(l, (float)i / 12 * 0.92f, &x0, &y0);
        leaf_at(l, (float)(i + 1) / 12 * 0.92f, &x1, &y1);
        seg(cv, x0, y0, x1, y1, vw * (1.2f - 0.08f * (float)i), soft, flat(vein), alpha * 0.8f);
    }
    for (int i = 1; i < 9; i++) {   // side veins, angled towards the tip
        float t = (float)i / 9.5f, x, y;
        leaf_at(l, t, &x, &y);
        float hw = leaf_hw(l, t) * 0.78f;
        for (int side = -1; side <= 1; side += 2) {
            float ex = x + l->ux * hw * 0.55f - l->uy * hw * (float)side;
            float ey = y + l->uy * hw * 0.55f + l->ux * hw * (float)side;
            seg(cv, x, y, ex, ey, vw * 0.55f, soft, flat(vein), alpha * 0.45f);
        }
    }
}

// Three heart-shaped leaflets round a centre, the clover's pale chevron on each.
typedef struct { float x, y, r, ang; } Clover;
static float sd_clover(float x, float y, const void *a) {
    const Clover *c = a;
    float best = 1e9f;
    for (int k = 0; k < 3; k++) {
        float an = c->ang + (float)k * 2.0944f, ux = cosf(an), uy = sinf(an);
        // A leaflet: two discs side by side, beyond the centre, merged smoothly.
        float cx = c->x + ux * c->r * 0.62f, cy = c->y + uy * c->r * 0.62f;
        float d1 = hypotf(x - (cx - uy * c->r * 0.26f), y - (cy + ux * c->r * 0.26f)) - c->r * 0.4f;
        float d2 = hypotf(x - (cx + uy * c->r * 0.26f), y - (cy - ux * c->r * 0.26f)) - c->r * 0.4f;
        float k2 = c->r * 0.12f, h = clampf(0.5f + 0.5f * (d2 - d1) / k2, 0, 1);
        float d = d2 + (d1 - d2) * h - k2 * h * (1 - h);
        Seg st = {c->x, c->y, cx, cy, c->r * 0.18f};   // joins the leaflet to the centre
        d = fminf(d, sd_seg(x, y, &st));
        best = fminf(best, d);
    }
    return best;
}

static void clover(Canvas *cv, float x, float y, float r, float soft, Col c, Col mark, float alpha) {
    Clover cl = {x, y, r, rr(0, 6.28f)};
    float m = r * 1.3f + soft;
    paint(cv, x - m, y - m, x + m, y + m, sd_clover, &cl, soft, ramp(mix(c, rgb(255, 255, 255), 0.12f), x, y - r, c, x, y + r),
          alpha, BLEND_OVER);
    for (int k = 0; k < 3; k++) {
        float an = cl.ang + (float)k * 2.0944f, ux = cosf(an), uy = sinf(an);
        float cx = x + ux * r * 0.5f, cy = y + uy * r * 0.5f;
        seg(cv, cx - uy * r * 0.2f + ux * r * 0.06f, cy + ux * r * 0.2f + uy * r * 0.06f, cx + ux * r * 0.14f,
            cy + uy * r * 0.14f, r * 0.05f, soft + r * 0.04f, flat(mark), alpha * 0.22f);
        seg(cv, cx + uy * r * 0.2f + ux * r * 0.06f, cy - ux * r * 0.2f + uy * r * 0.06f, cx + ux * r * 0.14f,
            cy + uy * r * 0.14f, r * 0.05f, soft + r * 0.04f, flat(mark), alpha * 0.22f);
    }
}

// A flower on its stem: five (or six) petals round a centre.
static void flower(Canvas *cv, float x, float y, float r, float stem_len, float lean, float soft, Col petal, Col heart,
                   float alpha) {
    Col stem = rgb(70, 128, 48), dark = mix(petal, rgb(20, 30, 20), 0.25f);
    float sx = x + lean, sy = y + stem_len;
    seg(cv, sx, sy, x + lean * 0.4f, y + stem_len * 0.45f, r * 0.09f, soft, flat(mix(stem, rgb(30, 60, 30), 0.3f)), alpha);
    seg(cv, x + lean * 0.4f, y + stem_len * 0.45f, x, y, r * 0.08f, soft, flat(stem), alpha);
    Leaf lf = make_leaf(x + lean * 0.55f, y + stem_len * 0.62f, x + lean * 0.55f + r * 1.3f, y + stem_len * 0.62f - r * 0.6f,
                        r * 0.32f, r * 0.12f, LEAF);
    draw_leaf(cv, &lf, soft, ramp(stem, lf.ax, lf.ay, mix(stem, rgb(200, 230, 120), 0.4f), lf.bx, lf.by), alpha);
    int n = petal.r > 0.9f && petal.g > 0.9f ? 6 : 5;
    float a0 = rr(0, 6.28f);
    for (int k = 0; k < n; k++) {
        float an = a0 + (float)k * 6.2832f / (float)n;
        Leaf p = make_leaf(x, y, x + cosf(an) * r, y + sinf(an) * r * 0.82f, r * 0.42f, r * 0.04f, PETAL);
        draw_leaf(cv, &p, soft, ramp(dark, x, y, petal, p.bx, p.by), alpha);
    }
    disc(cv, x, y, r * 0.24f, soft, ramp(mix(heart, rgb(255, 255, 255), 0.35f), x - r * 0.1f, y - r * 0.15f, heart, x, y + r * 0.2f),
         alpha, BLEND_OVER);
}

// A seedling: a short stem with a single leaf, or a bud, leaning a little.
static void seedling(Canvas *cv, float x, float y, float h, int bud, float soft, Col tip, float alpha) {
    Col stem = rgb(96, 160, 62);
    float lean = rr(-0.25f, 0.25f) * h, tx = x + lean, ty = y - h;
    seg(cv, x, y, (x + tx) / 2 + lean * 0.2f, (y + ty) / 2, h * 0.035f, soft, flat(mix(stem, rgb(40, 80, 30), 0.3f)), alpha);
    seg(cv, (x + tx) / 2 + lean * 0.2f, (y + ty) / 2, tx, ty, h * 0.03f, soft, flat(stem), alpha);
    if (bud) {
        Leaf b = make_leaf(tx, ty + h * 0.02f, tx + lean * 0.08f, ty - h * 0.3f, h * 0.11f, 0, PETAL);
        draw_leaf(cv, &b, soft, ramp(mix(tip, rgb(30, 60, 20), 0.2f), b.ax, b.ay, tip, b.bx, b.by), alpha);
    } else {
        float dir = lean >= 0 ? 1 : -1;
        Leaf l = make_leaf(tx, ty, tx + dir * h * 0.42f, ty - h * 0.3f, h * 0.13f, -dir * h * 0.04f, LEAF);
        veined_leaf(cv, &l, soft, mix(tip, rgb(40, 90, 30), 0.35f), tip, mix(tip, rgb(255, 255, 220), 0.4f), alpha);
    }
}

// A dew drop: dark below, a bright spot of the sky above.
static void dew(Canvas *cv, float x, float y, float r) {
    disc(cv, x, y + r * 0.15f, r * 1.1f, r * 0.5f, flat(rgb(30, 60, 20)), 0.25f, BLEND_OVER);
    disc(cv, x, y, r, 0, ramp(rgb(230, 245, 200), x, y - r, rgb(120, 170, 60), x, y + r), 0.55f, BLEND_OVER);
    disc(cv, x - r * 0.35f, y - r * 0.35f, r * 0.28f, 0, flat(rgb(255, 255, 255)), 0.9f, BLEND_OVER);
}

// ---- the scene

static void sky(Canvas *cv) {
    // Morning: a warm, hazy sky running into the green of the garden.
    static const struct { float y; Col c; } stops[] = {
        {0.00f, {0.50f, 0.78f, 0.88f}}, {0.30f, {0.80f, 0.91f, 0.78f}}, {0.50f, {0.62f, 0.82f, 0.46f}},
        {0.68f, {0.32f, 0.60f, 0.28f}}, {1.00f, {0.09f, 0.26f, 0.13f}},
    };
    for (int y = 0; y < cv->h; y++) {
        float t = ((float)y + 0.5f) / (float)cv->h;
        int k = 0;
        while (k < 3 && t > stops[k + 1].y) k++;
        Col c = mix(stops[k].c, stops[k + 1].c, smooth(stops[k].y, stops[k + 1].y, t));
        float *row = cv->px + (size_t)y * cv->w * 3;
        for (int x = 0; x < cv->w; x++) row[x * 3] = c.r, row[x * 3 + 1] = c.g, row[x * 3 + 2] = c.b;
    }
}

// The low sun's glow, top right, and its rays, added to what is there.
static void sunlight(Canvas *cv, float sx, float sy) {
    for (int y = 0; y < cv->h; y++) {
        float ly = ((float)y + 0.5f) / cv->s;
        float *row = cv->px + (size_t)y * cv->w * 3;
        for (int x = 0; x < cv->w; x++) {
            float lx = ((float)x + 0.5f) / cv->s, dx = lx - sx, dy = ly - sy, d = sqrtf(dx * dx + dy * dy);
            float glow = 0.42f * expf(-d / 140.0f) + 0.16f * expf(-d / 460.0f);
            // Rays: a few soft beams fanning down and left from the sun.
            float an = atan2f(dy, dx), ray = 0;
            for (int k = 0; k < 5; k++) {
                float c = 1.9f + 0.17f * (float)k + 0.03f * (float)(k * k), wdt = 0.035f + 0.012f * (float)(k % 3);
                ray += expf(-(an - c) * (an - c) / (wdt * wdt)) * (0.07f + 0.03f * (float)(k % 2));
            }
            ray *= smooth(40, 260, d) * (1 - smooth(500, 1100, d));
            float a = glow + ray;
            row[x * 3] += 1.00f * a, row[x * 3 + 1] += 0.92f * a, row[x * 3 + 2] += 0.62f * a;
        }
    }
}

static void canopy(Canvas *cv) {
    // Far trees and hedges, lost in the haze: soft bluish-green masses along the horizon.
    for (int layer = 0; layer < 2; layer++) {
        Col c = layer ? rgb(66, 128, 70) : rgb(120, 174, 112);
        float y0 = layer ? 330 : 290, blur = layer ? 26 : 40;
        for (int i = 0; i < 16; i++) {
            float x = rr(-60, 1340), r = rr(70, 170) * (layer ? 1.0f : 1.25f);
            disc(cv, x, y0 + rr(-30, 50) + r * 0.6f, r, blur, flat(c), layer ? 0.55f : 0.45f, BLEND_OVER);
        }
    }
    // The lawn's far edge: a wide, soft rise.
    for (int i = 0; i < 9; i++) {
        float x = rr(-100, 1380), r = rr(260, 420);
        disc(cv, x, 455 + r * 0.85f, r, 36, ramp(rgb(96, 156, 72), x, 430, rgb(46, 98, 44), x, 720), 0.85f, BLEND_OVER);
    }
}

static void bokeh(Canvas *cv) {
    // Out-of-focus light through the leaves: soft discs with a brighter rim.
    for (int i = 0; i < 46; i++) {
        float x = rr(380, 1300), y = rr(-20, 420), r = rr(6, 36) * (rnd() < 0.2f ? 1.8f : 1.0f);
        float a = rr(0.06f, 0.20f) * (1 - smooth(200, 460, y) * 0.6f);
        Col c = mix(rgb(255, 248, 210), rgb(220, 255, 200), rnd());
        disc(cv, x, y, r, r * 0.25f, flat(c), a, BLEND_ADD);
        disc(cv, x, y, r * 0.75f, r * 0.3f, flat(c), -a * 0.35f, BLEND_ADD);   // a hollower middle
    }
}

static void grass(Canvas *cv, float y0, float y1, int n, float hmin, float hmax, Col dark, Col light, float soft) {
    for (int i = 0; i < n; i++) {
        float t = (float)i / (float)n, by = y0 + (y1 - y0) * t + rr(-6, 6), x = rr(-30, 1310);
        float h = rr(hmin, hmax) * (0.7f + 0.6f * t), lean = rr(-0.35f, 0.35f) * h;
        Leaf b = make_leaf(x, by + 6, x + lean, by - h, rr(2.2f, 4.6f) * (0.7f + 0.6f * t), rr(-0.12f, 0.12f) * h, BLADE);
        Col c = mix(dark, light, rnd() * 0.8f + 0.1f);
        draw_leaf(cv, &b, soft, ramp(mix(c, dark, 0.55f), b.ax, b.ay, mix(c, light, 0.25f), b.bx, b.by), 1);
    }
}

static void giant_leaf(Canvas *cv) {
    // Hanging in from the top right, lit from behind by the sun: glowing yellow-green, veins brighter still.
    Leaf l = make_leaf(1390, -70, 1012, 268, 118, -46, LEAF);
    draw_leaf(cv, &l, 30, flat(rgb(20, 50, 20)), 0.22f);   // its shadow in the haze
    veined_leaf(cv, &l, 0, rgb(70, 132, 36), rgb(170, 214, 70), rgb(222, 244, 140), 1);
    dew(cv, 1150, 150, 7.5f);
    dew(cv, 1084, 214, 4.5f);
    dew(cv, 1205, 92, 3.5f);
}

static void foreground(Canvas *cv) {
    // From far to near: small flowers in the lawn, grass, the tall flowers that tower over a tiny explorer, seedlings
    // and clover, then grass and a blurred bloom right in front.
    const Col petals[5] = {rgb(232, 66, 56), rgb(250, 202, 46), rgb(62, 120, 230), rgb(150, 90, 214), rgb(246, 244, 236)};
    const Col hearts[5] = {rgb(250, 210, 80), rgb(240, 140, 40), rgb(250, 230, 120), rgb(250, 220, 110), rgb(250, 200, 60)};
    struct { float x, y, r, stem, lean; int c; } far[] = {
        {790, 476, 12, 70, -4, 4}, {950, 488, 11, 60, 5, 1}, {1225, 472, 13, 80, -6, 3}, {560, 486, 11, 60, 3, 2},
    };
    for (size_t i = 0; i < sizeof far / sizeof *far; i++)
        flower(cv, far[i].x, far[i].y, far[i].r, far[i].stem, far[i].lean, 1.2f, petals[far[i].c], hearts[far[i].c], 0.85f);
    grass(cv, 470, 600, 220, 30, 70, rgb(48, 104, 40), rgb(150, 200, 90), 0.6f);

    struct { float x, y, r, stem, lean; int c; } tall[] = {
        {606, 404, 30, 220, 14, 3}, {728, 318, 46, 330, 26, 0}, {872, 384, 36, 260, -18, 1},
        {972, 330, 40, 320, 12, 2}, {1130, 372, 34, 290, -16, 4},
    };
    for (size_t i = 0; i < sizeof tall / sizeof *tall; i++)
        flower(cv, tall[i].x, tall[i].y, tall[i].r, tall[i].stem, tall[i].lean, 0.4f, petals[tall[i].c], hearts[tall[i].c], 1);

    Col clv = rgb(70, 146, 56);
    clover(cv, 1236, 520, 44, 0.5f, clv, rgb(214, 238, 196), 1);
    clover(cv, 470, 540, 40, 0.5f, mix(clv, rgb(150, 200, 110), 0.15f), rgb(214, 238, 196), 1);
    grass(cv, 590, 700, 200, 40, 90, rgb(34, 84, 30), rgb(120, 180, 70), 0.4f);

    // Seedlings in little groups, leaves and buds in the flowers' colours.
    struct { float x, y, h; int bud, c; } sd[] = {
        {532, 566, 70, 0, 0}, {560, 574, 52, 1, 1}, {590, 568, 64, 1, 4},
        {1000, 580, 76, 0, 0}, {1032, 588, 58, 1, 2}, {1062, 582, 66, 1, 3}, {1180, 572, 60, 1, 0},
    };
    const Col leaf_green = rgb(130, 200, 70);
    for (size_t i = 0; i < sizeof sd / sizeof *sd; i++)
        seedling(cv, sd[i].x, sd[i].y, sd[i].h, sd[i].bud, 0.4f, sd[i].bud ? petals[sd[i].c] : leaf_green, 1);

    grass(cv, 680, 760, 160, 50, 110, rgb(22, 60, 22), rgb(90, 150, 56), 0.4f);
    // Very near, out of focus: a large soft flower at the bottom right and blurred blades.
    flower(cv, 1235, 655, 46, 200, -20, 9, petals[0], hearts[0], 0.95f);
    for (int i = 0; i < 9; i++) {
        float x = rr(420, 1300);
        Leaf b = make_leaf(x, 760, x + rr(-60, 60), rr(560, 640), rr(9, 14), rr(-20, 20), BLADE);
        draw_leaf(cv, &b, 10, ramp(rgb(14, 40, 16), b.ax, b.ay, rgb(50, 100, 36), b.bx, b.by), 0.9f);
    }
}

static void motes(Canvas *cv) {
    for (int i = 0; i < 60; i++) {
        float x = rr(400, 1280), y = rr(40, 560), r = rr(0.8f, 2.2f);
        disc(cv, x, y, r * 4, r * 4, flat(rgb(255, 245, 190)), 0.10f, BLEND_ADD);
        disc(cv, x, y, r, 0.6f, flat(rgb(255, 250, 220)), 0.8f, BLEND_ADD);
    }
}

static void vignette(Canvas *cv) {
    for (int y = 0; y < cv->h; y++) {
        float ny = ((float)y + 0.5f) / (float)cv->h - 0.45f;
        float *row = cv->px + (size_t)y * cv->w * 3;
        for (int x = 0; x < cv->w; x++) {
            float nx = (((float)x + 0.5f) / (float)cv->w - 0.6f) * 1.6f, d = sqrtf(nx * nx + ny * ny * 1.4f);
            float k = 1 - 0.38f * smooth(0.45f, 1.25f, d);
            row[x * 3] *= k, row[x * 3 + 1] *= k, row[x * 3 + 2] *= k;
        }
    }
}

// Float RGB to an ARGB8888 texture, with a little noise so the long gradients do not band.
static SDL_Texture *upload(SDL_Renderer *ren, const Canvas *cv) {
    uint32_t *out = malloc((size_t)cv->w * cv->h * 4);
    if (!out) return NULL;
    for (int i = 0; i < cv->w * cv->h * 3; i++) {   // values over 0.85 roll off towards 1 instead of clipping
        float v = cv->px[i];
        if (v > 0.85f) cv->px[i] = 0.85f + 0.15f * (1 - expf(-(v - 0.85f) / 0.15f));
    }
    for (int i = 0; i < cv->w * cv->h; i++) {
        float n = (rnd() - 0.5f) / 255.0f * 1.5f;
        int r = (int)(clampf(cv->px[i * 3] + n, 0, 1) * 255 + 0.5f), g = (int)(clampf(cv->px[i * 3 + 1] + n, 0, 1) * 255 + 0.5f);
        int b = (int)(clampf(cv->px[i * 3 + 2] + n, 0, 1) * 255 + 0.5f);
        out[i] = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
    }
    SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, cv->w, cv->h);
    if (t) {
        SDL_UpdateTexture(t, NULL, out, cv->w * 4);
        SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    }
    free(out);
    return t;
}

SDL_Texture *art_background(SDL_Renderer *ren, int w, int h, float s) {
    Canvas cv = {calloc((size_t)w * h * 3, sizeof(float)), w, h, s};
    if (!cv.px) return NULL;
    seed = 0x2F6B1D35u;
    Uint64 t0 = SDL_GetTicks();
    sky(&cv);
    sunlight(&cv, 1130, 40);
    canopy(&cv);
    bokeh(&cv);
    giant_leaf(&cv);
    foreground(&cv);
    motes(&cv);
    vignette(&cv);
    SDL_Texture *t = upload(ren, &cv);
    free(cv.px);
    launcher_log("background: painted at %dx%d in %u ms", w, h, (unsigned)(SDL_GetTicks() - t0));
    return t;
}

// ---- icons: drawn in a unit square (0..1), y down

typedef struct { float ax, ay, bx, by, cx, cy; } Tri;
static float sd_tri(float x, float y, const Tri *t) {
    // The distance to a triangle (after Inigo Quilez's sdTriangle, written for this file).
    float e0x = t->bx - t->ax, e0y = t->by - t->ay, e1x = t->cx - t->bx, e1y = t->cy - t->by, e2x = t->ax - t->cx,
          e2y = t->ay - t->cy;
    float v0x = x - t->ax, v0y = y - t->ay, v1x = x - t->bx, v1y = y - t->by, v2x = x - t->cx, v2y = y - t->cy;
    float h0 = clampf((v0x * e0x + v0y * e0y) / (e0x * e0x + e0y * e0y), 0, 1);
    float h1 = clampf((v1x * e1x + v1y * e1y) / (e1x * e1x + e1y * e1y), 0, 1);
    float h2 = clampf((v2x * e2x + v2y * e2y) / (e2x * e2x + e2y * e2y), 0, 1);
    float d0 = hypotf(v0x - e0x * h0, v0y - e0y * h0), d1 = hypotf(v1x - e1x * h1, v1y - e1y * h1),
          d2 = hypotf(v2x - e2x * h2, v2y - e2y * h2);
    float s = e0x * e2y - e0y * e2x;
    float c0 = s * (v0x * e0y - v0y * e0x), c1 = s * (v1x * e1y - v1y * e1x), c2 = s * (v2x * e2y - v2y * e2x);
    float d = fminf(d0, fminf(d1, d2));
    return (c0 >= 0 && c1 >= 0 && c2 >= 0) ? -d : d;
}

static float sd_box(float x, float y, float x0, float y0, float x1, float y1, float r) {
    float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hx = (x1 - x0) / 2 - r, hy = (y1 - y0) / 2 - r;
    float qx = fabsf(x - cx) - hx, qy = fabsf(y - cy) - hy;
    return hypotf(fmaxf(qx, 0), fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - r;
}

static float cap(float x, float y, float ax, float ay, float bx, float by, float r) {
    Seg s = {ax, ay, bx, by, r};
    return sd_seg(x, y, &s);
}

static float sd_icon(int icon, float x, float y) {
    switch (icon) {
    case ICON_PLAY: {
        Tri t = {0.34f, 0.24f, 0.34f, 0.76f, 0.78f, 0.5f};
        return sd_tri(x, y, &t) - 0.05f;
    }
    case ICON_SPROUT: {   // a stem and two leaves
        float d = cap(x, y, 0.5f, 0.92f, 0.5f, 0.5f, 0.045f);
        Leaf a = make_leaf(0.5f, 0.52f, 0.88f, 0.16f, 0.17f, -0.03f, LEAF);
        Leaf b = make_leaf(0.5f, 0.6f, 0.16f, 0.36f, 0.12f, 0.03f, LEAF);
        return fminf(d, fminf(sd_leaf(x, y, &a), sd_leaf(x, y, &b)));
    }
    case ICON_FOLDER:
        return fminf(sd_box(x, y, 0.12f, 0.3f, 0.88f, 0.82f, 0.08f), sd_box(x, y, 0.12f, 0.2f, 0.46f, 0.38f, 0.06f));
    case ICON_GEAR: {
        float dx = x - 0.5f, dy = y - 0.5f, r = hypotf(dx, dy), an = atan2f(dy, dx);
        float teeth = clampf(cosf(an * 8) * 2.2f, -1, 1);
        float d = r - (0.33f + 0.065f * teeth);
        return fmaxf(d * 0.8f, 0.13f - r);
    }
    case ICON_REFRESH: {
        float dx = x - 0.5f, dy = y - 0.5f, r = hypotf(dx, dy), an = atan2f(dy, dx);
        float ring = fabsf(r - 0.28f) - 0.06f;
        // A gap at the top right, where the arrowhead sits.
        float gap = (an > -1.45f && an < -0.35f) ? 1 : 0;
        if (gap) ring = fmaxf(ring, 0.04f);
        Tri t = {0.60f, 0.08f, 0.86f, 0.30f, 0.56f, 0.38f};
        return fminf(ring, sd_tri(x, y, &t) - 0.01f);
    }
    case ICON_DOWNLOAD:
        return fminf(fminf(cap(x, y, 0.5f, 0.14f, 0.5f, 0.6f, 0.065f),
                           fminf(cap(x, y, 0.28f, 0.42f, 0.5f, 0.64f, 0.065f), cap(x, y, 0.72f, 0.42f, 0.5f, 0.64f, 0.065f))),
                     cap(x, y, 0.18f, 0.86f, 0.82f, 0.86f, 0.065f));
    case ICON_CHECK:
        return fminf(cap(x, y, 0.2f, 0.52f, 0.42f, 0.74f, 0.08f), cap(x, y, 0.42f, 0.74f, 0.82f, 0.3f, 0.08f));
    case ICON_LEFT:
        return fminf(cap(x, y, 0.62f, 0.2f, 0.34f, 0.5f, 0.08f), cap(x, y, 0.34f, 0.5f, 0.62f, 0.8f, 0.08f));
    case ICON_RIGHT:
        return fminf(cap(x, y, 0.38f, 0.2f, 0.66f, 0.5f, 0.08f), cap(x, y, 0.66f, 0.5f, 0.38f, 0.8f, 0.08f));
    case ICON_UP:
        return fminf(cap(x, y, 0.2f, 0.62f, 0.5f, 0.34f, 0.08f), cap(x, y, 0.5f, 0.34f, 0.8f, 0.62f, 0.08f));
    case ICON_DOWN:
        return fminf(cap(x, y, 0.2f, 0.38f, 0.5f, 0.66f, 0.08f), cap(x, y, 0.5f, 0.66f, 0.8f, 0.38f, 0.08f));
    case ICON_CLOSE:
        return fminf(cap(x, y, 0.25f, 0.25f, 0.75f, 0.75f, 0.075f), cap(x, y, 0.75f, 0.25f, 0.25f, 0.75f, 0.075f));
    case ICON_ALERT: {
        float ring = fabsf(hypotf(x - 0.5f, y - 0.5f) - 0.38f) - 0.06f;
        return fminf(ring, fminf(cap(x, y, 0.5f, 0.3f, 0.5f, 0.54f, 0.06f), hypotf(x - 0.5f, y - 0.69f) - 0.07f));
    }
    case ICON_INFO: {
        float ring = fabsf(hypotf(x - 0.5f, y - 0.5f) - 0.38f) - 0.06f;
        return fminf(ring, fminf(cap(x, y, 0.5f, 0.46f, 0.5f, 0.7f, 0.06f), hypotf(x - 0.5f, y - 0.31f) - 0.07f));
    }
    case ICON_KEY: {
        float ring = fabsf(hypotf(x - 0.32f, y - 0.5f) - 0.15f) - 0.06f;
        float shaft = cap(x, y, 0.45f, 0.5f, 0.88f, 0.5f, 0.06f);
        return fminf(ring, fminf(shaft, fminf(cap(x, y, 0.72f, 0.5f, 0.72f, 0.66f, 0.055f), cap(x, y, 0.84f, 0.5f, 0.84f, 0.62f, 0.055f))));
    }
    case ICON_CART: {   // a game cartridge: a body with a label window
        float body = sd_box(x, y, 0.22f, 0.12f, 0.78f, 0.88f, 0.08f);
        float label = sd_box(x, y, 0.32f, 0.26f, 0.68f, 0.56f, 0.04f);
        float notch = sd_box(x, y, 0.62f, 0.04f, 0.86f, 0.22f, 0.02f);
        return fmaxf(fmaxf(body, -label), -notch);
    }
    case ICON_LAYERS: {   // an update: stacked sheets
        float a = sd_box(x, y, 0.2f, 0.36f, 0.8f, 0.86f, 0.07f);
        float b = fabsf(sd_box(x, y, 0.28f, 0.16f, 0.88f, 0.66f, 0.07f)) - 0.035f;
        return fminf(a, fmaxf(b, -(a - 0.06f)));
    }
    case ICON_BACK:
        return fminf(cap(x, y, 0.2f, 0.5f, 0.8f, 0.5f, 0.065f),
                     fminf(cap(x, y, 0.2f, 0.5f, 0.44f, 0.26f, 0.065f), cap(x, y, 0.2f, 0.5f, 0.44f, 0.74f, 0.065f)));
    default:
        return 1;
    }
}

SDL_Texture *art_icon(SDL_Renderer *ren, int icon, int size) {
    if (size < 4) size = 4;
    uint32_t *px = malloc((size_t)size * size * 4);
    if (!px) return NULL;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float d = sd_icon(icon, ((float)x + 0.5f) / (float)size, ((float)y + 0.5f) / (float)size) * (float)size;
            float a = clampf(0.5f - d, 0, 1);
            px[y * size + x] = (uint32_t)(a * 255 + 0.5f) << 24 | 0xFFFFFFu;
        }
    SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
    if (t) {
        SDL_UpdateTexture(t, NULL, px, size * 4);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    }
    free(px);
    return t;
}
