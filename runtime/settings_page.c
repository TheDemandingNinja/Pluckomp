// The PC Settings page made of Pikmin 4's own Settings widgets (v2.0.1 only). Confirming PC Settings in the game's
// Options (game_settings.c) opens the game's own Settings page through the game's path, in the field and on the title
// screen, and this file switches that page into a PC mode while it is open: our groups take the place of the game's
// sections, our rows (made once from the class the game's own rows use) are shown, and the page's
// input handler runs our settings model (settings_model.c) instead of the game's. Leaving restores the game's arrays
// before the game reads them again and skips the step that writes the page's rows into the game's settings: our page
// never changes the game's settings or its save. Research and every offset: notes/settings-menu.md (not in the
// repository).
//
// The page: a page per group of the settings schema (settings_schema.c; Debug only with debug_menu = 1), one at a time
// in the game's first section, whose title names every group side by side between the L and R icons with the one shown
// highlighted, as the F1 panel's page shows its tabs; the title stays at the top while the rows scroll under it (pin).
// The focused row's help is in a window of its own beside the list (the game's help box, moved out of the list), so it
// covers no row; the list moves left to make room for it.
// L and R switch group (the player's bindings, Q and E by default), going round, as on the F1 panel's page; each group
// ends in its Restore defaults row and Apply. Left / right change a value (a change waits for Apply, across every
// group, and marks its label with *), A runs an action row, Y (and X) apply, B leaves. Rows that have no effect, or
// that the environment sets, take the value widget's greyed look; a value read only at the start shows "(restart)" once
// applied. The footer keeps the game's button icons with our labels. The prompts are the game's own dialog with our
// texts: leaving with changes not applied (Apply / Keep editing / Discard), the 15 s display check after a window mode
// or size Apply (Keep / Revert), and a failed Apply with its reason (Apply again / OK).
//
// USettingsMenuWidget (the Settings list, one per menu: the field's and the title screen's): +0x4e0 its
// UPlayerInputPresenter (input map +0xc8: code -> delegate), +0x4e8 state, +0x540 cursor (a row index over the whole
// list), +0x544 the previous cursor, +0x5a0 the scroll box, +0x5a8 TArray of USettingsMenuMajorItems (the sections),
// +0x5e0 the rows of all sections, +0x5e8 the section class.
// The scroll box (+0x5a0, main+0x22bef00 scrolls it to an item: the cursor plus the sections before it plus one): in
// the mode the list uses (+0x554 set), +0x518 TArray<float> the height of each item (each section's title, then its
// rows), +0x538 the space between items, +0x548 the item count, +0x550 their total height, +0x558 the height shown,
// +0x500 its content (a VerticalBox), which it scrolls by setting the content's render translation to minus the
// offset (main+0x22bef00), and +0x4f0 its bar, which main+0x22bf370 places from that translation.
// USettingsMenuMajorItems (a section): +0x4d8 title text (in the canvas N_Cvs_Title with its line), +0x4e0
// VerticalBox of its title, rows and description,
// +0x4e8 TArray of rows, +0x4f8 section type, +0x4fc the rows the cursor stops on, +0x500 its list, +0x508 row class,
// +0x518 and +0x528 two more row classes, +0x520 help box class.
// UBattlePaScrollListText (a row): +0x4d8 label text, +0x4e0 value widget, +0x4f4 the cursor stops on it.
// The value widget (UPaListBaseTextArrow): +0x510 value text, +0x528 TArray<FText> choices, +0x538 wraps round,
// +0x53c choice shown, +0x548 takes left / right; vtable +0x5a8 shows choices[+0x53c].
// The help box: +0x500 its text.
// The Settings list's root (WidgetTree +0x1e8, RootWidget +0x28) is the canvas N_Cvs_Settings, which holds the scroll
// box (list +0x5a0, a WBP_ui_PA_Scroll_Vrt_Area_C) in a slot at (0, 0) of 1468 x 868. UWidget +0x28 is its slot,
// UPanelSlot +0x28 the slot's panel and +0x30 its content.
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "input.h"
#include "menu.h"
#include "menu_locale.h"
#include "platform/platform.h"
#include "settings_model.h"

#define SET_PLAYER 0x249ea00u       // USettingsMenuWidget vtable +0x500 (field path only); tells the list from other widgets
#define SET_CLOSE 0x21ee0f0u        // vtable +0x4f0 of many widgets: stores the close callback; the page's last open step
#define LIST_INPUT 0x249aad0u       // USettingsMenuWidget's input handler (list, code), every code's delegate
#define MENU_CLOSED 0x28fe680u      // UGameMenuPresenter's callback when its open page closes (presenter, FName, int)
#define MENU_TICK 0x28ff340u        // UGameMenuPresenter vtable slot 92: its per-frame update
#define MENU_CLOSE 0x28ffae0u       // UGameMenuPresenter vtable slot 94: the whole menu closes, whatever page it shows
#define LIST_FOCUS 0x2492980u       // USettingsMenuWidget: unfocus the row at +0x544, focus the one at +0x540, scroll
#define MENU_FINISH 0x2900f30u      // UGameMenuPresenter: what its close callback runs when +0x179 is set
#define MENU_LEAVE 0x28fe8f0u       // UGameMenuPresenter: leaves the open page
#define MENU_STATE 0x28ff110u       // UGameMenuPresenter: its state (presenter, state, ...)
#define MAP_ADD 0x24a3340u          // TMap<int32, delegate>::FindOrAdd (map, key, const key *, 0) -> index
#define DELEGATE_BIND 0x24a30f0u    // binds a map entry's delegate to LIST_INPUT (entry, list, code)
#define ARROW_LEFT 0x22a8f10u       // the value widget's left arrow animation
#define ARROW_RIGHT 0x22a8fd0u      // the value widget's right arrow animation
#define VALUE_ARROWS 0x22a93b0u     // the value widget: arrows shown or not (value, enabled), as main+0x248f7a0 greys a row
#define VALUE_ENABLE 0x22a9660u     // the value widget: its box's enabled or greyed animation (value, enabled)
#define ROW_INIT 0x2462840u         // UBattlePaScrollListText: finds its label and value widgets by name
#define TEXT_SET 0x2d5eb00u         // the Carrot text block's SetText (block, const FText *), as the Settings list sets its texts
#define TEXT_FROM_STRING 0x367dff0u // FText::FromString(const FString *) into x8
#define CREATE_WIDGET 0x4cfb770u    // UWidgetBlueprintLibrary::Create(world context, class, owning player)
#define PANEL_ADD 0x4c78d60u        // UPanelWidget::AddChild(content) -> UPanelSlot *
#define CANVAS_SLOT_SIZE 0x4c798a0u // UCanvasPanelSlot::SetSize(slot, s0 width, s1 height)
#define CANVAS_ADD 0x4c78c60u       // UCanvasPanel::AddChildToCanvas(canvas, content) -> UCanvasPanelSlot *
#define CANVAS_LAYOUT 0x4c79400u    // UCanvasPanelSlot::SetLayout(slot, const FAnchorData *): offsets, anchors, alignment
#define SCROLL_BAR 0x22bf370u       // the scroll box: puts its bar where its content's translation is
#define WIDGET_TRANSFORM 0x4cc7d10u // UWidget: hands its render transform (+0x90) to its Slate widget
#define WIDGET_PREPASS 0x4ccba60u   // UWidget::ForceLayoutPrepass: its desired size from what it shows now
#define WIDGET_DESIRED 0x4ccbc20u   // UWidget::GetDesiredSize -> s0 width, s1 height
#define WIDGET_SET_CLIPPING 0x4cc9a60u   // UWidget::SetClipping(widget, EWidgetClipping): +0xc2 and its Slate widget
#define GMALLOC 0x989d340u          // FMalloc *GMalloc; vtable +0x18 Malloc(size, align)
#define OBJ_CHUNKS 0x98d45f0u       // GUObjectArray: chunks of 64K items of 0x18 bytes
#define WIDGET_SET_VISIBILITY 0x288u
#define WIDGET_VISIBILITY 0xc3u
#define WIDGET_CLIPPING 0xc2u       // UWidget::Clipping: the Settings list clips to its bounds (1)
#define VIS_COLLAPSED 1
#define VIS_HIDDEN 2
#define WIDGET_TRANSLATION 0x90u    // UWidget::RenderTransform.Translation (x, y), as the scroll box moves its content

#define CODE_UP 0
#define CODE_DOWN 1
#define CODE_LEFT 2
#define CODE_RIGHT 3
#define CODE_A 4
#define CODE_B 5
#define CODE_X 6
#define CODE_Y 7

static uint64_t g_base;
static GuestFn set_close_original, list_input_original, menu_closed_original, menu_tick_original, menu_close_original;

static uint64_t rd64(uint64_t a) { return *(const uint64_t *)(uintptr_t)a; }
static int32_t rd32(uint64_t a) { return *(const int32_t *)(uintptr_t)a; }
static uint8_t rd8(uint64_t a) { return *(const uint8_t *)(uintptr_t)a; }
static void wr64(uint64_t a, uint64_t v) { *(uint64_t *)(uintptr_t)a = v; }
static void wr32(uint64_t a, int32_t v) { *(int32_t *)(uintptr_t)a = v; }
static void wr8(uint64_t a, uint8_t v) { *(uint8_t *)(uintptr_t)a = v; }
static int32_t ld32(volatile int32_t *a) { return __atomic_load_n(a, __ATOMIC_ACQUIRE); }
static void st32(volatile int32_t *a, int32_t v) { __atomic_store_n(a, v, __ATOMIC_RELEASE); }

typedef struct { uint64_t x[9]; __uint128_t v[8]; } Regs;
static void regs_save(Cpu *c, Regs *r) { memcpy(r->x, c->x, sizeof r->x), memcpy(r->v, c->v, sizeof r->v); }
static void regs_load(Cpu *c, const Regs *r) { memcpy(c->x, r->x, sizeof r->x), memcpy(c->v, r->v, sizeof r->v); }

static uint64_t gmalloc(Cpu *c, uint64_t size) {
    uint64_t m = rd64(g_base + GMALLOC);
    return m ? rt_call(c, rd64(rd64(m) + 0x18), 3, m, size, (uint64_t)16) : 0;
}

// A UObject still lives at its GUObjectArray index (UObjectBase +0xc), so a pointer kept across frames is checked.
static int obj_alive(uint64_t o, int32_t index) {
    if (!o || index < 0) return 0;
    uint64_t chunk = rd64(rd64(g_base + OBJ_CHUNKS) + (uint64_t)(index >> 16) * 8);
    return chunk && rd64(chunk + (uint64_t)(index & 0xffff) * 0x18) == o && rd32(o + 0xc) == index;
}

// ---- texts: an FText per distinct string, made once and kept (one reference held), so the game can share it.
typedef struct { char *s; uint64_t t; } Text;
static Text g_texts[1024];
static int g_ntexts;

