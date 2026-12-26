// The PC Settings button in Pikmin 4's own Options screens (v2.0.1 only): the title screen's Options list and the
// field's Options grid each get a "PC Settings" button, and confirming it opens the game's own Settings page in PC mode
// (settings_page.c).
// Research: notes/settings-menu.md (not in the repository); the facts are summed up at each definition here.
//
// Only indirect calls can be rerouted (dispatch.c rt_dispatch_reroute). The presenters bind their input actions as
// delegates, so their handlers are reached through indirect calls, and so are their virtuals.
//
// Title screen: UOptionTitlePresenter (vtable main+0x8b14758) drives UOptionTitleWidget (presenter +0x80). The widget
// holds four buttons (TArray at +0x4f8) of the types in its TArray<uint8> at +0x4e8 ({1, 2, 3, 4}, an
// ETitlePauseMenuOpenType each) and the cursor at +0x508. The button of type 2 (index 1), which opens the game's own
// settings in the field, is hidden on the title, and the cursor step (main+0x2d764e0) jumps over index 1 in both
// directions. Here that button is shown, named PC Settings, and the presenter's move handler (main+0x291a520) is
// replaced by a step over all four buttons. Its confirm handler (main+0x291a570) runs as the game has it: index 1 has
// type 2, which opens the game's Settings page on the title screen too, and the page is asked to be ours.
#include <stdio.h>
#include <string.h>

#include "dispatch.h"
#include "host.h"
#include "menu_locale.h"
#include "menu.h"

#define CHECK2 0x82179aau              // "MyPlayerController" in UTF-16, as debug_warp.c debug_install checks
#define TITLE_OPEN 0x2919e20u          // UOptionTitlePresenter vtable slot 90: binds the inputs, resets the widget
#define TITLE_MOVE 0x291a520u          // its move handler (presenter, bool down)
#define TITLE_CONFIRM 0x291a570u       // its confirm handler (presenter)
#define TITLE_INPUT_OK 0x2d76450u      // UOptionTitleWidget: 1 when it takes input now
#define BUTTON_HIGHLIGHT 0x24730f0u    // UMenuButtonWidget (button, bool on, bool animate)
#define BUTTON_SET_TEXT 0x24734b0u     // UMenuButtonWidget (button, const FText *)
#define TEXT_FROM_STRING 0x367dff0u    // FText::FromString(const FString *) into x8
#define WIDGET_SET_VISIBILITY 0x288u   // UWidget vtable offset: SetVisibility(ESlateVisibility)
#define WIDGET_VISIBILITY 0xc3u        // UWidget::Visibility, one byte
#define PAUSE_CONFIRM 0x291f830u       // UPauseMenuPresenter's confirm handler (presenter)
#define CANVAS_SET_LAYOUT 0x4c79400u   // UCanvasPanelSlot::SetLayout(const FAnchorData *): offsets, anchors, alignment
#define PAUSE_OPEN 0x291c860u          // UPauseMenuPresenter vtable slot 90: binds the inputs, resets the widget
#define PAUSE_TICK 0x291d110u          // UPauseMenuPresenter vtable slot 92: its per-frame update
#define PAUSE_SETTINGS 0x29216f0u      // what the grid's button 4 runs: opens the game's Settings page
#define PAUSE_STEP 0x291f270u          // its cursor step handler (presenter, direction, ...)
#define PAUSE_FOCUS 0x2487760u         // the grid widget: a button's focus look (widget, index, focused, enabled)
#define PAUSE_ROWS 0x93e51f0u          // TArray<int32>: buttons per row of the grid, {2, 2, 2, 2} (static init)
#define GMALLOC 0x989d340u             // FMalloc *GMalloc; vtable +0x28 Realloc(ptr, size, align)
#define CREATE_WIDGET 0x4cfb770u       // UWidgetBlueprintLibrary::Create(world context, class, owning player)
#define CANVAS_ADD_CHILD 0x4c78c60u    // UCanvasPanel::AddChildToCanvas(content) -> UCanvasPanelSlot *
#define TITLE_ROW 114.0f               // one more button in the title list: its height and padding, in UMG units

