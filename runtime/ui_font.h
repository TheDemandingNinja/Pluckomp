// The CPU panels' text (ui_paint.c): the system's UI font, read from its TrueType file and rasterised with
// anti-aliasing at the size the window needs. Without such a font the 5x7 bitmap font of the first panels stands in,
// drawn through the same rasteriser.
#pragma once
#include <stdint.h>

enum { UI_FACE_REGULAR, UI_FACE_BOLD, UI_FACES };

// A glyph's coverage, w x h bytes (0 to 255), placed at (left, top) pixels from the pen on the baseline
typedef struct { int w, h, left, top; const uint8_t *cov; } UiGlyph;

int ui_font_load(void);                       // loads the faces once, from any thread; 1 if a TrueType face loaded
float ui_font_cap(int face);                  // the face's capital height, in ems
float ui_font_advance(int face, uint32_t cp); // cp's advance, in ems; any thread once ui_font_load returned
int ui_font_has(uint32_t cp);                 // the regular face draws cp
// cp at em pixels per em, its pen phase/4 of a pixel right of a whole pixel. The present thread only: the glyphs are
// cached and the cache is not locked.
const UiGlyph *ui_font_glyph(int face, uint32_t cp, float em, int phase);