static uint64_t text(Cpu *c, const char *s) {
    for (int i = 0; i < g_ntexts; i++)
        if (!strcmp(g_texts[i].s, s)) return g_texts[i].t;
    size_t n = strlen(s);
    uint16_t w[2048];   // the footer's guides with their markup run past 512
    size_t k = 0;
    for (size_t i = 0; i < n && k < 2047;) {   // UTF-8 to UTF-16 (the Basic Multilingual Plane)
        uint8_t b = (uint8_t)s[i];
        uint32_t u = b;
        int len = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
        if (len > 1) u = b & (0xff >> (len + 1));
        for (int j = 1; j < len && i + j < n; j++) u = u << 6 | ((uint8_t)s[i + j] & 0x3f);
        w[k++] = u < 0x10000 ? (uint16_t)u : '?';
        i += len;
    }
    w[k++] = 0;
    // FString data in GMalloc memory: FText::FromString may take it as its own.
    uint64_t data = gmalloc(c, k * 2);
    uint64_t *fs = mem_kernel_alloc(16, 16), *t = mem_kernel_alloc(0x20, 16);
    if (!data || !fs || !t) return 0;
    memcpy((void *)(uintptr_t)data, w, k * 2);
    fs[0] = data;
    fs[1] = (uint64_t)k | (uint64_t)k << 32;   // FString: Num and Max, the terminator counted
    c->x[8] = (uint64_t)(uintptr_t)t;
    rt_call(c, g_base + TEXT_FROM_STRING, 1, (uint64_t)(uintptr_t)fs);
    if (g_ntexts < (int)(sizeof g_texts / sizeof *g_texts)) g_texts[g_ntexts++] = (Text){strdup(s), (uint64_t)(uintptr_t)t};
    return (uint64_t)(uintptr_t)t;
}

// ---- widget trees
// UPanelWidget::Slots: the TArray in the panel whose entries are slots of this panel (looked for, as game_settings.c).
static int panel_slots(uint64_t panel, uint64_t *out, int max) {
    for (uint64_t off = 0x100; off < 0x180; off += 8) {
        uint64_t data = rd64(panel + off);
        int32_t num = rd32(panel + off + 8);
        if (num <= 0 || num > 512 || !mem_guest_readable(data, (uint64_t)num * 8)) continue;
        uint64_t first = rd64(data);
        if (!first || !mem_guest_readable(first, 0x60) || rd64(first + 0x28) != panel) continue;
        int n = 0;
        for (int i = 0; i < num && n < max; i++) out[n++] = rd64(data + 8 * (uint64_t)i);
        return n;
    }
    return 0;
}

static void set_text(Cpu *c, uint64_t block, const char *s) {
    uint64_t t = block ? text(c, s) : 0;
    if (t) rt_call(c, g_base + TEXT_SET, 2, block, t);
}

static void set_visible(Cpu *c, uint64_t w, uint8_t vis) {
    if (w && rd8(w + WIDGET_VISIBILITY) != vis) rt_call(c, rd64(rd64(w) + WIDGET_SET_VISIBILITY), 2, w, (uint64_t)vis);
}

// ---- the page
// Our rows live in the game's first section: a section we make ourselves draws its value boxes but not its title,
// its labels or its help box, while a row added to one of the game's sections draws whole. So the PC page adds every
// row of ours and its help box to that section once (collapsed while the game's page is shown) and shows one view of
// them at a time: a group's rows, or Map controls', then the one Apply row, which is last in the section so it ends
// each view. While the page is open the game's rows there and the other sections are collapsed, the title is ours and
// the section's row array is the view's. Leaving puts the array back before the game reads it; the title and what is
// shown go back when the game's own Settings page opens.
#define VIEWS_MAX 8
#define ROWS_MAX_PAGE 160
#define HIDDEN_MAX 128
#define TEXT_OFF 0x138u   // the Carrot text block's FText
typedef struct {
    uint64_t w;            // the game's first section, which holds our rows
    int32_t w_index;
    uint64_t game_rows;    // the game's +0x4e8 data, Num, Max and +0x4fc while ours are in
    int32_t game_num, game_max, game_stops;
    uint8_t title[0x18];   // the game's title FText (one reference held) while ours is shown
    int title_saved;
} Section;
typedef struct {
    int tab;               // the schema's group, or TAB_MAP
    int first, n;          // its rows: row[first .. first + n), then the Apply row
    uint64_t rows;         // the section's row array while the view is shown (GMalloc)
} View;
typedef struct {
    uint64_t w, value;     // the row, its value widget
    int tab, row;          // the schema row; tab -1: Apply
    int shown;             // the choice the value widget shows, -2 before the first sync
    int off;               // greyed: the row has no effect with the values shown (a new row is not)
    int lit;               // it kept the focus look when its view was last shown (focus_row takes it away)
    char label[96], value_text[96];
} PRow;
typedef struct {
    uint64_t list;         // the USettingsMenuWidget
    int32_t list_index;
    Section sec;
    View view[VIEWS_MAX];
    int nview, ngroups;    // view[0 .. ngroups): the groups; view[ngroups]: Map controls
    int v;                 // the view shown
    int back;              // the group Map controls goes back to
    int map;               // Map controls is shown
    int col;               // Map controls' column: BIND_KEY or BIND_PAD
    PRow row[ROWS_MAX_PAGE];
    int nrow, apply;       // apply: the Apply row
    struct { uint64_t w; uint8_t vis; } hidden[HIDDEN_MAX];   // the game's widgets we collapsed, and how they were
    int nhidden;
    uint8_t row_vis;       // the visibility the game's rows have
    int active;            // our rows are in the widget's arrays
    int shown;             // our rows are shown, the game's collapsed
    int32_t game_nsec, game_nrows, game_cursor;   // the game's +0x5b0, +0x5e0 and cursor
    int focus;             // the row whose help the help window shows, -1 none
    char help[1200];       // the text it shows
    uint64_t help_w, help_bg, help_slot;   // the help window, its background image's slot, its slot in the list's canvas
    float help_y, help_h;  // the help window's top and height as placed
    uint64_t area;         // the scroll box, which moves left while our page shows
    uint8_t clip;          // the list's clipping, turned off while our page shows; clip_saved: clip holds it
    int clip_saved;
    char title[1024];      // the section's title as shown
    int first;             // the view's first row shown under the pinned title; the rows above it are hidden
    uint64_t heights;      // the view's item heights for the scroll box (GMalloc): the title, then its rows
    int hcap;              // the items they have room for
    float h_title, h_row;  // the game's first title and row, until sync measures ours
    uint64_t game_heights; // the scroll box's +0x518 data, Num, Max, +0x548 count and +0x550 total while ours are in
    int32_t game_hnum, game_hmax, game_hcount;
    float game_htotal;
    uint64_t footer;       // the footer guide's text block while ours is in it
    uint8_t footer_text[0x18];   // the game's guide text (one reference held) while ours is shown
    int footer_saved, footer_map;   // which labels it has: a group's or Map controls'
} Page;
static Page g_pages[2];    // the field's Settings list and the title screen's
static volatile int g_want;   // PC Settings was chosen: the next Settings page to open is ours

void game_settings_menu_closed(void);   // game_settings.c
void settings_page_request(void) { __atomic_store_n(&g_want, 1, __ATOMIC_RELEASE); }
// Any thread: 1 while one of the game's Settings pages shows our rows. menu.c greys out the F1 panel's PC Settings
// then, as the host page would edit the same changes.
int settings_page_is_open(void) {
    return __atomic_load_n(&g_pages[0].active, __ATOMIC_RELAXED) || __atomic_load_n(&g_pages[1].active, __ATOMIC_RELAXED);
}

static Page *page_of(uint64_t list) {
    for (int i = 0; i < 2; i++)
        if (g_pages[i].list == list && obj_alive(list, g_pages[i].list_index)) return &g_pages[i];
    return NULL;
}

static uint64_t make_widget(Cpu *c, uint64_t list, uint64_t sec, uint64_t cls) {
    uint64_t r = cls ? rt_call(c, g_base + CREATE_WIDGET, 3, list, cls, (uint64_t)0) : 0;
    if (!r || !rt_call(c, g_base + PANEL_ADD, 2, rd64(sec + 0x4e0), r)) return 0;
    set_visible(c, r, VIS_COLLAPSED);
    return r;
}

// A row as main+0x2490670 makes one: ROW_INIT finds its label and value widgets and empties the choices; +0x4ec -1
// has the value widget count its own choices (main+0x2462fb0 passes it to the step).
static uint64_t make_row(Cpu *c, uint64_t list, uint64_t sec, uint64_t cls) {
    uint64_t r = make_widget(c, list, sec, cls);
    if (!r) return 0;
    rt_call(c, g_base + ROW_INIT, 1, r);
    wr8(r + 0x4e8, 0), wr8(r + 0x4e9, 0), wr32(r + 0x4ec, -1), wr32(r + 0x4f4, 1);
    return r;
}

// The value widget's choices: n FTexts, each holding a reference of ours (refcount at controller +8).
static void set_choices(Cpu *c, uint64_t v, int n) {
    if (rd32(v + 0x534) < n) {
        uint64_t d = gmalloc(c, (uint64_t)n * 0x18);
        if (!d) return;
        memset((void *)(uintptr_t)d, 0, (size_t)n * 0x18);
        wr64(v + 0x528, d), wr32(v + 0x534, n);
    }
    wr32(v + 0x530, n);
}

static void put_choice(Cpu *c, uint64_t v, int i, const char *s) {
    uint64_t t = text(c, s), e = rd64(v + 0x528) + (uint64_t)i * 0x18;
    if (!t || i >= rd32(v + 0x530) || rd64(e) == rd64(t)) return;
    uint64_t old = rd64(e + 8), ctl = rd64(t + 8);
    if (ctl) __atomic_add_fetch((int32_t *)(uintptr_t)(ctl + 8), 1, __ATOMIC_ACQ_REL);
    memcpy((void *)(uintptr_t)e, (const void *)(uintptr_t)t, 0x18);
    if (old) __atomic_sub_fetch((int32_t *)(uintptr_t)(old + 8), 1, __ATOMIC_ACQ_REL);   // ours: never the last
}

// The help box does not wrap: the game's own help texts carry their line breaks. Breaks at spaces, about every width
// characters (counted as code points; the game's font is about 20 units a character).
static void wrap_help(const char *s, char *out, size_t cap, size_t width) {
    size_t o = 0, line = 0, last_space = (size_t)-1;
    for (size_t i = 0; s[i] && o + 1 < cap; i++) {
        out[o++] = s[i];
        if (((uint8_t)s[i] & 0xc0) != 0x80) line++;
        if (s[i] == ' ') last_space = o - 1;
        if (s[i] == '\n') line = 0, last_space = (size_t)-1;
        if (line > width && last_space != (size_t)-1) {
            out[last_space] = '\n';
            line = 0;
            for (size_t k = last_space + 1; k < o; k++) line += ((uint8_t)out[k] & 0xc0) != 0x80;
            last_space = (size_t)-1;
        }
    }
    out[o] = 0;
}