static uint64_t g_base;
static GuestFn title_open_original, title_move_original, title_confirm_original, pause_confirm_original;
static uint64_t g_text;                // the button's FText (0x18 bytes), made once
static uint16_t *g_label;              // its UTF-16 string, kernel memory

void settings_page_request(void);
int settings_page_install(uint64_t base);

static uint64_t rd64(uint64_t a) { return *(const uint64_t *)(uintptr_t)a; }
static int32_t rd32(uint64_t a) { return *(const int32_t *)(uintptr_t)a; }

// Saves the argument registers around guest calls made inside a handler, which the caller may still read.
typedef struct { uint64_t x[9]; __uint128_t v[8]; } Regs;
static void regs_save(Cpu *c, Regs *r) { memcpy(r->x, c->x, sizeof r->x), memcpy(r->v, c->v, sizeof r->v); }
static void regs_load(Cpu *c, const Regs *r) { memcpy(c->x, r->x, sizeof r->x), memcpy(c->v, r->v, sizeof r->v); }

static uint64_t label_text(Cpu *c) {
    if (g_text) return g_text;
    const char *label = menu_label("PC Settings");   // the game's language: Spanish, else English
    size_t n = strlen(label) + 1;
    g_label = mem_kernel_alloc(n * 2, 16);
    uint64_t *fs = mem_kernel_alloc(16, 16), *t = mem_kernel_alloc(0x20, 16);
    if (!g_label || !fs || !t) return 0;
    for (size_t i = 0; i < n; i++) g_label[i] = (uint8_t)label[i];
    fs[0] = (uint64_t)(uintptr_t)g_label;
    fs[1] = (uint64_t)n | (uint64_t)n << 32;   // FString: Num and Max, the terminator counted
    c->x[8] = (uint64_t)(uintptr_t)t;
    rt_call(c, g_base + TEXT_FROM_STRING, 1, (uint64_t)(uintptr_t)fs);
    g_text = (uint64_t)(uintptr_t)t;
    return g_text;
}

// UWidget::Slot (+0x28) and UPanelSlot::Parent (+0x28) / Content (+0x30).
static uint64_t slot_of(uint64_t w) {
    uint64_t sl = rd64(w + 0x28);
    return sl && mem_guest_readable(sl, 0x60) && rd64(sl + 0x30) == w ? sl : 0;
}

// UPanelWidget::Slots: the TArray in the panel whose entries are slots of this panel (looked for, not assumed).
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

// The title list's dialog is laid out for three buttons: the button column (a VerticalBox, 662 x 386 centred at
// 0, 16) and the dialog's background and header (1102 x 582 centred at 0, -40) are canvas slots of one CanvasPanel.
// Each grows by one row, its top kept, the first time PC Settings is shown.
static void title_grow(Cpu *c, uint64_t button) {
    uint64_t bs = slot_of(button), vbox = bs ? rd64(bs + 0x28) : 0, vs = vbox ? slot_of(vbox) : 0;
    uint64_t canvas = vs ? rd64(vs + 0x28) : 0, slots[32];
    int n = canvas ? panel_slots(canvas, slots, 32) : 0;
    static float *layout;
    if (!layout) layout = mem_kernel_alloc(0x28, 16);
    if (!layout) return;
    for (int i = 0; i < n; i++) {
        const float *f = (const float *)(uintptr_t)(slots[i] + 0x38);
        int column = slots[i] == vs && f[2] == 662.0f && f[3] == 386.0f;
        int dialog = f[0] == 0.0f && f[1] == -40.0f && f[2] == 1102.0f && f[3] == 582.0f;
        if (!column && !dialog) continue;
        memcpy(layout, f, 0x28);
        layout[1] += TITLE_ROW / 2, layout[3] += TITLE_ROW;   // centred (alignment 0.5): the top stays
        rt_call(c, g_base + CANVAS_SET_LAYOUT, 2, slots[i], (uint64_t)(uintptr_t)layout);
    }
}

