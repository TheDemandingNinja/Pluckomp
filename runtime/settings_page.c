// The PC Settings page made of Pikmin 4's own Settings widgets (v2.0.0 only). Confirming PC Settings in the game's
// Options (game_settings.c) opens the game's own Settings page through the game's path, in the field and on the title
// screen, and this file switches that page into a PC mode while it is open: our groups take the place of the game's
// sections, our rows and help boxes (made once from the classes the game's own rows use) are shown, and the page's
// input handler runs our settings model (settings_model.c) instead of the game's. Leaving restores the game's arrays
// before the game reads them again and skips the step that writes the page's rows into the game's settings: our page
// never changes the game's settings or its save. Research and every offset: notes/settings-menu.md (not in the
// repository).
//
// USettingsMenuWidget (the Settings list, one per menu: the field's and the title screen's): +0x4e0 its
// UPlayerInputPresenter (input map +0xc8: code -> delegate), +0x4e8 state, +0x540 cursor (a row index over the whole
// list), +0x544 the previous cursor, +0x5a0 the scroll box, +0x5a8 TArray of USettingsMenuMajorItems (the sections),
// +0x5e0 the rows of all sections, +0x5e8 the section class.
// USettingsMenuMajorItems (a section): +0x4d8 title text, +0x4e0 VerticalBox of its title, rows and description,
// +0x4e8 TArray of rows, +0x4f8 section type, +0x4fc the rows the cursor stops on, +0x500 its list, +0x508 row class,
// +0x518 and +0x528 two more row classes, +0x520 help box class.
// UBattlePaScrollListText (a row): +0x4d8 label text, +0x4e0 value widget, +0x4f4 the cursor stops on it.
// The value widget (UPaListBaseTextArrow): +0x510 value text, +0x528 TArray<FText> choices, +0x538 wraps round,
// +0x53c choice shown, +0x548 takes left / right; vtable +0x5a8 shows choices[+0x53c].
// The help box: +0x500 its text.
#include <stdio.h>
#include <string.h>

#include "dispatch.h"
#include "host.h"
#include "menu_locale.h"
#include "settings_model.h"

#define SET_PLAYER 0x249ee60u       // USettingsMenuWidget vtable +0x500 (field path only); tells the list from other widgets
#define SET_CLOSE 0x21ee390u        // vtable +0x4f0 of many widgets: stores the close callback; the page's last open step
#define LIST_INPUT 0x249ad90u       // USettingsMenuWidget's input handler (list, code), every code's delegate
#define MENU_CLOSED 0x28fed90u      // UGameMenuPresenter's callback when its open page closes (presenter, FName, int)
#define MENU_TICK 0x28ffa50u        // UGameMenuPresenter vtable slot 92: its per-frame update
#define LIST_FOCUS 0x2492c40u       // USettingsMenuWidget: unfocus the row at +0x544, focus the one at +0x540, scroll
#define MENU_FINISH 0x2901640u      // UGameMenuPresenter: what its close callback runs when +0x179 is set
#define MENU_LEAVE 0x28ff000u       // UGameMenuPresenter: leaves the open page
#define MENU_STATE 0x28ff820u       // UGameMenuPresenter: its state (presenter, state, ...)
#define MAP_ADD 0x24a37a0u          // TMap<int32, delegate>::FindOrAdd (map, key, const key *, 0) -> index
#define DELEGATE_BIND 0x24a3550u    // binds a map entry's delegate to LIST_INPUT (entry, list, code)
#define ARROW_LEFT 0x22a91b0u       // the value widget's left arrow animation
#define ARROW_RIGHT 0x22a9270u      // the value widget's right arrow animation
#define ROW_INIT 0x2462b50u         // UBattlePaScrollListText: finds its label and value widgets by name
#define TEXT_SET 0x2d5f210u         // the Carrot text block's SetText (block, const FText *), as the Settings list sets its texts
#define TEXT_FROM_STRING 0x367e700u // FText::FromString(const FString *) into x8
#define CREATE_WIDGET 0x4cfbe80u    // UWidgetBlueprintLibrary::Create(world context, class, owning player)
#define PANEL_ADD 0x4c79470u        // UPanelWidget::AddChild(content) -> UPanelSlot *
#define CANVAS_SLOT_SIZE 0x4c79fb0u // UCanvasPanelSlot::SetSize(slot, s0 width, s1 height)
#define GMALLOC 0x98a0340u          // FMalloc *GMalloc; vtable +0x18 Malloc(size, align)
#define OBJ_CHUNKS 0x98d75f0u       // GUObjectArray: chunks of 64K items of 0x18 bytes
#define WIDGET_SET_VISIBILITY 0x288u
#define WIDGET_VISIBILITY 0xc3u
#define VIS_COLLAPSED 1