// The help box (main+0x2490670's description class): a canvas, in it a canvas holding a spacer and the text (both
// sized to their content) and the background image, whose slot has a fixed size of two lines of text.
static uint64_t help_background(uint64_t d) {
    uint64_t tree = d ? rd64(d + 0x1e8) : 0, root = tree ? rd64(tree + 0x28) : 0, a[8], b[8];
    if (!root || panel_slots(root, a, 8) < 1) return 0;
    int n = panel_slots(rd64(a[0] + 0x30), b, 8);
    for (int i = 0; i < n; i++)
        if (!rd8(b[i] + 0x60) && rd64(b[i] + 0x30) != rd64(d + 0x500)) return b[i];
    return 0;
}

// A row at the end of the first section; its index, -1 when it could not be made.
static int add_row(Cpu *c, Page *p, uint64_t list, int tab, int k) {
    uint64_t sec = p->sec.w, r = p->nrow < ROWS_MAX_PAGE ? make_row(c, list, sec, rd64(sec + 0x508)) : 0;
    if (!r) return -1;
    PRow *pr = &p->row[p->nrow];
    pr->w = r, pr->value = rd64(r + 0x4e0), pr->tab = tab, pr->row = k, pr->shown = -2;
    return p->nrow++;
}

// The help window: a help box of the section's class in the list's root canvas, beside the scroll box rather than in
// it, so the focused row's help covers no row. The scroll box moves left by AREA_SHIFT while our page shows, and the
// window takes the room on its right, HELP_W wide (the list's units: a 1080p screen shows them at 0.75), with HELP_CHARS
// characters a line.
#define AREA_SHIFT 420.0f
#define HELP_X (1468.0f - AREA_SHIFT + 24.0f)
#define HELP_W 860.0f
#define HELP_CHARS 38
static void make_help(Cpu *c, Page *p, uint64_t list) {
    uint64_t area = rd64(list + 0x5a0), aslot = area ? rd64(area + 0x28) : 0, canvas = aslot ? rd64(aslot + 0x28) : 0;
    uint64_t cls = rd64(p->sec.w + 0x520), w = cls && canvas ? rt_call(c, g_base + CREATE_WIDGET, 3, list, cls, (uint64_t)0) : 0;
    uint64_t slot = w ? rt_call(c, g_base + CANVAS_ADD, 2, canvas, w) : 0;
    if (!slot) {
        rt_log("settings_page: no help window (scroll box %#llx, canvas %#llx)", (unsigned long long)area,
               (unsigned long long)canvas);
        return;
    }
    set_visible(c, w, VIS_COLLAPSED);
    p->help_w = w, p->help_slot = slot, p->help_bg = help_background(w), p->area = area, p->help_y = -1;
}

// The help window's place: its left at HELP_X, its background's top (15 below the widget's) level with the list's
// first row, which is y below the scroll box's top; its slot as tall as the background, h.
static void place_help(Cpu *c, Page *p, float y, float h) {
    if (!p->help_slot || (y == p->help_y && h == p->help_h)) return;
    p->help_y = y, p->help_h = h;
    float layout[10] = {HELP_X, y - 15.0f, HELP_W, h + 15.0f, 0, 0, 0, 0, 0, 0};   // offsets, anchors, alignment
    rt_call(c, g_base + CANVAS_LAYOUT, 2, p->help_slot, (uint64_t)(uintptr_t)layout);
}

static void add_view(Cpu *c, Page *p, uint64_t list, int tab) {
    View *v = &p->view[p->nview++];
    v->tab = tab, v->first = p->nrow;
    for (int k = 0; k < settings_tabs[tab].n; k++) add_row(c, p, list, tab, k);
    v->n = p->nrow - v->first;
}

static int build(Cpu *c, Page *p, uint64_t list) {
    memset(p, 0, sizeof *p);
    p->list = list, p->list_index = rd32(list + 0xc), p->focus = -1;
    uint64_t secs = rd64(list + 0x5a8), sec = secs && rd32(list + 0x5b0) > 0 ? rd64(secs) : 0;
    if (!sec || !rd64(sec + 0x508) || !rd64(sec + 0x4e0)) {
        rt_log("settings_page: the game's Settings list has no section for the PC page");
        return 0;
    }
    uint64_t r0 = rd32(sec + 0x4f0) > 0 ? rd64(rd64(sec + 0x4e8)) : 0;
    p->row_vis = r0 ? rd8(r0 + WIDGET_VISIBILITY) : 4;
    p->sec.w = sec, p->sec.w_index = rd32(sec + 0xc);
    for (int tab = 0; tab < settings_tab_count() && tab < TAB_MAP && p->nview < VIEWS_MAX - 1; tab++)
        add_view(c, p, list, tab);
    p->ngroups = p->nview;
    add_view(c, p, list, TAB_MAP);   // a row per input.c action, Reset all bindings
    p->apply = add_row(c, p, list, -1, 0);   // last in the section, so it ends every view
    if (p->apply < 0 || !p->ngroups) return 0;
    make_help(c, p, list);
    for (int i = 0; i < p->nview; i++) {
        View *v = &p->view[i];
        v->rows = gmalloc(c, (uint64_t)(v->n + 1) * 8);
        if (!v->rows) return 0;
        for (int k = 0; k < v->n; k++) wr64(v->rows + 8 * (uint64_t)k, p->row[v->first + k].w);
        wr64(v->rows + 8 * (uint64_t)v->n, p->row[p->apply].w);
    }
    for (int i = 0; i < p->nrow; i++) {
        PRow *r = &p->row[i];
        if (!r->value) continue;
        wr8(r->value + 0x538, 0);   // left / right stop at the ends, as settings_step does
        const Row *row = r->tab >= 0 ? &settings_tabs[r->tab].rows[r->row] : NULL;
        // An action row that steps (Warp), and a binding (left / right switch the column), get their text twice and
        // wrap round, so the value widget shows both arrows.
        int steps = row && ((row->act && row->act->step) || row->bind);
        set_choices(c, r->value, row && !row->act && !row->bind ? row->n : steps ? 2 : 1);
        if (steps) wr8(r->value + 0x538, 1);
    }
    rt_log("settings_page: built %d group(s), %d row(s) in the game's first section of list %#llx", p->ngroups,
           p->nrow, (unsigned long long)list);
    return 1;
}

static int page_valid(Page *p) { return p->nview > 0 && obj_alive(p->sec.w, p->sec.w_index); }

static int is_ours(Page *p, uint64_t w) {
    for (int i = 0; i < p->nrow; i++)
        if (p->row[i].w == w) return 1;
    return 0;
}

// The rows the list shows now: the view's, then Apply. k is a place of the cursor.
static int vcount(const Page *p) { return p->view[p->v].n + 1; }
static int vrow(const Page *p, int k) {
    const View *v = &p->view[p->v];
    return k < v->n ? v->first + k : p->apply;
}
static int in_view(const Page *p, int i) {
    const View *v = &p->view[p->v];
    return (i >= v->first && i < v->first + v->n) || i == p->apply;
}

static void hide(Cpu *c, Page *p, uint64_t w) {
    if (!w || rd8(w + WIDGET_VISIBILITY) == VIS_COLLAPSED || p->nhidden >= HIDDEN_MAX) return;
    p->hidden[p->nhidden].w = w, p->hidden[p->nhidden++].vis = rd8(w + WIDGET_VISIBILITY);
    set_visible(c, w, VIS_COLLAPSED);
}

static void ftext_ref(const uint8_t *t, int d) {
    uint64_t ctl;
    memcpy(&ctl, t + 8, 8);
    if (ctl) __atomic_add_fetch((int32_t *)(uintptr_t)(ctl + 8), d, __ATOMIC_ACQ_REL);
}

// A widget's render translation x, handed to its Slate widget only when it changes.
static void set_translation_x(Cpu *c, uint64_t w, float x) {
    float *t = (float *)(uintptr_t)(w + WIDGET_TRANSLATION);
    if (!w || t[0] == x) return;
    t[0] = x;
    rt_call(c, g_base + WIDGET_TRANSFORM, 1, w);
}

// Our rows and title shown, the list moved left for the help window, the game's collapsed; or the other way round.
static void show(Cpu *c, Page *p, int ours) {
    if (ours == p->shown) return;
    Section *s = &p->sec;
    if (ours) {
        int32_t n = p->active ? p->game_nsec : rd32(p->list + 0x5b0);
        uint64_t secs = rd64(p->list + 0x5a8);
        p->nhidden = 0;
        for (int i = 1; i < n; i++) hide(c, p, rd64(secs + 8 * (uint64_t)i));
        static uint64_t slots[512];
        uint64_t cls[4] = {rd64(s->w + 0x508), rd64(s->w + 0x518), rd64(s->w + 0x520), rd64(s->w + 0x528)};
        int ns = panel_slots(rd64(s->w + 0x4e0), slots, 512);
        for (int k = 0; k < ns; k++) {
            uint64_t w = rd64(slots[k] + 0x30);
            if (!w || is_ours(p, w)) continue;
            for (int j = 0; j < 4; j++)
                if (cls[j] && rd64(w + 0x10) == cls[j]) hide(c, p, w);
        }
        uint64_t tb = rd64(s->w + 0x4d8);
        if (tb && !s->title_saved) {
            memcpy(s->title, (const void *)(uintptr_t)(tb + TEXT_OFF), 0x18);
            ftext_ref(s->title, 1);
            s->title_saved = 1;
        }
        p->title[0] = 0;   // sync puts ours in
        for (int i = 0; i < p->nrow; i++) set_visible(c, p->row[i].w, in_view(p, i) ? p->row_vis : VIS_COLLAPSED);
        if (p->help_w) {   // the list's bounds would clip the rows moved left and the help window; sync shows it
            if (!p->clip_saved) p->clip = rd8(p->list + WIDGET_CLIPPING), p->clip_saved = 1;
            rt_call(c, g_base + WIDGET_SET_CLIPPING, 2, p->list, (uint64_t)0);
            set_translation_x(c, p->area, -AREA_SHIFT);
        }
        p->focus = -1;
    } else {
        for (int i = 0; i < p->nrow; i++) set_visible(c, p->row[i].w, VIS_COLLAPSED);
        set_visible(c, p->help_w, VIS_COLLAPSED);
        set_translation_x(c, p->area, 0);
        if (p->clip_saved) rt_call(c, g_base + WIDGET_SET_CLIPPING, 2, p->list, (uint64_t)p->clip), p->clip_saved = 0;
        for (int i = 0; i < p->nhidden; i++) set_visible(c, p->hidden[i].w, p->hidden[i].vis);
        p->nhidden = 0;
        if (s->title_saved) {
            rt_call(c, g_base + TEXT_SET, 2, rd64(s->w + 0x4d8), (uint64_t)(uintptr_t)s->title);
            ftext_ref(s->title, -1);
            s->title_saved = 0;
        }
    }
    p->shown = ours;
}

