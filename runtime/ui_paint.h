// Panels painted on the CPU over the game picture (ui_paint.c): the host's panels (menu.c), the FPS overlay (fps_overlay.c) and the
// software keyboard (osk.c). A panel is laid out in units; a unit is `scale` pixels square, a whole number chosen from
// the window's height (one pixel at UI_REF_H). Text is a 5x7 font of our own, one character every UI_ADV units.
#pragma once
#include <stdint.h>

#define UI_ADV 6         // a character's advance
#define UI_REF_H 270     // the window height one unit is one pixel at

typedef struct { uint8_t r, g, b; } Rgb;
static const Rgb C_BG = {18, 22, 26}, C_BORDER = {116, 190, 86}, C_TITLE = {150, 220, 110}, C_TEXT = {235, 238, 240},
                 C_DIM = {130, 138, 146}, C_SEL = {58, 104, 46}, C_TAB = {34, 44, 40}, C_WARN = {236, 196, 96},
                 C_PEND = {120, 196, 255};

// px: w x h pixels of 4 bytes (BGRA when bgra, else RGBA); pw: the panel's width in units. lower 0 draws lowercase
// letters as capitals (the menu's look), 1 with their own glyphs.
typedef struct { uint8_t *px; int w, h, scale, bgra, pw, lower; } Canvas;

void ui_fill(const Canvas *cv, int x, int y, int w, int h, Rgb c);   // in units, clipped to the canvas
int ui_text_w(const char *s);                                        // in units
void ui_text_at(const Canvas *cv, int x, int y, const char *s, Rgb c);
int ui_has_glyph(char c);   // the font draws c with its own glyph (lowercase included), or c is a space
