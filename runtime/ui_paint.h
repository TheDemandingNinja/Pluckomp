// Panels painted on the CPU over the game picture (ui_paint.c): the host's panels (menu.c), the FPS overlay
// (fps_overlay.c) and the software keyboard (osk.c). A panel is laid out in units; a unit is `scale` pixels square,
// scale a fraction chosen from the window's height (UI_SCALE_H units to the window's height), so the panel keeps its
// share of the window at any size. Shapes and text are anti-aliased at the window's own resolution: text in the
// system's UI font (ui_font.c), shapes with soft edges and round corners.
//
// A panel's pixels carry alpha, premultiplied: gfx_present.c blends them over the game picture (panel_blend.comp).
#pragma once
#include <stdint.h>

#define UI_REF_H 270     // the height in units a panel must fit in
#define UI_SCALE_H 320   // the window's height in units: a panel's scale is the window's height over this

typedef struct { uint8_t r, g, b; } Rgb;

// The palette of every panel: a dark, cool grey card, white text in three strengths, one green accent, amber for
// values changed but not applied, coral for warnings.
static const Rgb UI_CARD = {21, 24, 31}, UI_CARD_HI = {33, 37, 46}, UI_WHITE = {255, 255, 255}, UI_BLACK = {0, 0, 0},
                 UI_TEXT = {238, 241, 245}, UI_TEXT2 = {162, 170, 184}, UI_TEXT3 = {104, 112, 126},
                 UI_ACCENT = {96, 204, 132}, UI_ON_ACCENT = {12, 26, 17}, UI_CHANGED = {246, 194, 86},
                 UI_WARN = {255, 138, 104}, UI_INFO = {118, 180, 255};
#define UI_CARD_ALPHA 0.93f   // the card lets a little of the (dimmed) game through
#define UI_RADIUS 4.0f        // corners: the panel's
#define UI_RADIUS_S 2.2f      // corners: buttons, rows, keys

// The text styles. Text is placed by the top of a 7-unit line, its capitals centred in it.
enum { UI_FONT_BODY, UI_FONT_BOLD, UI_FONT_TITLE, UI_FONT_SMALL, UI_FONT_SMALL_BOLD };

// px: w x h pixels of 4 bytes (BGRA when bgra, else RGBA), premultiplied alpha; pw: the panel's width in units
typedef struct { uint8_t *px; int w, h; float scale; int bgra, pw; } Canvas;

// The pixel size of a panel of pw x ph units in a window of sw x sh pixels, and the scale, 0 when it does not fit
float ui_panel_size(int pw, int ph, int sw, int sh, int *w, int *h);

// While sig is set, the painting calls of this thread paint nothing and mix what they would paint into *sig instead
// (their kind, place, colour and text), so a panel's painting can be compared with its last one before it is painted
// (gfx_present.c stage_panel). The canvas's pixels are not touched and may be NULL. NULL paints again.
void ui_record(uint64_t *sig);

void ui_clear(const Canvas *cv);                                                  // every pixel transparent
void ui_fill(const Canvas *cv, float x, float y, float w, float h, Rgb c);        // in units, opaque
void ui_round(const Canvas *cv, float x, float y, float w, float h, float r, Rgb c, float alpha);
// the outline of ui_round's shape, t units thick, inside its edge
void ui_round_line(const Canvas *cv, float x, float y, float w, float h, float r, float t, Rgb c, float alpha);

float ui_text_wf(const char *s, int font);   // in units
int ui_text_w(const char *s);                // UI_FONT_BODY, in units rounded up
float ui_text_wn(const char *s, int n, int font);   // s's first n bytes
void ui_text_ex(const Canvas *cv, float x, float y, const char *s, Rgb c, int font);
void ui_text_at(const Canvas *cv, float x, float y, const char *s, Rgb c);   // UI_FONT_BODY
void ui_text_c(const Canvas *cv, float x, float w, float y, const char *s, Rgb c, int font);   // centred in w
int ui_has_glyph(char c);   // the font draws c, or c is a space