static const char *es(const char *en, const char *es_text) { return menu_spanish() ? es_text : en; }

// Markup of the game's rich text (UCarrotRichTextBlock): the L and R button icons, at the scale of the footer's
// guides, and the highlight colour as the game's own texts take it (its colour table gives every category we tried
// the same pale yellow-green), ended by the text's own colour.
#define ICON_L "[PictureFont:IconData key=\"Variable_L_Button\" scale=\"0.76\"/]"
#define ICON_R "[PictureFont:IconData key=\"Variable_R_Button\" scale=\"0.76\"/]"
#define HIGHLIGHT "[UE:AutoColor category=\"Player\" name=\"Default\"]"
#define HIGHLIGHT_END "[UE:DefaultColor]"

// A widget's height as it would be laid out now.
static float desired_h(Cpu *c, uint64_t w) {
    float h;
    rt_call(c, g_base + WIDGET_PREPASS, 1, w);
    rt_call(c, g_base + WIDGET_DESIRED, 1, w);
    memcpy(&h, &c->v[1], 4);
    return h;
}

// The value widget's look: greyed (arrows hidden, the box's greyed animation, left / right off) or not.
static void set_off(Cpu *c, PRow *r, int off) {
    if (r->off == off || !r->value) return;
    r->off = off;
    rt_call(c, g_base + VALUE_ARROWS, 2, r->value, (uint64_t)!off);
    rt_call(c, g_base + VALUE_ENABLE, 2, r->value, (uint64_t)!off);
    wr8(r->value + 0x548, (uint8_t)!off);
}

// Shows choice idx (custom text when idx < 0 or text is given) in the value widget.
static void show_value(Cpu *c, PRow *r, int idx, const char *custom) {
    wr32(r->value + 0x53c, idx < 0 ? 0 : idx);
    rt_call(c, rd64(rd64(r->value) + 0x5a8), 1, r->value);
    if (custom) set_text(c, rd64(r->value + 0x510), custom);
}

static void set_label(Cpu *c, PRow *r, const char *lab) {
    if (strcmp(lab, r->label)) snprintf(r->label, sizeof r->label, "%s", lab), set_text(c, rd64(r->w + 0x4d8), lab);
}

// The help of a row: an environment override, a restart due, why it has no effect, else its description.
static int capturing(int a, int dev);
static int bind_dev(const Page *p, int a) { return p->col == BIND_PAD && input_action_has_pad(a) ? BIND_PAD : BIND_KEY; }

// A Map controls row's help: a capture waiting, an input refused, an environment override, else how the page works.
static const char *bind_help(const Page *p, int a, char *buf, size_t cap) {
    int dev = bind_dev(p, a);
    const char *label = input_action_label(a);
    if (p->col == BIND_PAD && !input_action_has_pad(a)) {
        return es("The gamepad's stick always works for this direction; only keys can be added to it.",
                  "La palanca del mando siempre sirve para esta dirección; solo se le pueden añadir teclas.");
    } else if (capturing(a, dev)) {
        snprintf(buf, cap, dev == BIND_KEY ? es("Press the key for %s. Escape cancels.",
                                                "Pulsa la tecla para %s. Escape cancela.")
                                           : es("Press the gamepad button or trigger for %s. Escape cancels.",
                                                "Pulsa el botón o gatillo del mando para %s. Escape cancela."), label);
    } else if (ld32(&settings_locked_binding) == 1 + a * 2 + dev) {
        snprintf(buf, cap, "%s", es("That input is locked to another action by an environment variable. Choose a "
                                    "different input.", "Esa entrada está fijada a otra acción por una variable de "
                                    "entorno. Elige otra."));
    } else if (cfg_from_env(input_bind_cfg(a, dev))) {
        snprintf(buf, cap, es("%s is set in the environment, which wins over this page.",
                              "%s está definido en el entorno, que tiene prioridad sobre esta página."),
                 input_bind_cfg(a, dev));
    } else {
        snprintf(buf, cap, "%s", es("Left / Right switch between the keyboard and the gamepad. A, then press the new "
                                    "key or button. X clears. Changes wait for Apply.",
                                    "Izquierda / derecha cambian entre teclado y mando. A y luego pulsa la nueva tecla "
                                    "o botón. X borra. Los cambios esperan a Aplicar."));
    }
    return buf;
}

static const char *row_help(const Page *p, PRow *r, char *buf, size_t cap) {
    if (r->tab < 0) return es("Saves every change to settings.ini.", "Guarda todos los cambios en settings.ini.");
    const Row *row = &settings_tabs[r->tab].rows[r->row];
    if (row->bind) return bind_help(p, row->bind - 1, buf, cap);
    if (row->act) return menu_label(row->desc);
    if (cfg_from_env(row->key)) {
        snprintf(buf, cap, es("%s is set in the environment, which wins over this page.",
                              "%s está definido en el entorno, que tiene prioridad sobre esta página."), row->key);
        return buf;
    }
    if (!settings_pending[r->tab][r->row] && settings_restart_due(r->tab, r->row))
        return es("Saved. The game uses this value from its next start: quit the game and start it again.",
                  "Guardado. El juego usa este valor desde su próximo inicio: sal del juego y vuelve a abrirlo.");
    const char *unused = settings_row_unused(row);
    return unused ? menu_label(unused) : menu_help(row->key, row->desc);
}

// A widget's render translation (x kept, y given), handed to its Slate widget only when it changes.
static void set_translation_y(Cpu *c, uint64_t w, float y) {
    float *t = (float *)(uintptr_t)(w + WIDGET_TRANSLATION);
    if (t[1] == y) return;
    t[1] = y;
    rt_call(c, g_base + WIDGET_TRANSFORM, 1, w);
}

// The tab bar stays at the top while the rows scroll: the list scrolls by whole rows, from the first row shown under
// the title, which moves down by as much as the content moves up. The scroll box's own scrolling (the game's, on each
// focus) shows the rows with the title as one more item that scrolls away, so this puts the content back where ours
// wants it every frame. Rows above the first are hidden, as they would show through the title: it has no background,
// and the rows after it in the section draw over it. The first row moves up to the focused one, down until the rows
// from it to the focused one fit under the title, and up again while the rows from the one above it to the last fit.
static void pin(Cpu *c, Page *p) {
    uint64_t sb = rd64(p->list + 0x5a0), con = sb ? rd64(sb + 0x500) : 0, tb = rd64(p->sec.w + 0x4d8);
    uint64_t title = tb && rd64(tb + 0x28) ? rd64(rd64(tb + 0x28) + 0x28) : 0;   // the text's slot, its canvas
    int n = vcount(p), cur = rd32(p->list + 0x540);
    if (!con || !title || !p->heights || rd64(sb + 0x518) != p->heights || cur < 0 || cur >= n) return;
    const float *h = (const float *)(uintptr_t)p->heights + 1;   // the view's rows; h[-1] is the title
    float gap = *(float *)(uintptr_t)(sb + 0x538), room = *(float *)(uintptr_t)(sb + 0x558) - h[-1] - gap;
    int first = p->first < 0 ? 0 : p->first >= n ? n - 1 : p->first;
    if (cur < first) first = cur;
    for (;;) {   // down until first .. cur fit
        float used = -gap;
        for (int k = first; k <= cur; k++) used += h[k] + gap;
        if (used <= room || first == cur) break;
        first++;
    }
    while (first > 0) {   // up while first - 1 .. the last fit
        float used = -gap;
        for (int k = first - 1; k < n; k++) used += h[k] + gap;
        if (used > room) break;
        first--;
    }
    float off = 0;
    for (int k = 0; k < first; k++) off += h[k] + gap;
    if (first != p->first)
        for (int k = 0; k < n; k++) set_visible(c, p->row[vrow(p, k)].w, k < first ? VIS_HIDDEN : p->row_vis);
    p->first = first;
    float *t = (float *)(uintptr_t)(con + WIDGET_TRANSLATION);
    if (t[1] != -off) {
        set_translation_y(c, con, -off);
        rt_call(c, g_base + SCROLL_BAR, 1, sb);
    }
    set_translation_y(c, title, off);
}

// The title back where the game lays it out, for the game's page.
static void unpin(Cpu *c, Page *p) {
    uint64_t tb = rd64(p->sec.w + 0x4d8);
    if (tb && rd64(tb + 0x28) && rd64(rd64(tb + 0x28) + 0x28)) set_translation_y(c, rd64(rd64(tb + 0x28) + 0x28), 0);
}

