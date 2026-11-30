// The F1 menu: a panel in the middle of the window with Resume and Quit game, drawn over the game picture.
//
// F1 opens and closes it. While it is open the game gets no keyboard or gamepad input: opening it lets go of every
// key and button the game saw held (input_release), and closing it reads the gamepad again. The game keeps running
// behind it. Keys: Up / Down (or W / S, the keypad's 8 / 2) move, Enter or Space picks, Escape or Backspace closes.
// Gamepad: the d-pad or the left stick moves, A (the east button, as input.c maps it) picks, B (south) closes.
// Mouse: hovering an item selects it, a left click picks it.
//
// Threads: the window thread owns the state (menu_sdl_event); the present reads the open flag and the selection from
// atomics and paints the panel on the CPU (menu_paint) with a 5x7 font of our own, scaled by whole pixels with the
// window's height. gfx_present.c copies it into the swapchain image after the game picture.
#include <string.h>

#include <SDL3/SDL.h>

#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "menu.h"

// ---- the items
enum { ITEM_RESUME, ITEM_QUIT, ITEM_COUNT };
static const char *const item_text[ITEM_COUNT] = {"RESUME", "QUIT GAME"};

static volatile int32_t g_open;   // written on the window thread
static volatile int32_t g_sel;
static int stick_dir;             // window thread: the left stick's last vertical step (-1, 0, 1), one move per push

static void set_open(int on) {
    if (on == __atomic_load_n(&g_open, __ATOMIC_RELAXED)) return;
    __atomic_store_n(&g_sel, ITEM_RESUME, __ATOMIC_RELAXED);
    __atomic_store_n(&g_open, on, __ATOMIC_RELAXED);
    stick_dir = 0;
    input_release(!on);
    rt_log("menu: %s", on ? "opened" : "closed");
}

static void move(int d) {
    int s = (__atomic_load_n(&g_sel, __ATOMIC_RELAXED) + d + ITEM_COUNT) % ITEM_COUNT;
    __atomic_store_n(&g_sel, s, __ATOMIC_RELAXED);
}

static void pick(void) {
    switch (__atomic_load_n(&g_sel, __ATOMIC_RELAXED)) {
    case ITEM_RESUME: set_open(0); break;
    case ITEM_QUIT:
        rt_log("menu: quit game");
        gfx_window_closed();   // as closing the window: saves still being written finish first
        break;
    }
}

static void key(SDL_Scancode s) {
    switch (s) {
    case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: case SDL_SCANCODE_W: move(-1); break;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: case SDL_SCANCODE_S: move(1); break;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: pick(); break;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: set_open(0); break;
    default: break;
    }
}

static void button(int b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: move(-1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move(1); break;
    case SDL_GAMEPAD_BUTTON_EAST: pick(); break;
    case SDL_GAMEPAD_BUTTON_SOUTH: set_open(0); break;
    default: break;
    }
}

static void mouse(const SDL_Event *e);

int menu_sdl_event(const SDL_Event *e) {
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F1) {
        if (!e->key.repeat) set_open(!__atomic_load_n(&g_open, __ATOMIC_RELAXED));
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_UP && e->key.scancode == SDL_SCANCODE_F1) return 1;
    if (!__atomic_load_n(&g_open, __ATOMIC_RELAXED)) return 0;
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11) return 0;   // fullscreen stays with the window
        key(e->key.scancode);   // repeats too: a held arrow walks the list
        return 1;
    case SDL_EVENT_KEY_UP: return e->key.scancode != SDL_SCANCODE_F11;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: button(e->gbutton.button); return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_UP: return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {   // SDL's +y is down
            int d = e->gaxis.value > 16384 ? 1 : e->gaxis.value < -16384 ? -1 : 0;
            if (d && d != stick_dir) move(d);
            if (d || (e->gaxis.value > -8192 && e->gaxis.value < 8192)) stick_dir = d;
        }
        return 1;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        mouse(e);
        return 1;
    }
    return 0;
}

// ---- the font: 5x7 glyphs, a row per byte, the leftmost pixel in bit 4
static const struct { char c; uint8_t rows[7]; } glyphs[] = {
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
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}}, {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {'/', {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}},
};

static const uint8_t *glyph(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    for (size_t i = 0; i < sizeof glyphs / sizeof *glyphs; i++)
        if (glyphs[i].c == c) return glyphs[i].rows;
    return NULL;   // a space, or a character the font lacks
}

// ---- the panel, in units of `scale` pixels
#define ADV 6            // a character's advance
#define PANEL_W 120
#define TITLE_Y 8
#define RULE_Y 20
#define ITEMS_Y 26
#define ITEM_H 14
#define FOOT_Y (ITEMS_Y + ITEM_COUNT * ITEM_H + 6)
#define PANEL_H (FOOT_Y + 7 + 7)
#define REF_H 270        // the window height one unit is one pixel at