static void title_show(Cpu *c, uint64_t w) {
    if (!w || rd32(w + 0x500) != 4 || rd32(w + 0x4f0) != 4) return;
    uint64_t buttons = rd64(w + 0x4f8), b = rd64(buttons + 8), other = rd64(buttons);
    if (!b || !other) return;
    uint8_t vis = *(const uint8_t *)(uintptr_t)(other + WIDGET_VISIBILITY);
    rt_call(c, rd64(rd64(b) + WIDGET_SET_VISIBILITY), 2, b, (uint64_t)vis);
    title_grow(c, b);
    uint64_t t = label_text(c);
    if (t) rt_call(c, g_base + BUTTON_SET_TEXT, 2, b, t);
}

static void title_open(Cpu *c) {
    uint64_t p = c->x[0];
    title_open_original(c);
    Regs r;
    regs_save(c, &r);
    title_show(c, rd64(p + 0x80));
    regs_load(c, &r);
}

// The step over all four buttons, then each button's highlight as main+0x2d764e0 sets them.
static void title_move(Cpu *c) {
    uint64_t p = c->x[0], w = rd64(p + 0x80);
    int down = (int)(c->x[1] & 1);
    if (!w || rd32(w + 0x500) != 4 || !rt_call(c, g_base + TITLE_INPUT_OK, 1, w)) {
        c->x[0] = 0;
        return;
    }
    if (*(const uint8_t *)(uintptr_t)(w + 0x4d8) == 1) {
        int32_t *cur = (int32_t *)(uintptr_t)(w + 0x508);
        *cur = (*cur + (down ? 1 : 3)) % 4;
        uint64_t buttons = rd64(w + 0x4f8);
        for (int i = 0; i < 4; i++) rt_call(c, g_base + BUTTON_HIGHLIGHT, 3, rd64(buttons + 8 * (uint64_t)i), (uint64_t)(i == *cur), (uint64_t)1);
    }
    c->x[0] = 1;
}

static void title_confirm(Cpu *c) {
    uint64_t w = rd64(c->x[0] + 0x80);
    // Index 1 is the button of type 2, the game's own Settings page: the game opens it, as ours.
    Regs r;
    regs_save(c, &r);
    if (w && rd32(w + 0x508) == 1 && rt_call(c, g_base + TITLE_INPUT_OK, 1, w)) {
        rt_log("game_settings: PC Settings chosen on the title screen");
        settings_page_request();
    }
    regs_load(c, &r);
    __attribute__((musttail)) return title_confirm_original(c);
}

// Field: UPauseMenuPresenter (vtable main+0x8b10de8) drives UPauseMenuWidget (presenter +0x90), whose eight buttons
// (TArray at +0x4f8, room for 24) form a grid of the rows in PAUSE_ROWS; the cursor is the presenter's +0xe8. A ninth
// button, made from the class of the others, goes below index 6 (the fourth row's left) as a fifth row of one: the step
// handler sees five rows while the presenter's widget has nine buttons.
static GuestFn pause_open_original, pause_step_original;
static uint64_t g_pause_return;        // the presenter whose grid comes back from PC Settings
// settings_page.c: the menu closed with PC Settings open, so the grid does not come back; it starts afresh next time.
void game_settings_menu_closed(void) { g_pause_return = 0; }
static int32_t *g_rows;                // PAUSE_ROWS' storage once grown to five rows (GMalloc), else NULL