// The texts each row shows, from the model: label (marked * while its change waits for Apply), value, greyed rows,
// "(restart)" after a value read only at the start, and the focused row's help.
static void sync(Cpu *c, Page *p) {
    char buf[1024], lab[96], val[128], vbuf[128];
    // The section's title: the group and its place among them, or Map controls and its column.
    if (p->map) snprintf(buf, sizeof buf, "%s: %s", menu_label("Map controls"),
                         p->col == BIND_PAD ? es("gamepad", "mando") : es("keyboard", "teclado"));
    else {   // the groups side by side between L and R, the one shown in the game's highlight colour
        const char *gap = p->ngroups > 5 ? "   " : "      ";   // six (Debug on) fit the section in Spanish too
        size_t o = (size_t)snprintf(buf, sizeof buf, "%s  ", ICON_L);
        for (int g = 0; g < p->ngroups && o < sizeof buf; g++) {
            const char *name = menu_label(settings_tabs[p->view[g].tab].name);
            o += (size_t)snprintf(buf + o, sizeof buf - o, g == p->v ? "%s" HIGHLIGHT "%s" HIGHLIGHT_END : "%s%s",
                                  g ? gap : "", name);
        }
        if (o < sizeof buf) snprintf(buf + o, sizeof buf - o, "  %s", ICON_R);
    }
    if (strcmp(buf, p->title)) snprintf(p->title, sizeof p->title, "%s", buf), set_text(c, rd64(p->sec.w + 0x4d8), buf);
    for (int k = 0; k < vcount(p); k++) {
        PRow *r = &p->row[vrow(p, k)];
        if (r->tab < 0) {
            int n = settings_pending_count();
            set_label(c, r, menu_label("Apply"));
            if (!n) snprintf(buf, sizeof buf, "-");
            else if (n == 1) snprintf(buf, sizeof buf, "%s", es("1 change", "1 cambio"));
            else snprintf(buf, sizeof buf, es("%d changes", "%d cambios"), n);
            if (strcmp(buf, r->value_text)) {
                snprintf(r->value_text, sizeof r->value_text, "%s", buf);
                put_choice(c, r->value, 0, buf);
                show_value(c, r, 0, NULL);
            }
            set_off(c, r, 0);
            continue;
        }
        const Row *row = &settings_tabs[r->tab].rows[r->row];
        if (row->bind) {   // a binding: the column's inputs, the label marked * while a change waits
            int a = row->bind - 1, dev = bind_dev(p, a), stick = p->col == BIND_PAD && !input_action_has_pad(a);
            int pending = settings_bind[a][BIND_KEY] || settings_bind[a][BIND_PAD];
            snprintf(lab, sizeof lab, "%s%s", input_action_label(a), pending ? " *" : "");
            set_label(c, r, lab);
            if (stick) snprintf(val, sizeof val, "%s", input_action_label(a)[0] == 'L' ? es("Left stick", "Palanca izq.")
                                                                                      : es("Right stick", "Palanca der."));
            else if (capturing(a, dev)) snprintf(val, sizeof val, "%s", dev == BIND_KEY ? es("Press a key", "Pulsa una tecla")
                                                                                       : es("Press a button", "Pulsa un botón"));
            else input_bind_text(dev, settings_shown_bind(a, dev), val, sizeof val, 24);
            for (char *q = val; *q; q++) if (*q == '[' || *q == ']') *q = *q == '[' ? '(' : ')';   // markup to the rich text
            if (strcmp(val, r->value_text)) {
                snprintf(r->value_text, sizeof r->value_text, "%s", val);
                put_choice(c, r->value, 0, val), put_choice(c, r->value, 1, val);
                show_value(c, r, 0, NULL);
            }
            set_off(c, r, stick || cfg_from_env(input_bind_cfg(a, dev)));
            continue;
        }
        if (row->act) {   // an action row: its text, arrows only when it steps
            set_label(c, r, menu_label(row->label));
            const char *v = menu_label(row->act->text(buf, sizeof buf));
            if (!*v) v = es("Restore", "Restablecer");   // Restore defaults: its action has no value to show
            if (strcmp(v, r->value_text)) {
                snprintf(r->value_text, sizeof r->value_text, "%s", v);
                put_choice(c, r->value, 0, v);
                if (row->act->step) put_choice(c, r->value, 1, v);
                show_value(c, r, 0, NULL);
            }
            if (!row->act->step) rt_call(c, g_base + VALUE_ARROWS, 2, r->value, (uint64_t)0);
            continue;
        }
        int pending = settings_pending[r->tab][r->row] != 0;
        snprintf(lab, sizeof lab, "%s%s", menu_label(row->label), pending ? " *" : "");
        set_label(c, r, lab);
        int idx = settings_shown_index(r->tab, r->row), changed = 0;
        for (int k = 0; k < row->n; k++) {
            const char *s = menu_value(settings_row_text(row, k, buf, sizeof buf), vbuf, sizeof vbuf);
            uint64_t e = rd64(r->value + 0x528) + (uint64_t)k * 0x18, t = text(c, s);
            if (t && rd64(e) != rd64(t)) put_choice(c, r->value, k, s), changed = 1;
        }
        int due = !pending && settings_restart_due(r->tab, r->row);
        const char *v = menu_value(settings_row_text(row, idx, buf, sizeof buf), vbuf, sizeof vbuf);
        if (due) snprintf(val, sizeof val, "%s %s", v, es("(restart)", "(reiniciar)"));
        else snprintf(val, sizeof val, "%s", v);
        if (idx != r->shown || changed || strcmp(val, r->value_text)) {
            r->shown = idx;
            snprintf(r->value_text, sizeof r->value_text, "%s", val);
            show_value(c, r, idx, idx < 0 || due ? val : NULL);
        }
        set_off(c, r, settings_row_unused(row) != NULL);
    }
    // The focused row's help in the help window: the row's name in the highlight colour, then its help.
    int cur = rd32(p->list + 0x540);
    if (cur < 0 || cur >= vcount(p)) return;
    int at = vrow(p, cur);
    PRow *r = &p->row[at];
    char hb[256], wrapped[1024], name[96];
    wrap_help(row_help(p, r, hb, sizeof hb), wrapped, sizeof wrapped, HELP_CHARS);
    snprintf(name, sizeof name, "%s", r->label);
    size_t nl = strlen(name);
    if (nl > 2 && !strcmp(name + nl - 2, " *")) name[nl - 2] = 0;   // the pending mark stays on the row
    snprintf(buf, sizeof buf, HIGHLIGHT "%s" HIGHLIGHT_END "\n%s", name, wrapped);
    if (at == p->focus && !strcmp(buf, p->help)) return;
    p->focus = at;
    snprintf(p->help, sizeof p->help, "%s", buf);
    int lines = 1;
    for (const char *q = buf; *q; q++) lines += *q == '\n';
    float bg_h = 160.0f + (float)(lines > 2 ? lines - 2 : 0) * 64.0f;   // two lines fit the game's box; 64 units a line more
    if (p->help_bg) {
        float size[2] = {HELP_W, bg_h};
        memset(&c->v[0], 0, 16), memset(&c->v[1], 0, 16);
        memcpy(&c->v[0], &size[0], 4), memcpy(&c->v[1], &size[1], 4);
        rt_call(c, g_base + CANVAS_SLOT_SIZE, 1, p->help_bg);
    }
    if (p->help_w) set_text(c, rd64(p->help_w + 0x500), buf), set_visible(c, p->help_w, p->row_vis);
    // The scroll box: the items' heights as laid out now (the section's title, then the view's rows), which pin
    // scrolls by.
    uint64_t sb = rd64(p->list + 0x5a0);
    if (!sb || !p->heights || rd64(sb + 0x518) != p->heights) return;
    int n = vcount(p);
    float *h = (float *)(uintptr_t)p->heights, gap = *(float *)(uintptr_t)(sb + 0x538), rows = 0;
    for (int k = 0; k < n; k++) {
        h[1 + k] = desired_h(c, p->row[vrow(p, k)].w);
        rows += h[1 + k];
    }
    float t = desired_h(c, p->sec.w) - rows;   // the section's title and line, and its own margins
    if (t > 0) h[0] = t;
    *(float *)(uintptr_t)(sb + 0x550) = h[0] + rows + gap * (float)n;   // n + 1 items
    place_help(c, p, h[0] + gap, bg_h);
    pin(c, p);
}

// ---- the footer guide: one rich text of the game's whose guides are each an icon (markup in brackets) and a label.
// Ours keeps the game's markup and puts our labels in their places, by position: change (the stick), Apply (Y), Back.
// On a group's page a guide for L and R comes first, in the markup and scale of the game's guides.
static int display_string(Cpu *c, uint64_t ftext, char *out, size_t cap) {
    uint64_t td = rd64(ftext);
    out[0] = 0;
    if (!mem_guest_readable(td, 16) || !mem_guest_readable(rd64(td), 0x20)) return 0;
    uint64_t fs = rt_call(c, rd64(rd64(td) + 0x18), 1, td);   // ITextData::GetDisplayString
    if (!mem_guest_readable(fs, 16)) return 0;
    uint64_t data = rd64(fs);
    int32_t num = rd32(fs + 8);
    if (num <= 0 || !mem_guest_readable(data, (uint64_t)num * 2)) return 0;
    size_t k = 0;
    for (int i = 0; i < num - 1 && k + 4 < cap; i++) {   // UTF-16 to UTF-8 (the Basic Multilingual Plane)
        uint16_t u = ((const uint16_t *)(uintptr_t)data)[i];
        if (u < 0x80) out[k++] = (char)u;
        else if (u < 0x800) out[k++] = (char)(0xc0 | u >> 6), out[k++] = (char)(0x80 | (u & 0x3f));
        else out[k++] = (char)(0xe0 | u >> 12), out[k++] = (char)(0x80 | (u >> 6 & 0x3f)), out[k++] = (char)(0x80 | (u & 0x3f));
    }
    out[k] = 0;
    return 1;
}

static int footer_labels(const char *game, char *out, size_t cap, int map) {
    const char *labels[3] = {map ? es("Keyboard / Gamepad", "Teclado / Mando") : es("Change", "Cambiar"),
                             menu_label("Apply"), menu_label("Back")};
    size_t o = 0;
    int n = 0;
    if (!map)
        o = (size_t)snprintf(out, cap, ICON_L ICON_R " %s    ", menu_label("Tab"));
    if (o >= cap) o = cap - 1;
    for (const char *q = game; *q && o + 1 < cap;) {
        if (*q == '[') {   // markup: kept
            const char *e = strchr(q, ']');
            size_t len = e ? (size_t)(e - q) + 1 : strlen(q);
            if (o + len >= cap) break;
            memcpy(out + o, q, len), o += len, q += len;
            continue;
        }
        size_t len = strcspn(q, "[");
        const char *t = q, *end = q + len;
        while (t < end && *t == ' ') t++;
        if (t == end || n >= 3) {   // spaces between guides, or a guide more than ours: kept
            if (o + len >= cap) break;
            memcpy(out + o, q, len), o += len;
        } else {
            size_t trail = 0;
            while (end - trail > t && end[-1 - (ptrdiff_t)trail] == ' ') trail++;
            o += (size_t)snprintf(out + o, cap - o, "%.*s%s%.*s", (int)(t - q), q, labels[n++], (int)trail, end - trail);
            if (o >= cap) o = cap - 1;
        }
        q = end;
    }
    out[o] = 0;
    return n == 3;
}

// The footer of the menu showing the page (the Options menu widget's +0x518, its text block at +0x4e0), checked by
// the class of a text block of ours. Ours goes in when the game's is there; leave() puts the game's back.
static void footer_sync(Cpu *c, Page *p, uint64_t menu) {
    uint64_t f = menu && mem_guest_readable(menu + 0x518, 8) ? rd64(menu + 0x518) : 0;
    uint64_t blk = f && mem_guest_readable(f + 0x4e0, 8) ? rd64(f + 0x4e0) : 0;
    uint64_t label = p->nrow ? rd64(p->row[0].w + 0x4d8) : 0;
    if (!blk || !label || !mem_guest_readable(blk, TEXT_OFF + 0x18) || rd64(blk + 0x10) != rd64(label + 0x10)) return;
    static char game[2048], ours[2048];
    if (p->footer == blk && p->footer_saved) {
        uint64_t mine = text(c, ours);
        if (mine && rd64(blk + TEXT_OFF) == rd64(mine)) {
            if (p->footer_map == p->map) return;
            // the other view's labels, on the game's text kept
            if (!display_string(c, (uint64_t)(uintptr_t)p->footer_text, game, sizeof game) ||
                !footer_labels(game, ours, sizeof ours, p->map)) return;
            p->footer_map = p->map;
            set_text(c, blk, ours);
            return;
        }
    }
    if (!display_string(c, blk + TEXT_OFF, game, sizeof game) || !footer_labels(game, ours, sizeof ours, p->map)) return;
    if (p->footer_saved) ftext_ref(p->footer_text, -1);
    memcpy(p->footer_text, (const void *)(uintptr_t)(blk + TEXT_OFF), 0x18);
    ftext_ref(p->footer_text, 1);
    p->footer = blk, p->footer_saved = 1, p->footer_map = p->map;
    set_text(c, blk, ours);
}