typedef struct { uint8_t r, g, b; } Rgb;
static const Rgb C_BG = {18, 22, 26}, C_BORDER = {116, 190, 86}, C_TITLE = {150, 220, 110}, C_TEXT = {235, 238, 240},
                 C_DIM = {130, 138, 146}, C_SEL = {58, 104, 46};

typedef struct { uint8_t *px; int w, h, scale, bgra; } Canvas;

static void fill(const Canvas *cv, int x, int y, int w, int h, Rgb c) {   // in units
    int x0 = x * cv->scale, y0 = y * cv->scale, x1 = (x + w) * cv->scale, y1 = (y + h) * cv->scale;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > cv->w) x1 = cv->w;
    if (y1 > cv->h) y1 = cv->h;
    uint8_t p[4] = {cv->bgra ? c.b : c.r, c.g, cv->bgra ? c.r : c.b, 255};
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) memcpy(cv->px + ((size_t)yy * cv->w + xx) * 4, p, 4);
}

static void text(const Canvas *cv, int y, const char *s, Rgb c) {   // centred
    int n = (int)strlen(s), x = (PANEL_W - (n * ADV - 1)) / 2;
    for (int i = 0; i < n; i++, x += ADV) {
        const uint8_t *g = glyph(s[i]);
        if (!g) continue;
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 5; col++)
                if (g[row] & (0x10 >> col)) fill(cv, x + col, y + row, 1, 1, c);
    }
}

static int panel_scale(int sw, int sh) {
    int s = sh / REF_H;
    if (s < 1) s = 1;
    while (s > 1 && (PANEL_W * s > sw || PANEL_H * s > sh)) s--;
    return PANEL_W * s <= sw && PANEL_H * s <= sh ? s : 0;
}

// The item under the mouse at window position (x, y) in window units, or -1. The panel sits in the middle of the
// window's pixels as gfx_present.c draw_menu places it (the swapchain follows the window's size in pixels).
static int item_at(SDL_Window *win, float x, float y) {
    int pw = 0, ph = 0;
    if (!win || !SDL_GetWindowSizeInPixels(win, &pw, &ph)) return -1;
    int s = panel_scale(pw, ph);
    if (!s) return -1;
    float d = SDL_GetWindowPixelDensity(win);
    if (!(d > 0)) d = 1;
    float u = (x * d - (pw - PANEL_W * s) / 2) / s, v = (y * d - (ph - PANEL_H * s) / 2) / s;   // in panel units
    if (u < 8 || u >= PANEL_W - 8) return -1;
    for (int i = 0; i < ITEM_COUNT; i++) {
        float top = ITEMS_Y + i * ITEM_H;
        if (v >= top && v < top + ITEM_H - 2) return i;
    }
    return -1;
}

// Hovering an item selects it, a left click on it picks it.
static void mouse(const SDL_Event *e) {
    int left = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN && e->button.button == SDL_BUTTON_LEFT;
    if (e->type != SDL_EVENT_MOUSE_MOTION && !left) return;
    float x = e->type == SDL_EVENT_MOUSE_MOTION ? e->motion.x : e->button.x;
    float y = e->type == SDL_EVENT_MOUSE_MOTION ? e->motion.y : e->button.y;
    int i = item_at(SDL_GetWindowFromID(e->type == SDL_EVENT_MOUSE_MOTION ? e->motion.windowID : e->button.windowID), x, y);
    if (i < 0) return;
    __atomic_store_n(&g_sel, i, __ATOMIC_RELAXED);
    if (left) pick();
}

int menu_layout(int sw, int sh, int *w, int *h) {
    if (!__atomic_load_n(&g_open, __ATOMIC_RELAXED)) return 0;
    int s = panel_scale(sw, sh);
    if (!s) return 0;
    *w = PANEL_W * s;
    *h = PANEL_H * s;
    return 1;
}

void menu_paint(uint8_t *dst, int w, int h, int bgra) {
    Canvas cv = {dst, w, h, w / PANEL_W, bgra};
    int sel = __atomic_load_n(&g_sel, __ATOMIC_RELAXED);
    fill(&cv, 0, 0, PANEL_W, PANEL_H, C_BORDER);
    fill(&cv, 1, 1, PANEL_W - 2, PANEL_H - 2, C_BG);
    text(&cv, TITLE_Y, "PLUCKOMP", C_TITLE);
    fill(&cv, 8, RULE_Y, PANEL_W - 16, 1, C_DIM);
    for (int i = 0; i < ITEM_COUNT; i++) {
        int y = ITEMS_Y + i * ITEM_H;
        if (i == sel) fill(&cv, 8, y, PANEL_W - 16, ITEM_H - 2, C_SEL);
        text(&cv, y + 3, item_text[i], C_TEXT);
    }
    text(&cv, FOOT_Y, "F1 TO CLOSE", C_DIM);
}