static void pause_add(Cpu *c, uint64_t w) {
    if (!w || rd32(w + 0x500) != 8 || rd32(w + 0x504) < 9) return;
    uint64_t buttons = rd64(w + 0x4f8), b4 = rd64(buttons + 4 * 8), b6 = rd64(buttons + 6 * 8);
    uint64_t s4 = b4 ? slot_of(b4) : 0, s6 = b6 ? slot_of(b6) : 0, canvas = s6 ? rd64(s6 + 0x28) : 0;
    if (!s4 || !canvas || rd64(s4 + 0x28) != canvas) return;
    uint64_t nb = rt_call(c, g_base + CREATE_WIDGET, 3, w, rd64(b6 + 0x10), (uint64_t)0);
    if (nb) memcpy((void *)(uintptr_t)(nb + 0x4d8), (const void *)(uintptr_t)(b4 + 0x4d8), 8);
    uint64_t ns = nb ? rt_call(c, g_base + CANVAS_ADD_CHILD, 2, canvas, nb) : 0;
    if (!ns) {
        rt_log("game_settings: cannot make the field's PC Settings button");
        return;
    }
    static float *layout;
    if (!layout) layout = mem_kernel_alloc(0x28, 16);
    const float *f4 = (const float *)(uintptr_t)(s4 + 0x38), *f6 = (const float *)(uintptr_t)(s6 + 0x38);
    memcpy(layout, f6, 0x28);
    layout[1] += f6[1] - f4[1];   // one row below button 6, as far as button 6 is below button 4
    rt_call(c, g_base + CANVAS_SET_LAYOUT, 2, ns, (uint64_t)(uintptr_t)layout);
    // The grid's buttons carry what the game's designer set on them, which a new one lacks: the size (an FVector2D at
    // +0x4d8, 662 x 82 in the grid, 422 x 82 by default) and the icon (a UImage at +0x4f8, whose FSlateBrush is at
    // +0x118: ResourceObject +0x160, as UImage::SetBrushResourceObject main+0x4c95e70 writes it). The new button takes
    // button 4's icon, through UImage::SetBrush (vtable +0x2e0).
    uint64_t i4 = rd64(b4 + 0x4f8), in = rd64(nb + 0x4f8);
    if (i4 && in && rd64(i4 + 0x10) == rd64(in + 0x10) && rd64(i4 + 0x160))
        rt_call(c, rd64(rd64(in) + 0x2e0), 2, in, i4 + 0x118);
    *(uint64_t *)(uintptr_t)(buttons + 8 * 8) = nb;
    *(int32_t *)(uintptr_t)(w + 0x500) = 9;
    rt_log("game_settings: PC Settings button added to the Options grid at %g %g", layout[0], layout[1]);
}

static void pause_label(Cpu *c, uint64_t w) {
    uint64_t t = label_text(c);
    if (w && rd32(w + 0x500) == 9 && t) rt_call(c, g_base + BUTTON_SET_TEXT, 2, rd64(rd64(w + 0x4f8) + 8 * 8), t);
}

static void pause_open(Cpu *c) {
    uint64_t p = c->x[0];
    Regs r;
    regs_save(c, &r);
    pause_add(c, rd64(p + 0x90));
    regs_load(c, &r);
    pause_open_original(c);
    regs_save(c, &r);
    pause_add(c, rd64(p + 0x90));
    pause_label(c, rd64(p + 0x90));
    // Back from PC Settings: the open handler took the cursor from +0x78, which holds only buttons 0 to 7 (here 4,
    // the game's Settings, whose path the page took); the cursor goes back to PC Settings, as the step handler moves it.
    uint64_t w = rd64(p + 0x90);
    if (p == g_pause_return && w && rd32(w + 0x500) == 9) {
        int32_t old = rd32(p + 0xe8);
        if (old != 8) {
            rt_call(c, g_base + PAUSE_FOCUS, 4, w, (uint64_t)old, (uint64_t)0, (uint64_t)1);
            *(int32_t *)(uintptr_t)(p + 0xe8) = 8;
            rt_call(c, g_base + PAUSE_FOCUS, 4, w, (uint64_t)8, (uint64_t)1, (uint64_t)1);
        }
    }
    g_pause_return = 0;
    regs_load(c, &r);
}