static void footer_restore(Cpu *c, Page *p) {
    if (!p->footer_saved) return;
    rt_call(c, g_base + TEXT_SET, 2, p->footer, (uint64_t)(uintptr_t)p->footer_text);
    ftext_ref(p->footer_text, -1);
    p->footer_saved = 0, p->footer = 0;
}

// ---- prompts in the game's dialog
// The game's own Settings page asks its revert question (main+0x249b6d0): a dialog request (DLG_NEW, 0x230 bytes;
// +0x3c the dialog type, +0x40 the callback its answer goes to, +0x1e0 the player) handed to the request bus. Our
// prompts send the same request with our callback's list and put our message and buttons into the dialog widget once
// it shows the request: the type is asked by that page alone and answered only through the callback the request
// carries, so nothing else in the game acts on the answer. UCmnDialogWidget: +0x578 the overlay (its vertical box:
// the message, a spacer, the box of four buttons), +0x570 the buttons in use, +0x590 the last button the cursor goes
// down to (0 to 3), +0x5f0 the cursor, +0x5f4 the dialog type. A button answers with its +0x4f8 and +0x500 (we put our
// ids in +0x500); B answers as the button the type keeps for cancel does, the second (main+0x23ad2c0 reads its index
// from the type's row), so each prompt puts its way back there.
#define DLG_NEW 0x1e63b10u          // the dialog request's constructor
#define DLG_BIND 0x249db90u         // binds a result callback into the request's +0x40 (dest, functor)
#define DLG_RESULT 0x249db70u       // the Settings list's result callback (list, answer +0x4f8, answer +0x500)
#define DLG_BUS 0x93be090u          // [[DLG_BUS]+0xa58]: the request bus; its vtable +0 takes a request
#define DLG_DECIDE 0x23ac960u       // UCmnDialogWidget: answers with the button at +0x5f0 and closes
#define DLG_TICK 0x23ab950u         // UCmnDialogWidget's per-frame update (widget, s0 seconds), its vtable +0x360 only
#define DLG_TYPE 91                 // the type of the game's Settings page's revert question
#define DLG_ID 100                  // our buttons' answers: DLG_ID + the button
enum { ASK_NONE, ASK_LEAVE, ASK_KEEP, ASK_FAILED };
static struct {
    int ask;          // the prompt asked, ASK_NONE when none is out
    uint64_t list;    // the Settings list that asked
    uint64_t w;       // the dialog widget once it shows ours
    int closing;      // we closed it (the display prompt timed out): its answer is dropped
    char msg[600];    // the message it shows
} g_ask;
static int g_wait_apply;      // Apply is out to the window thread
static int g_leave_after;     // the leave prompt's Apply: the page closes once Apply is done
static int g_leave_now;       // the page closes at the next update
static int g_fail_reason;     // settings_save_failed when Apply failed: 1 settings.ini, 2 the window
static volatile int g_applied, g_keep;   // window thread: Apply or the display prompt is done; game thread: keep (1), revert (2)
static GuestFn dlg_tick_original, dlg_result_original;

static uint64_t slot_content(uint64_t panel, int i) {   // UPanelSlot::Content (+0x30) of a panel's slot i
    uint64_t sl[16];
    int n = panel ? panel_slots(panel, sl, 16) : 0;
    return i < n ? rd64(sl[i] + 0x30) : 0;
}

static void ask(Cpu *c, uint64_t list, int kind) {
    uint64_t bus = rd64(g_base + DLG_BUS), req = gmalloc(c, 0x230);
    bus = bus ? rd64(bus + 0xa58) : 0;
    if (!bus || !req) {
        rt_log("settings_page: cannot ask the game's dialog");
        return;
    }
    rt_call(c, g_base + DLG_NEW, 1, req);
    wr8(req + 0x3c, DLG_TYPE), wr8(req + 0x130, 1), wr8(req + 0x175, 2);   // as main+0x249b6d0 sets them
    wr32(req + 0x1e0, rd32(list + 0x3c4));
    // The functor main+0x249db90 copies: the function, its this-adjustment, the object.
    uint64_t f[3] = {g_base + DLG_RESULT, 0, list};
    rt_call(c, g_base + DLG_BIND, 2, req + 0x40, (uint64_t)(uintptr_t)f);
    rt_call(c, rd64(rd64(bus)), 2, bus, req);
    g_ask.ask = kind, g_ask.list = list, g_ask.w = 0, g_ask.closing = 0, g_ask.msg[0] = 0;
}

static const char *ask_message(char *out, size_t cap) {
    char a[200], b[400];
    if (g_ask.ask == ASK_LEAVE) {
        int n = settings_pending_count();
        snprintf(a, sizeof a, "%s", menu_label("Apply your changes?"));
        snprintf(b, sizeof b, es("%d %s not applied", "%d %s sin aplicar"), n,
                 menu_spanish() ? (n == 1 ? "cambio" : "cambios") : (n == 1 ? "change" : "changes"));
    } else if (g_ask.ask == ASK_KEEP) {
        uint64_t until = __atomic_load_n(&settings_preview_until, __ATOMIC_ACQUIRE), now = plat_now_ns();
        unsigned left = until > now ? (unsigned)((until - now + 999999999) / 1000000000) : 0;
        snprintf(a, sizeof a, "%s", menu_label("Keep display settings?"));
        snprintf(b, sizeof b, es("Reverting in %u seconds", "Se restaura en %u segundos"), left);
    } else {
        snprintf(a, sizeof a, "%s", menu_label("Could not apply"));
        wrap_help(menu_label(g_fail_reason == 2 ?
                  "The window could not switch modes. Try another mode or size. Your changes are still waiting." :
                  "Could not save settings.ini. Check the profile folder and its permissions, then apply again. "
                  "Your changes are still waiting."), b, sizeof b, 66);
    }
    snprintf(out, cap, "%s\n%s", a, b);
    return out;
}

// Our message and buttons in the dialog; the message again whenever it changes (the display prompt's countdown).
static void ask_show(Cpu *c, uint64_t d) {
    char m[600];
    ask_message(m, sizeof m);
    uint64_t vb = slot_content(rd64(d + 0x578), 0), box = slot_content(vb, 2);
    if (strcmp(m, g_ask.msg)) {
        snprintf(g_ask.msg, sizeof g_ask.msg, "%s", m);
        set_text(c, slot_content(vb, 0), m);
    }
    if (g_ask.w == d) return;
    g_ask.w = d;
    static const char *const names[][3] = {
        {0}, {"Apply", "Keep editing", "Discard"}, {"Keep", "Revert"}, {"Apply again", "OK"}};
    int n = g_ask.ask == ASK_LEAVE ? 3 : 2;
    uint64_t first = slot_content(box, 0);
    uint8_t vis = first ? rd8(first + WIDGET_VISIBILITY) : 3;
    for (int i = 0; i < 4; i++) {
        uint64_t b = slot_content(box, i);
        if (!b) break;
        if (i >= n) {
            set_visible(c, b, VIS_COLLAPSED);
            continue;
        }
        set_visible(c, b, vis);
        wr64(b + 0x4f8, 0), wr32(b + 0x500, DLG_ID + i);
        uint64_t tree = rd64(b + 0x1e8), root = tree ? rd64(tree + 0x28) : 0;
        set_text(c, slot_content(root, 1), menu_label(names[g_ask.ask][i]));
    }
    wr32(d + 0x570, n), wr8(d + 0x590, (uint8_t)(n - 1)), wr32(d + 0x5f0, 0);
}

static void request_apply(void);

// The answer: i is the button (B answers 1), -1 none of ours.
static void answered(Cpu *c, int i) {
    int kind = g_ask.ask;
    g_ask.ask = ASK_NONE, g_ask.w = 0;
    if (g_ask.closing) return;
    rt_log("settings_page: prompt %d answered %d", kind, i);
    if (kind == ASK_LEAVE && i == 0) {
        g_leave_after = 1, g_wait_apply = 1;
        request_apply();
    } else if (kind == ASK_LEAVE && i == 2) {
        settings_discard();
        g_leave_now = 1;
    } else if (kind == ASK_KEEP) {
        __atomic_store_n(&g_keep, i == 0 ? 1 : 2, __ATOMIC_RELEASE);
        g_wait_apply = 1;
    } else if (kind == ASK_FAILED && i == 0) {   // Apply again
        g_wait_apply = 1;
        request_apply();
    } else if (kind == ASK_FAILED) {
        g_leave_after = 0;
    }
    (void)c;
}

// Each update of the page or of the dialog: what Apply left to ask, the countdown, closing the page.
static void prompts_tick(Cpu *c, uint64_t list) {
    if (g_ask.ask == ASK_KEEP && g_ask.w && !g_ask.closing && !menu_previewing()) {
        // The window went back on its own: close the prompt on Revert, its answer dropped.
        g_ask.closing = 1;
        wr32(g_ask.w + 0x5f0, 1);
        rt_call(c, g_base + DLG_DECIDE, 1, g_ask.w);
        rt_log("settings_page: display prompt timed out");
    }
    if (g_ask.ask) return;
    if (g_wait_apply && __atomic_exchange_n(&g_applied, 0, __ATOMIC_ACQ_REL)) g_wait_apply = 0;
    if (g_wait_apply) return;
    if (menu_previewing()) {
        g_wait_apply = 1;   // the answer comes back as g_applied
        ask(c, list, ASK_KEEP);
    } else if (ld32(&settings_save_failed)) {
        g_fail_reason = ld32(&settings_save_failed);
        st32(&settings_save_failed, 0);
        ask(c, list, ASK_FAILED);
    } else if (g_leave_after) {
        g_leave_after = 0, g_leave_now = 1;
    }
}

static void dlg_widget_tick(Cpu *c) {
    uint64_t d = c->x[0];
    dlg_tick_original(c);
    if (!g_ask.ask || rd8(d + 0x5f4) != DLG_TYPE || rd32(d + 0x570) <= 0) return;
    Regs r;
    regs_save(c, &r);
    if (!g_ask.closing) ask_show(c, d);
    prompts_tick(c, g_ask.list);
    regs_load(c, &r);
}

static void dlg_result(Cpu *c) {
    if (!g_ask.ask || c->x[0] != g_ask.list) {
        __attribute__((musttail)) return dlg_result_original(c);
    }
    int id = (int)(uint32_t)c->x[2];
    answered(c, id >= DLG_ID && id < DLG_ID + 4 ? id - DLG_ID : -1);
}