#define CODE_UP 0
#define CODE_DOWN 1
#define CODE_LEFT 2
#define CODE_RIGHT 3
#define CODE_A 4
#define CODE_B 5
#define CODE_X 6
#define CODE_Y 7

static uint64_t g_base;
static GuestFn set_close_original, list_input_original, menu_closed_original, menu_tick_original;

static uint64_t rd64(uint64_t a) { return *(const uint64_t *)(uintptr_t)a; }
static int32_t rd32(uint64_t a) { return *(const int32_t *)(uintptr_t)a; }
static uint8_t rd8(uint64_t a) { return *(const uint8_t *)(uintptr_t)a; }
static void wr64(uint64_t a, uint64_t v) { *(uint64_t *)(uintptr_t)a = v; }
static void wr32(uint64_t a, int32_t v) { *(int32_t *)(uintptr_t)a = v; }
static void wr8(uint64_t a, uint8_t v) { *(uint8_t *)(uintptr_t)a = v; }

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
    uint16_t w[512];
    size_t k = 0;
    for (size_t i = 0; i < n && k < 511;) {   // UTF-8 to UTF-16 (the Basic Multilingual Plane)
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
        if (num <= 0 || num > 64 || !mem_guest_readable(data, (uint64_t)num * 8)) continue;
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
// Our groups live in the game's own sections: a section we make ourselves draws its value boxes but not its title,
// its labels or its help box, while a row added to one of the game's sections draws whole. So the PC page takes the
// first sections of the game's list, adds its rows and help boxes to them once (collapsed while the game's page is
// shown), and while it is open collapses the game's rows there and the other sections, shows ours, puts its titles in
// and its rows in the sections' row arrays. Leaving puts the arrays back before the game reads them; the titles and
// what is shown go back when the game's own Settings page opens.
#define SECTIONS_MAX 8
#define ROWS_MAX_PAGE 160
#define HIDDEN_MAX 128
#define TEXT_OFF 0x138u   // the Carrot text block's FText
typedef struct {
    uint64_t w;            // the game's section
    int32_t w_index;
    int tab, first, n;     // its rows: row[first .. first + n)
    uint64_t rows;         // our row array's data (GMalloc)
    uint64_t game_rows;    // the game's +0x4e8 data, Num, Max and +0x4fc while ours are in
    int32_t game_num, game_max, game_stops;
    uint8_t title[0x18];   // the game's title FText (one reference held) while ours is shown
    int title_saved;
} Section;
typedef struct {
    uint64_t w, value, desc;   // the row, its value widget, the help box under it
    uint64_t desc_bg;      // the canvas slot of the help box's background image
    int tab, row;          // the schema row; tab -1: Apply
    int shown;             // the choice the value widget shows, -2 before the first sync
    char label[96], value_text[96];
} PRow;
typedef struct {
    uint64_t list;         // the USettingsMenuWidget
    int32_t list_index;
    Section sec[SECTIONS_MAX];
    int nsec;
    PRow row[ROWS_MAX_PAGE];
    int nrow;
    struct { uint64_t w; uint8_t vis; } hidden[HIDDEN_MAX];   // the game's widgets we collapsed, and how they were
    int nhidden;
    uint8_t row_vis;       // the visibility the game's rows have
    int active;            // our rows are in the widget's arrays
    int shown;             // our rows are shown, the game's collapsed
    int32_t game_nsec, game_nrows, game_cursor, cursor;   // the game's +0x5b0, +0x5e0 and cursor; ours at leave
    int focus;             // the row whose help box is shown, -1 none
} Page;
static Page g_pages[2];    // the field's Settings list and the title screen's
static volatile int g_want;   // PC Settings was chosen: the next Settings page to open is ours

void settings_page_request(void) { __atomic_store_n(&g_want, 1, __ATOMIC_RELEASE); }

static Page *page_of(uint64_t list) {
    for (int i = 0; i < 2; i++)
        if (g_pages[i].list == list && obj_alive(list, g_pages[i].list_index)) return &g_pages[i];
    return NULL;
}

// Phase 0: one section of two rows (the Pluckomp tab's FPS overlay, the Display tab's Frame limit) and Apply.
static int phase0_row(int tab, int row) {
    const char *k = settings_tabs[tab].rows[row].key;
    return k && (!strcmp(k, "PLUCKOMP_FPS_OVERLAY") || !strcmp(k, "PLUCKOMP_FPS_LIMIT"));
}

static uint64_t make_widget(Cpu *c, uint64_t list, uint64_t sec, uint64_t cls) {
    uint64_t r = cls ? rt_call(c, g_base + CREATE_WIDGET, 3, list, cls, (uint64_t)0) : 0;
    if (!r || !rt_call(c, g_base + PANEL_ADD, 2, rd64(sec + 0x4e0), r)) return 0;
    set_visible(c, r, VIS_COLLAPSED);
    return r;
}

// A row as main+0x2490980 makes one: ROW_INIT finds its label and value widgets and empties the choices; +0x4ec -1
// has the value widget count its own choices (main+0x24632c0 passes it to the step).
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

// The help box does not wrap: the game's own help texts carry their line breaks. Breaks at spaces, about every 66
// characters (counted as code points; the box holds about 68 of the game's own).
static void wrap_help(const char *s, char *out, size_t cap) {
    size_t o = 0, line = 0, last_space = (size_t)-1;
    for (size_t i = 0; s[i] && o + 1 < cap; i++) {
        out[o++] = s[i];
        if (((uint8_t)s[i] & 0xc0) != 0x80) line++;
        if (s[i] == ' ') last_space = o - 1;
        if (s[i] == '\n') line = 0, last_space = (size_t)-1;
        if (line > 66 && last_space != (size_t)-1) {
            out[last_space] = '\n';
            line = 0;
            for (size_t k = last_space + 1; k < o; k++) line += ((uint8_t)out[k] & 0xc0) != 0x80;
            last_space = (size_t)-1;
        }
    }
    out[o] = 0;
}

// The help box (main+0x2490980's description class): a canvas, in it a canvas holding a spacer and the text (both
// sized to their content) and the background image, whose slot has a fixed size of two lines of text.
static uint64_t help_background(uint64_t d) {
    uint64_t tree = d ? rd64(d + 0x1e8) : 0, root = tree ? rd64(tree + 0x28) : 0, a[8], b[8];
    if (!root || panel_slots(root, a, 8) < 1) return 0;
    int n = panel_slots(rd64(a[0] + 0x30), b, 8);
    for (int i = 0; i < n; i++)
        if (!rd8(b[i] + 0x60) && rd64(b[i] + 0x30) != rd64(d + 0x500)) return b[i];
    return 0;
}

static int build(Cpu *c, Page *p, uint64_t list) {
    memset(p, 0, sizeof *p);
    p->list = list, p->list_index = rd32(list + 0xc), p->focus = -1;
    int32_t game_nsec = rd32(list + 0x5b0);
    uint64_t game_secs = rd64(list + 0x5a8);
    int groups = 0;
    int tabs[SECTIONS_MAX];
    for (int tab = 0; tab < settings_tab_count() && tab < TAB_MAP && groups < SECTIONS_MAX; tab++) {
        int any = 0;
        for (int k = 0; k < settings_tabs[tab].n; k++) any |= phase0_row(tab, k);
        if (any || tab == TAB_PLUCKOMP) tabs[groups++] = tab;
    }
    if (game_nsec < groups || !game_secs) {
        rt_log("settings_page: the game's Settings list has %d sections, the PC page needs %d", game_nsec, groups);
        return 0;
    }
    uint64_t r0 = rd32(rd64(game_secs) + 0x4f0) > 0 ? rd64(rd64(rd64(game_secs) + 0x4e8)) : 0;
    p->row_vis = r0 ? rd8(r0 + WIDGET_VISIBILITY) : 4;
    for (int g = 0; g < groups; g++) {
        uint64_t sec = rd64(game_secs + 8 * (uint64_t)g), rcls = rd64(sec + 0x508), dcls = rd64(sec + 0x520);
        if (!sec || !rcls || !rd64(sec + 0x4e0)) return 0;
        Section *s = &p->sec[p->nsec++];
        s->w = sec, s->w_index = rd32(sec + 0xc), s->tab = tabs[g], s->first = p->nrow;
        for (int k = 0; k < settings_tabs[s->tab].n && p->nrow < ROWS_MAX_PAGE - 1; k++) {
            if (!phase0_row(s->tab, k)) continue;
            uint64_t r = make_row(c, list, sec, rcls);
            if (!r) continue;
            PRow *pr = &p->row[p->nrow++];
            pr->w = r, pr->value = rd64(r + 0x4e0), pr->tab = s->tab, pr->row = k, pr->shown = -2;
            pr->desc = make_widget(c, list, sec, dcls);
            pr->desc_bg = help_background(pr->desc);
        }
        if (s->tab == TAB_PLUCKOMP) {   // Apply ends the Pluckomp group
            uint64_t r = make_row(c, list, sec, rcls);
            if (r) {
                PRow *pr = &p->row[p->nrow++];
                pr->w = r, pr->value = rd64(r + 0x4e0), pr->tab = -1, pr->shown = -2;
                pr->desc = make_widget(c, list, sec, dcls);
                pr->desc_bg = help_background(pr->desc);
            }
        }
        s->n = p->nrow - s->first;
        s->rows = gmalloc(c, (uint64_t)(s->n ? s->n : 1) * 8);
        if (!s->rows) return 0;
        for (int i = 0; i < s->n; i++) wr64(s->rows + 8 * (uint64_t)i, p->row[s->first + i].w);
    }
    for (int i = 0; i < p->nrow; i++) {
        PRow *r = &p->row[i];
        if (!r->value) continue;
        wr8(r->value + 0x538, 0);   // left / right stop at the ends, as settings_step does
        set_choices(c, r->value, r->tab >= 0 ? settings_tabs[r->tab].rows[r->row].n : 1);
    }
    rt_log("settings_page: built %d group(s), %d row(s) in the game's sections of list %#llx", p->nsec, p->nrow,
           (unsigned long long)list);
    return p->nsec > 0;
}

static int page_valid(Page *p) {
    for (int i = 0; i < p->nsec; i++)
        if (!obj_alive(p->sec[i].w, p->sec[i].w_index)) return 0;
    return p->nsec > 0;
}

static int is_ours(Page *p, uint64_t w) {
    for (int i = 0; i < p->nrow; i++)
        if (p->row[i].w == w || p->row[i].desc == w) return 1;
    return 0;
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

// Our rows, help boxes and titles shown, the game's collapsed; or the other way round.
static void show(Cpu *c, Page *p, int ours) {
    if (ours == p->shown) return;
    if (ours) {
        int32_t n = p->active ? p->game_nsec : rd32(p->list + 0x5b0);
        uint64_t secs = rd64(p->list + 0x5a8);
        p->nhidden = 0;
        for (int i = p->nsec; i < n; i++) hide(c, p, rd64(secs + 8 * (uint64_t)i));
        for (int i = 0; i < p->nsec; i++) {
            Section *s = &p->sec[i];
            uint64_t box = rd64(s->w + 0x4e0), slots[64];
            uint64_t cls[4] = {rd64(s->w + 0x508), rd64(s->w + 0x518), rd64(s->w + 0x520), rd64(s->w + 0x528)};
            int ns = panel_slots(box, slots, 64);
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
            set_text(c, tb, menu_label(settings_tabs[s->tab].name));
        }
        for (int i = 0; i < p->nrow; i++) set_visible(c, p->row[i].w, p->row_vis);
        p->focus = -1;
    } else {
        for (int i = 0; i < p->nrow; i++) set_visible(c, p->row[i].w, VIS_COLLAPSED), set_visible(c, p->row[i].desc, VIS_COLLAPSED);
        for (int i = 0; i < p->nhidden; i++) set_visible(c, p->hidden[i].w, p->hidden[i].vis);
        p->nhidden = 0;
        for (int i = 0; i < p->nsec; i++) {
            Section *s = &p->sec[i];
            if (!s->title_saved) continue;
            rt_call(c, g_base + TEXT_SET, 2, rd64(s->w + 0x4d8), (uint64_t)(uintptr_t)s->title);
            ftext_ref(s->title, -1);
            s->title_saved = 0;
        }
    }
    p->shown = ours;
}

// The texts each row shows, from the model: label (marked * while its change waits for Apply), value, availability.
static void sync(Cpu *c, Page *p) {
    char buf[96], lab[96];
    for (int i = 0; i < p->nrow; i++) {
        PRow *r = &p->row[i];
        if (r->tab < 0) {
            int n = settings_pending_count();
            snprintf(lab, sizeof lab, "%s", menu_label("Apply"));
            if (n) snprintf(buf, sizeof buf, n == 1 ? "1 change" : "%d changes", n);
            else snprintf(buf, sizeof buf, "-");
            if (strcmp(lab, r->label)) snprintf(r->label, sizeof r->label, "%s", lab), set_text(c, rd64(r->w + 0x4d8), lab);
            if (strcmp(buf, r->value_text)) {
                snprintf(r->value_text, sizeof r->value_text, "%s", buf);
                put_choice(c, r->value, 0, buf);
                wr32(r->value + 0x53c, 0);
                rt_call(c, rd64(rd64(r->value) + 0x5a8), 1, r->value);
            }
            continue;
        }
        const Row *row = &settings_tabs[r->tab].rows[r->row];
        int pending = settings_pending[r->tab][r->row] != 0;
        snprintf(lab, sizeof lab, "%s%s", menu_label(row->label), pending ? " *" : "");
        if (strcmp(lab, r->label)) snprintf(r->label, sizeof r->label, "%s", lab), set_text(c, rd64(r->w + 0x4d8), lab);
        int idx = settings_shown_index(r->tab, r->row);
        int changed = 0;
        for (int k = 0; k < row->n; k++) {
            const char *s = settings_row_text(row, k, buf, sizeof buf);
            uint64_t e = rd64(r->value + 0x528) + (uint64_t)k * 0x18, t = text(c, menu_label(s));
            if (t && rd64(e) != rd64(t)) put_choice(c, r->value, k, menu_label(s)), changed = 1;
        }
        if (idx != r->shown || changed) {
            r->shown = idx;
            wr32(r->value + 0x53c, idx < 0 ? 0 : idx);
            rt_call(c, rd64(rd64(r->value) + 0x5a8), 1, r->value);
            if (idx < 0) set_text(c, rd64(r->value + 0x510), settings_row_text(row, -1, buf, sizeof buf));
        }
    }
    // The focused row's help box, under it.
    int cur = rd32(p->list + 0x540);
    if (cur != p->focus && cur >= 0 && cur < p->nrow) {
        if (p->focus >= 0) set_visible(c, p->row[p->focus].desc, VIS_COLLAPSED);
        p->focus = cur;
        PRow *r = &p->row[cur];
        const char *h = r->tab >= 0 ? settings_tabs[r->tab].rows[r->row].desc : "Saves every change to settings.ini.";
        char wrapped[1024];
        wrap_help(menu_label(h ? h : ""), wrapped, sizeof wrapped);
        int lines = 1;
        for (const char *q = wrapped; *q; q++) lines += *q == '\n';
        if (r->desc_bg) {   // two lines fit the game's box; 64 units a line more
            float size[2] = {*(float *)(uintptr_t)(r->desc_bg + 0x40), 160.0f + (float)(lines > 2 ? lines - 2 : 0) * 64.0f};
            memset(&c->v[0], 0, 16), memset(&c->v[1], 0, 16);
            memcpy(&c->v[0], &size[0], 4), memcpy(&c->v[1], &size[1], 4);
            rt_call(c, g_base + CANVAS_SLOT_SIZE, 1, r->desc_bg);
        }
        if (r->desc) set_text(c, rd64(r->desc + 0x500), wrapped), set_visible(c, r->desc, p->row_vis);
    }
}

static void bind_codes(Cpu *c, uint64_t list) {
    uint64_t ip = rd64(list + 0x4e0);
    if (!ip) return;
    static int32_t *key;
    if (!key) key = mem_kernel_alloc(32, 16);
    static const int codes[] = {CODE_A, CODE_X};
    for (int i = 0; i < 2; i++) {
        key[0] = codes[i];
        wr64((uint64_t)(uintptr_t)(key + 2), (uint64_t)(uintptr_t)key);
        uint64_t map = ip + 0xc8;
        int32_t idx = (int32_t)rt_call(c, g_base + MAP_ADD, 4, map, (uint64_t)codes[i], (uint64_t)(uintptr_t)(key + 2), (uint64_t)0);
        uint64_t slot = rd64(map) + (uint64_t)(int64_t)idx * 32 + 8;
        if (!rd32(slot + 8)) rt_call(c, g_base + DELEGATE_BIND, 3, slot, list, (uint64_t)codes[i]);
    }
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
    show(c, p, 1);
    p->game_nsec = rd32(list + 0x5b0), p->game_nrows = rd32(list + 0x5e0), p->game_cursor = rd32(list + 0x540);
    for (int i = 0; i < p->nsec; i++) {
        Section *s = &p->sec[i];
        s->game_rows = rd64(s->w + 0x4e8), s->game_num = rd32(s->w + 0x4f0), s->game_max = rd32(s->w + 0x4f4);
        s->game_stops = rd32(s->w + 0x4fc);
        wr64(s->w + 0x4e8, s->rows), wr32(s->w + 0x4f0, s->n), wr32(s->w + 0x4f4, s->n), wr32(s->w + 0x4fc, s->n);
    }
    wr32(list + 0x5b0, p->nsec), wr32(list + 0x5e0, p->nrow);
    p->active = 1;
    // Unfocus the row focused when the page was last left, focus row 0.
    wr32(list + 0x544, p->cursor > 0 && p->cursor < p->nrow ? p->cursor : 0), wr32(list + 0x540, 0);
    for (int i = 0; i < p->nrow; i++) p->row[i].shown = -2, p->row[i].label[0] = p->row[i].value_text[0] = 0;
    bind_codes(c, list);
    rt_call(c, g_base + LIST_FOCUS, 1, list);
    sync(c, p);
    rt_log("settings_page: PC Settings open");
}

// Puts the game's arrays back before the game reads them; what is shown goes back when its own page opens.
static void leave(Page *p) {
    if (!p->active) return;
    p->cursor = rd32(p->list + 0x540);
    for (int i = 0; i < p->nsec; i++) {
        Section *s = &p->sec[i];
        wr64(s->w + 0x4e8, s->game_rows), wr32(s->w + 0x4f0, s->game_num), wr32(s->w + 0x4f4, s->game_max);
        wr32(s->w + 0x4fc, s->game_stops);
    }
    wr32(p->list + 0x5b0, p->game_nsec), wr32(p->list + 0x5e0, p->game_nrows);
    wr32(p->list + 0x540, p->game_cursor), wr32(p->list + 0x544, p->game_cursor);
    p->active = 0;
}

// vtable +0x4f0 (widget, callback): stores the callback run when the page closes. The game's Settings page calls it
// last when it opens, in the field (main+0x249bb10's path) and on the title screen (main+0x2901e30's); other widgets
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

static PRow *current(Page *p) {
    int cur = rd32(p->list + 0x540);
    return cur >= 0 && cur < p->nrow ? &p->row[cur] : NULL;
}

static void request_apply(void);

static void list_input(Cpu *c) {
    uint64_t list = c->x[0];
    int code = (int)(uint32_t)c->x[1];
    Page *p = page_of(list);
    if (!p || !p->active || code == CODE_UP || code == CODE_DOWN) {
        __attribute__((musttail)) return list_input_original(c);
    }
    Regs r;
    regs_save(c, &r);
    PRow *row = current(p);
    if ((code == CODE_LEFT || code == CODE_RIGHT) && row && row->tab >= 0) {
        const Row *sr = &settings_tabs[row->tab].rows[row->row];
        int before = settings_shown_index(row->tab, row->row), d = code == CODE_RIGHT ? 1 : -1;
        if (!sr->act && !settings_row_unused(sr)) settings_step(row->tab, row->row, d, 0);
        if (settings_shown_index(row->tab, row->row) != before && row->value)
            rt_call(c, g_base + (d > 0 ? ARROW_RIGHT : ARROW_LEFT), 1, row->value);
        sync(c, p);
    } else if ((code == CODE_A && row && row->tab < 0) || code == CODE_X) {
        request_apply();
    } else if (code == CODE_B) {
        if (settings_any_pending()) {
            rt_log("settings_page: left with changes not applied; they are dropped");
            settings_discard();
        }
        regs_load(c, &r);
        __attribute__((musttail)) return list_input_original(c);
    }
    regs_load(c, &r);
    c->x[0] = 1;
}

// UGameMenuPresenter's close callback: for our page, the game's step for its Settings page (state 3) without the
// write of the page's rows into the game's settings (main+0x249bc90).
static void menu_closed(Cpu *c) {
    uint64_t gm = c->x[0], w = rd64(gm + 0x90), list = w ? rd64(w + 0x4e0) : 0;
    Page *p = list ? page_of(list) : NULL;
    if (!p || !p->active || !rd8(gm + 0x89) || rd8(gm + 0xb8) != 3) {
        __attribute__((musttail)) return menu_closed_original(c);
    }
    leave(p);
    wr8(list + 0x4e8, 4);   // main+0x249a370: the page is closing
    if (rd8(gm + 0x179)) rt_call(c, g_base + MENU_FINISH, 1, gm);
    rt_call(c, g_base + MENU_LEAVE, 1, gm);
    wr32(gm + 0x78, 4);
    rt_call(c, g_base + MENU_STATE, 2, gm, (uint64_t)1);
    rt_log("settings_page: PC Settings closed");
}

static void menu_tick(Cpu *c) {
    uint64_t gm = c->x[0], w = rd64(gm + 0x90), list = w ? rd64(w + 0x4e0) : 0;
    menu_tick_original(c);
    Page *p = list ? page_of(list) : NULL;
    if (p && p->active) {
        Regs r;
        regs_save(c, &r);
        sync(c, p);
        regs_load(c, &r);
    }
}

// Apply runs on the window thread, where the model's hooks run (menu.c menu_check_display takes it).
static volatile int g_apply;
static void request_apply(void) { __atomic_store_n(&g_apply, 1, __ATOMIC_RELEASE); }
int settings_page_take_apply(void) { return __atomic_exchange_n(&g_apply, 0, __ATOMIC_ACQ_REL); }

static int reroute(uint32_t off, GuestFn fn, GuestFn *orig) {
    *orig = rt_dispatch_lookup(g_base + off);
    if (*orig && rt_dispatch_reroute(g_base + off, fn)) return 1;
    rt_log("settings_page: cannot reroute main+%#x; no PC Settings page", off);
    return 0;
}

// Called by game_settings_install once it has checked the module is v2.0.0's main.
int settings_page_install(uint64_t base) {
    g_base = base;
    if (!reroute(SET_CLOSE, set_close, &set_close_original) || !reroute(LIST_INPUT, list_input, &list_input_original) ||
        !reroute(MENU_CLOSED, menu_closed, &menu_closed_original) || !reroute(MENU_TICK, menu_tick, &menu_tick_original))
        return 0;
    return 1;
}