static void pause_step(Cpu *c) {
    uint64_t w = rd64(c->x[0] + 0x90);
    int32_t *num = (int32_t *)(uintptr_t)(g_base + PAUSE_ROWS + 8);
    if (!g_rows && w && rd32(w + 0x500) == 9 && *num == 4) {
        Regs r;
        regs_save(c, &r);
        uint64_t m = rd64(g_base + GMALLOC);
        uint64_t d = m ? rt_call(c, rd64(rd64(m) + 0x28), 4, m, rd64(g_base + PAUSE_ROWS), (uint64_t)(5 * 4), (uint64_t)0) : 0;
        regs_load(c, &r);
        if (d) {
            g_rows = (int32_t *)(uintptr_t)d;
            g_rows[4] = 1;
            *(uint64_t *)(uintptr_t)(g_base + PAUSE_ROWS) = d;
            num[1] = 5;   // ArrayMax
        }
    }
    if (g_rows) *num = w && rd32(w + 0x500) == 9 ? 5 : 4;
    __attribute__((musttail)) return pause_step_original(c);
}

// The confirm handler plays the button's press and sets +0xec; once it has played, the tick runs the button's action
// (main+0x291e6e0, by index: none for index 8). For PC Settings the tick then opens the game's Settings page, as ours.
static GuestFn pause_tick_original;
static uint64_t g_pause_chosen;        // the presenter whose PC Settings button is playing its press

static void pause_confirm(Cpu *c) {
    uint64_t p = c->x[0], w = rd64(p + 0x90);
    if (w && rd32(w + 0x500) == 9 && rd32(p + 0xe8) == 8 && *(const uint8_t *)(uintptr_t)(p + 0x73)) {
        rt_log("game_settings: PC Settings chosen in the field");
        g_pause_chosen = p;
    }
    __attribute__((musttail)) return pause_confirm_original(c);
}

static void pause_tick(Cpu *c) {
    uint64_t p = c->x[0];
    pause_tick_original(c);
    if (p == g_pause_chosen && !*(const uint8_t *)(uintptr_t)(p + 0xec)) {
        g_pause_chosen = 0;
        Regs r;
        regs_save(c, &r);
        *(uint8_t *)(uintptr_t)(p + 0x73) = 0;   // as button 4: no grid input while the page is open
        settings_page_request();
        g_pause_return = p;
        rt_call(c, g_base + PAUSE_SETTINGS, 1, p);
        regs_load(c, &r);
    }
}

static int reroute(uint32_t off, GuestFn fn, GuestFn *orig) {
    *orig = rt_dispatch_lookup(g_base + off);
    if (*orig && rt_dispatch_reroute(g_base + off, fn)) return 1;
    rt_log("game_settings: cannot reroute main+%#x; no PC Settings button", off);
    return 0;
}

void game_settings_install(void) {
    const RtLoaded *m = ldr_module(0);
    static const char want[] = "MyPlayerController";
    int ok = !strcmp(m->name, "main") && CHECK2 + 64 < m->size;
    for (size_t i = 0; ok && i < sizeof want; i++) ok = ((const uint16_t *)(uintptr_t)(m->base + CHECK2))[i] == (uint8_t)want[i];
    if (!ok) {
        rt_log("game_settings: not the v2.0.1 main; no PC Settings button in the game's menus");
        return;
    }
    g_base = m->base;
    if (!reroute(TITLE_OPEN, title_open, &title_open_original) || !reroute(TITLE_MOVE, title_move, &title_move_original) ||
        !reroute(TITLE_CONFIRM, title_confirm, &title_confirm_original) ||
        !reroute(PAUSE_CONFIRM, pause_confirm, &pause_confirm_original) ||
        !reroute(PAUSE_OPEN, pause_open, &pause_open_original) || !reroute(PAUSE_STEP, pause_step, &pause_step_original) ||
        !reroute(PAUSE_TICK, pause_tick, &pause_tick_original) || !settings_page_install(g_base))
        return;
    rt_log("game_settings: PC Settings button installed");
}