// Window thread (menu.c menu_check_display): Apply, or the display prompt's answer, is done.
void settings_page_applied(void) { __atomic_store_n(&g_applied, 1, __ATOMIC_RELEASE); }
int settings_page_take_keep(void) { return __atomic_exchange_n(&g_keep, 0, __ATOMIC_ACQ_REL); }

static void bind_codes(Cpu *c, uint64_t list) {
    uint64_t ip = rd64(list + 0x4e0);
    if (!ip) return;
    static int32_t *key;
    if (!key) key = mem_kernel_alloc(32, 16);
    static const int codes[] = {CODE_A, CODE_X, CODE_Y};
    for (int i = 0; i < 3; i++) {
        key[0] = codes[i];
        wr64((uint64_t)(uintptr_t)(key + 2), (uint64_t)(uintptr_t)key);
        uint64_t map = ip + 0xc8;
        int32_t idx = (int32_t)rt_call(c, g_base + MAP_ADD, 4, map, (uint64_t)codes[i], (uint64_t)(uintptr_t)(key + 2), (uint64_t)0);
        uint64_t slot = rd64(map) + (uint64_t)(int64_t)idx * 32 + 8;
        if (!rd32(slot + 8)) rt_call(c, g_base + DELEGATE_BIND, 3, slot, list, (uint64_t)codes[i]);
    }
}

// Room for the item heights of the longest view, and the game's heights to start each view with until sync measures
// ours: its first item (the first title) and the first row of its second section.
static void make_heights(Cpu *c, Page *p, uint64_t sb) {
    uint64_t gh = rd64(sb + 0x518);
    int32_t gn = rd32(sb + 0x520);
    int s1 = p->game_nsec > 1 ? p->sec.game_stops + 1 : -1;   // the game's second title (its own count)
    if (!gh || s1 < 1 || s1 + 1 >= gn) return;
    int most = 0;
    for (int i = 0; i < p->nview; i++)
        if (p->view[i].n + 1 > most) most = p->view[i].n + 1;
    p->heights = gmalloc(c, (uint64_t)(1 + most) * 4);
    if (!p->heights) return;
    p->hcap = 1 + most;
    p->h_title = *(float *)(uintptr_t)gh, p->h_row = *(float *)(uintptr_t)(gh + 4 * (uint64_t)(s1 + 1));
}

// Puts the view's item heights in the scroll box (sync measures them again on the next focus).
static void put_heights(Page *p, uint64_t sb) {
    int n = 1 + vcount(p);
    if (!p->heights || n > p->hcap) return;
    float *h = (float *)(uintptr_t)p->heights, gap = *(float *)(uintptr_t)(sb + 0x538);
    h[0] = p->h_title;
    for (int i = 1; i < n; i++) h[i] = p->h_row;
    wr64(sb + 0x518, p->heights), wr32(sb + 0x520, n), wr32(sb + 0x524, p->hcap);
    wr32(sb + 0x548, n), *(float *)(uintptr_t)(sb + 0x550) = p->h_title + (p->h_row + gap) * (float)(n - 1);
}

// Focuses place k of the view shown. A row keeps its focus look while its view is collapsed (set_view and leave
// mark it lit), and LIST_FOCUS takes the look from one row (+0x544) as it focuses another (+0x540), so the lit rows
// of this view hand the focus on in turn before k gets it. The Apply row is in every view, so two can be lit.
static void focus_row(Cpu *c, Page *p, int k) {
    uint64_t list = p->list;
    int prev = -1;
    for (int j = 0; j < vcount(p); j++) {
        PRow *r = &p->row[vrow(p, j)];
        if (!r->lit) continue;
        r->lit = 0;
        if (j == k) continue;
        if (prev >= 0) wr32(list + 0x544, prev), wr32(list + 0x540, j), rt_call(c, g_base + LIST_FOCUS, 1, list);
        prev = j;
    }
    wr32(list + 0x544, prev >= 0 ? prev : k), wr32(list + 0x540, k);
    rt_call(c, g_base + LIST_FOCUS, 1, list);
}

// Shows view v with the cursor on its place k: a group (L and R, back from Map controls) or Map controls (A on its
// row). The section takes the view's row array, the other views' rows collapse, and sync puts the title in.
static void set_view(Cpu *c, Page *p, int v, int k) {
    if (!p->active || v < 0 || v >= p->nview) return;
    uint64_t list = p->list, sb = rd64(list + 0x5a0);
    int cur = rd32(list + 0x540);
    if (cur >= 0 && cur < vcount(p)) p->row[vrow(p, cur)].lit = 1;
    p->focus = -1, p->help[0] = 0;
    p->v = v, p->map = p->view[v].tab == TAB_MAP, p->first = 0;
    int n = vcount(p);
    wr64(p->sec.w + 0x4e8, p->view[v].rows);
    wr32(p->sec.w + 0x4f0, n), wr32(p->sec.w + 0x4f4, n), wr32(p->sec.w + 0x4fc, n), wr32(list + 0x5e0, n);
    for (int i = 0; i < p->nrow; i++) {
        set_visible(c, p->row[i].w, in_view(p, i) ? p->row_vis : VIS_COLLAPSED);
        p->row[i].shown = -2, p->row[i].label[0] = p->row[i].value_text[0] = 0;
    }
    if (sb && rd8(sb + 0x554)) put_heights(p, sb);
    focus_row(c, p, k >= 0 && k < n ? k : 0);
    sync(c, p);
}

// The place of the Map controls row in view v.
static int map_row(const Page *p, int v) {
    const View *w = &p->view[v];
    for (int k = 0; k < w->n; k++) {
        const PRow *r = &p->row[w->first + k];
        if (settings_tabs[r->tab].rows[r->row].act == &settings_map_act) return k;
    }
    return 0;
}


static void enter(Cpu *c, uint64_t list) {
    Page *p = page_of(list);
    if (p && !page_valid(p)) p = NULL;
    if (!p) {
        p = !g_pages[0].list || !obj_alive(g_pages[0].list, g_pages[0].list_index) ? &g_pages[0] : &g_pages[1];
        if (!build(c, p, list)) {
            memset(p, 0, sizeof *p);
            return;
        }
    }
    // What a menu closed over a prompt or an Apply left (menu_close): it would take this page's input or close it.
    g_ask.ask = ASK_NONE, g_ask.w = 0, g_wait_apply = g_leave_after = g_leave_now = 0;
    __atomic_store_n(&g_applied, 0, __ATOMIC_RELEASE);
    p->v = 0, p->map = 0;   // the first group
    show(c, p, 1);
    p->game_nsec = rd32(list + 0x5b0), p->game_nrows = rd32(list + 0x5e0), p->game_cursor = rd32(list + 0x540);
    Section *s = &p->sec;
    s->game_rows = rd64(s->w + 0x4e8), s->game_num = rd32(s->w + 0x4f0), s->game_max = rd32(s->w + 0x4f4);
    s->game_stops = rd32(s->w + 0x4fc);
    int n = vcount(p);
    wr64(s->w + 0x4e8, p->view[0].rows), wr32(s->w + 0x4f0, n), wr32(s->w + 0x4f4, n), wr32(s->w + 0x4fc, n);
    uint64_t sb = rd64(list + 0x5a0);
    if (sb && rd8(sb + 0x554)) {   // the scroll box: our items' heights
        if (!p->heights) make_heights(c, p, sb);
        p->game_heights = rd64(sb + 0x518), p->game_hnum = rd32(sb + 0x520), p->game_hmax = rd32(sb + 0x524);
        p->game_hcount = rd32(sb + 0x548), p->game_htotal = *(float *)(uintptr_t)(sb + 0x550);
        put_heights(p, sb);
    }
    wr32(list + 0x5b0, 1), wr32(list + 0x5e0, n);
    __atomic_store_n(&p->active, 1, __ATOMIC_RELAXED);
    for (int i = 0; i < p->nrow; i++) {   // the view shown when the page was last left goes
        p->row[i].shown = -2, p->row[i].label[0] = p->row[i].value_text[0] = 0;
        set_visible(c, p->row[i].w, in_view(p, i) ? p->row_vis : VIS_COLLAPSED);
    }
    p->focus = -1, p->help[0] = 0, p->title[0] = 0, p->first = 0;
    bind_codes(c, list);
    focus_row(c, p, 0);   // the row focused when the page was last left loses its look
    input_take_pressed(NPAD_L | NPAD_R);   // L and R pressed before the page opened
    sync(c, p);
    rt_log("settings_page: PC Settings open");
}

// Puts the game's arrays and footer back before the game reads them; what is shown goes back when its own page opens.
static void leave(Cpu *c, Page *p) {
    if (!p->active) return;
    if (menu_page_capturing()) menu_page_capture(-1, 0);
    footer_restore(c, p);
    unpin(c, p);
    int cur = rd32(p->list + 0x540);
    if (cur >= 0 && cur < vcount(p)) p->row[vrow(p, cur)].lit = 1;   // its look goes at the next open
    Section *s = &p->sec;
    wr64(s->w + 0x4e8, s->game_rows), wr32(s->w + 0x4f0, s->game_num), wr32(s->w + 0x4f4, s->game_max);
    wr32(s->w + 0x4fc, s->game_stops);
    wr32(p->list + 0x5b0, p->game_nsec), wr32(p->list + 0x5e0, p->game_nrows);
    uint64_t sb = rd64(p->list + 0x5a0);
    if (sb && p->heights && rd64(sb + 0x518) == p->heights) {
        wr64(sb + 0x518, p->game_heights), wr32(sb + 0x520, p->game_hnum), wr32(sb + 0x524, p->game_hmax);
        wr32(sb + 0x548, p->game_hcount), *(float *)(uintptr_t)(sb + 0x550) = p->game_htotal;
    } else {
        // The game empties the scroll box's heights each time it lays the list out (main+0x2492100), which frees the
        // array it finds there. If that was ours it is gone, and enter makes another.
        p->heights = 0;
    }
    wr32(p->list + 0x540, p->game_cursor), wr32(p->list + 0x544, p->game_cursor);
    __atomic_store_n(&p->active, 0, __ATOMIC_RELAXED);
}

// vtable +0x4f0 (widget, callback): stores the callback run when the page closes. The game's Settings page calls it
// last when it opens, in the field (main+0x249b8e0's path) and on the title screen (main+0x2901720's); other widgets
// share the function, so the Settings list is told by its vtable +0x500.
static void set_close(Cpu *c) {
    uint64_t list = c->x[0];
    if (rd64(rd64(list) + 0x500) != g_base + SET_PLAYER) {
        __attribute__((musttail)) return set_close_original(c);
    }
    Regs r;
    regs_save(c, &r);
    if (__atomic_exchange_n(&g_want, 0, __ATOMIC_ACQ_REL)) {
        enter(c, list);
    } else {
        Page *p = page_of(list);
        if (p && p->shown) {   // the game's own Settings: its sections again
            show(c, p, 0);
            rt_call(c, g_base + LIST_FOCUS, 1, list);
        }
    }
    regs_load(c, &r);
    __attribute__((musttail)) return set_close_original(c);
}

static void request_action(int tab, int row, int d);

static PRow *current(Page *p) {
    int cur = rd32(p->list + 0x540);
    return cur >= 0 && cur < vcount(p) ? &p->row[vrow(p, cur)] : NULL;
}

// Map controls' capture runs on the window thread, which takes the next key or gamepad input (menu.c).
static int capturing(int a, int dev) { return menu_page_capturing() == 1 + a * 2 + dev; }

// Map controls' input: left / right the column, A a capture (or Reset all, or Apply), X clears, Y applies, B goes back
// to the group's Map controls row with the changes kept.
static void map_input(Cpu *c, Page *p, int code) {
    PRow *row = current(p);
    const Row *sr = row && row->tab >= 0 ? &settings_tabs[row->tab].rows[row->row] : NULL;
    int a = sr && sr->bind ? sr->bind - 1 : -1, dev = a >= 0 ? bind_dev(p, a) : BIND_KEY;
    if (code == CODE_LEFT || code == CODE_RIGHT) {
        p->col = p->col == BIND_KEY ? BIND_PAD : BIND_KEY;
        if (row && sr && sr->bind) rt_call(c, g_base + (code == CODE_RIGHT ? ARROW_RIGHT : ARROW_LEFT), 1, row->value);
    } else if (code == CODE_A && a >= 0) {
        if (!(p->col == BIND_PAD && !input_action_has_pad(a)) && !cfg_from_env(input_bind_cfg(a, dev))) {
            st32(&settings_locked_binding, 0);
            menu_page_capture(a, dev);
        }
    } else if (code == CODE_A && sr && sr->act) {
        request_action(row->tab, row->row, 0);   // Reset all bindings
    } else if (code == CODE_X && a >= 0) {
        if (!cfg_from_env(input_bind_cfg(a, dev)) && !(p->col == BIND_PAD && !input_action_has_pad(a))) {
            st32(&settings_locked_binding, 0);
            settings_set_bind(a, dev, 0);
        }
    } else if ((code == CODE_A && row && row->tab < 0) || code == CODE_Y) {
        g_wait_apply = 1;
        request_apply();
    } else if (code == CODE_B) {
        set_view(c, p, p->back, map_row(p, p->back));
    }
    sync(c, p);
}


static void list_input(Cpu *c) {
    uint64_t list = c->x[0];
    int code = (int)(uint32_t)c->x[1];
    Page *p = page_of(list);
    if (p && p->active && (g_ask.ask || g_wait_apply || g_leave_now)) {   // a prompt or Apply is out
        c->x[0] = 1;
        return;
    }
    if (p && p->active && menu_page_capturing()) {   // a key or button is being captured
        c->x[0] = 1;
        return;
    }
    if (!p || !p->active) {
        __attribute__((musttail)) return list_input_original(c);
    }
    Regs r;
    if (code == CODE_UP || code == CODE_DOWN) {   // the game moves the cursor and scrolls; ours scrolls before a frame shows
        list_input_original(c);
        regs_save(c, &r);
        sync(c, p);
        pin(c, p);
        regs_load(c, &r);
        return;
    }
    regs_save(c, &r);
    if (p->map) {
        map_input(c, p, code);
        regs_load(c, &r);
        c->x[0] = 1;
        return;
    }
    PRow *row = current(p);
    const Row *sr = row && row->tab >= 0 ? &settings_tabs[row->tab].rows[row->row] : NULL;
    if ((code == CODE_LEFT || code == CODE_RIGHT) && sr) {
        int d = code == CODE_RIGHT ? 1 : -1;
        if (sr->act) {
            if (sr->act->step) {
                request_action(row->tab, row->row, d);
                rt_call(c, g_base + (d > 0 ? ARROW_RIGHT : ARROW_LEFT), 1, row->value);
            }
        } else if (!settings_row_unused(sr)) {
            int before = settings_shown_index(row->tab, row->row);
            settings_step(row->tab, row->row, d, 0);
            if (settings_shown_index(row->tab, row->row) != before && row->value)
                rt_call(c, g_base + (d > 0 ? ARROW_RIGHT : ARROW_LEFT), 1, row->value);
        }
        sync(c, p);
    } else if (code == CODE_A && sr && sr->act == &settings_map_act) {
        p->back = p->v;
        set_view(c, p, p->ngroups, 0);
    } else if (code == CODE_A && sr && sr->act) {
        request_action(row->tab, row->row, 0);
    } else if ((code == CODE_A && row && row->tab < 0) || code == CODE_X || code == CODE_Y) {
        g_wait_apply = 1;
        request_apply();
    } else if (code == CODE_B && settings_any_pending()) {
        ask(c, list, ASK_LEAVE);   // Apply / Discard / Keep editing
    } else if (code == CODE_B) {
        regs_load(c, &r);
        __attribute__((musttail)) return list_input_original(c);
    }
    regs_load(c, &r);
    c->x[0] = 1;
}

// UGameMenuPresenter's close callback: for our page, the game's step for its Settings page (state 3) without the
// write of the page's rows into the game's settings (main+0x249ba60).
static void menu_closed(Cpu *c) {
    uint64_t gm = c->x[0], w = rd64(gm + 0x90), list = w ? rd64(w + 0x4e0) : 0;
    Page *p = list ? page_of(list) : NULL;
    if (!p || !p->active || !rd8(gm + 0x89) || rd8(gm + 0xb8) != 3) {
        __attribute__((musttail)) return menu_closed_original(c);
    }
    leave(c, p);
    wr8(list + 0x4e8, 4);   // main+0x249a0b0: the page is closing
    if (rd8(gm + 0x179)) rt_call(c, g_base + MENU_FINISH, 1, gm);
    rt_call(c, g_base + MENU_LEAVE, 1, gm);
    wr32(gm + 0x78, 4);
    rt_call(c, g_base + MENU_STATE, 2, gm, (uint64_t)1);
    rt_log("settings_page: PC Settings closed");
}

// The whole menu closes, which the game can do while a page is open, without the page's own close (menu_closed). For its
// Settings page (state 3) it then writes the rows into the game's settings (main+0x249ba60) and keeps the widgets, so
// our page leaves first. With our arrays left in, that would write our rows as the game's settings, and the next open
// would free our item heights, which enter then wrote into: the heap was damaged and the game crashed later in an
// allocation (issue 29). Changes not applied are dropped, as when the F1 panel's page closes; an Apply on its way to
// the window thread keeps them.
static void menu_close(Cpu *c) {
    uint64_t gm = c->x[0], w = rd64(gm + 0x90), list = w ? rd64(w + 0x4e0) : 0;
    Page *p = list ? page_of(list) : NULL;
    if (p && p->active) {
        Regs r;
        regs_save(c, &r);
        leave(c, p);
        if (!g_wait_apply) settings_discard();
        game_settings_menu_closed();
        rt_log("settings_page: PC Settings closed with the menu");
        regs_load(c, &r);
    }
    __attribute__((musttail)) return menu_close_original(c);
}

// L and R switch group, going round, as on the F1 panel's page: presses taken from input.c (so they follow the
// player's bindings), acted on while the list takes input (+0x4e8 1) on a group with nothing else out.
static void page_switch(Cpu *c, Page *p) {
    uint64_t press = input_take_pressed(NPAD_L | NPAD_R);
    int d = (press & NPAD_R ? 1 : 0) - (press & NPAD_L ? 1 : 0);
    if (!d || p->map || p->ngroups < 2 || rd8(p->list + 0x4e8) != 1 || g_ask.ask || g_wait_apply || g_leave_now ||
        menu_page_capturing())
        return;
    set_view(c, p, (p->v + d + p->ngroups) % p->ngroups, 0);
}

static void menu_tick(Cpu *c) {
    uint64_t gm = c->x[0], w = rd64(gm + 0x90), list = w ? rd64(w + 0x4e0) : 0;
    menu_tick_original(c);
    Page *p = list ? page_of(list) : NULL;
    if (p && p->active) {
        Regs r;
        regs_save(c, &r);
        page_switch(c, p);
        sync(c, p);
        pin(c, p);   // after the game's own scrolling too
        footer_sync(c, p, w);
        prompts_tick(c, list);
        if (g_leave_now && !g_ask.ask) {   // what B does with nothing left to apply
            g_leave_now = 0;
            rt_call(c, g_base + LIST_INPUT, 2, list, (uint64_t)CODE_B);
        }
        regs_load(c, &r);
    }
}

// Apply runs on the window thread, where the model's hooks run (menu.c menu_check_display takes it).
static volatile int g_apply;
static void request_apply(void) { __atomic_store_n(&g_apply, 1, __ATOMIC_RELEASE); }
int settings_page_take_apply(void) { return __atomic_exchange_n(&g_apply, 0, __ATOMIC_ACQ_REL); }

// An action row's pick (d 0) or step (d -1, 1), which runs on the window thread as the host page ran them: one at a
// time, 1 + (tab, row, d) packed.
static volatile int g_action;
static void request_action(int tab, int row, int d) {
    __atomic_store_n(&g_action, 1 + ((tab << 8 | row) << 2 | (d + 1)), __ATOMIC_RELEASE);
}
int settings_page_take_action(int *tab, int *row, int *d) {
    int v = __atomic_exchange_n(&g_action, 0, __ATOMIC_ACQ_REL);
    if (!v) return 0;
    v--, *d = (v & 3) - 1, *row = v >> 2 & 0xff, *tab = v >> 10;
    return 1;
}

static int reroute(uint32_t off, GuestFn fn, GuestFn *orig) {
    *orig = rt_dispatch_lookup(g_base + off);
    if (*orig && rt_dispatch_reroute(g_base + off, fn)) return 1;
    rt_log("settings_page: cannot reroute main+%#x; no PC Settings page", off);
    return 0;
}

// Called by game_settings_install once it has checked the module is v2.0.1's main.
int settings_page_install(uint64_t base) {
    g_base = base;
    if (!reroute(SET_CLOSE, set_close, &set_close_original) || !reroute(LIST_INPUT, list_input, &list_input_original) ||
        !reroute(MENU_CLOSED, menu_closed, &menu_closed_original) || !reroute(MENU_TICK, menu_tick, &menu_tick_original) ||
        !reroute(MENU_CLOSE, menu_close, &menu_close_original) ||
        !reroute(DLG_RESULT, dlg_result, &dlg_result_original) || !reroute(DLG_TICK, dlg_widget_tick, &dlg_tick_original))
        return 0;
    return 1;
}
