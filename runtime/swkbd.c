// Adapted from TotK Recomp runtime/swkbd.c @ afae80c (MIT, Copyright (c) 2026 Valiantsin Dzerakh), itself adapted
// from MacNativeGames games/totk/runtime/swkbd_host.c @ b75be8cf (MIT, Copyright (c) 2026 MacNativeGames
// contributors): the ShowKeyboardArg offsets, the UTF-8/UTF-16 conversions, the disabled-key filter and the result
// codes. TotK's catalog default name is dropped: the text starts as the game's own initial text, possibly empty.
//
// nn::swkbd::ShowKeyboard: text entry for the game. On the Switch the call starts the keyboard library applet, which
// takes the screen until the player confirms or cancels. Pikmin 4 calls it to rename the player (issue 8); without
// this override the SDK's own code asks the applet service for a library applet and crashes on the null it gets.
//
// The front end is text_entry_run (swkbd.h): the keyboard panel over the game picture (osk.c), run on the guest thread
// that called: the call blocks, as on the Switch. The thread gives its virtual core up meanwhile, so the other guest
// threads keep running, and holds no guest lock across the wait. The game reads no input while the panel is open.
//
// Environment:
//   PLUCKOMP_SWKBD_ANSWER=<text>|<cancel>|<initial>   answer without a window (scripted runs); <initial> keeps the
//                                                     game's starting text
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "swkbd.h"
#include "platform/platform.h"

// KeyboardConfig (0x4d0 bytes in Pikmin 4's SDK: nn::swkbd::MakePreset clears that much), then the work buffer
// {pointer, size}, where nn::swkbd::SetInitialText reads the pointer.
enum {
    ARG_WORK = 0x4d0, ARG_WORK_SIZE = 0x4d8,
    KB_TYPE = 0x00, KB_DISABLED = 0x1c, KB_HEADER = 0x24, KB_SUB = 0xa6, KB_GUIDE = 0x1a8,
    KB_MAX_LEN = 0x3ac, KB_MIN_LEN = 0x3b0, KB_PASSWORD = 0x3b4, KB_UTF8 = 0x3bd, KB_INIT_OFF = 0x3c0, KB_INIT_LEN = 0x3c4,
    KB_TYPE_NUMPAD = 1, SWKBD_CANCELED = 0x29f,
};

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static size_t u16_len(const uint16_t *s, size_t max) { size_t n = 0; while (n < max && s[n]) n++; return n; }

// UTF-16 (n units) -> NUL-terminated UTF-8 in cap bytes, cut at a character boundary. Returns the bytes written.
static size_t utf16_to_utf8(const uint16_t *s, size_t n, char *out, size_t cap) {
    size_t o = 0;
    if (!cap) return 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00);
        else if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
        char b[4];
        size_t k;
        if (c < 0x80) { b[0] = (char)c; k = 1; }
        else if (c < 0x800) { b[0] = (char)(0xc0 | c >> 6); b[1] = (char)(0x80 | (c & 0x3f)); k = 2; }
        else if (c < 0x10000) { b[0] = (char)(0xe0 | c >> 12); b[1] = (char)(0x80 | ((c >> 6) & 0x3f)); b[2] = (char)(0x80 | (c & 0x3f)); k = 3; }
        else { b[0] = (char)(0xf0 | c >> 18); b[1] = (char)(0x80 | ((c >> 12) & 0x3f)); b[2] = (char)(0x80 | ((c >> 6) & 0x3f)); b[3] = (char)(0x80 | (c & 0x3f)); k = 4; }
        if (o + k + 1 > cap) break;
        memcpy(out + o, b, k);
        o += k;
    }
    out[o] = 0;
    return o;
}

// UTF-8 -> UTF-16, at most cap units (a character that does not fit whole is dropped); bad bytes become U+FFFD.
static size_t utf8_to_utf16(const char *s, uint16_t *out, size_t cap) {
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;
    while (*p) {
        uint32_t c;
        int k;
        if (*p < 0x80) { c = *p; k = 0; }
        else if ((*p & 0xe0) == 0xc0) { c = *p & 0x1f; k = 1; }
        else if ((*p & 0xf0) == 0xe0) { c = *p & 0x0f; k = 2; }
        else if ((*p & 0xf8) == 0xf0) { c = *p & 0x07; k = 3; }
        else { c = 0xfffd; k = 0; }
        p++;
        for (int i = 0; i < k; i++, p++) {
            if ((*p & 0xc0) != 0x80) { c = 0xfffd; break; }
            c = c << 6 | (*p & 0x3f);
        }
        if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
        if (c >= 0x10000) {
            if (n + 2 > cap) break;
            out[n++] = (uint16_t)(0xd800 + ((c - 0x10000) >> 10));
            out[n++] = (uint16_t)(0xdc00 + ((c - 0x10000) & 0x3ff));
        } else {
            if (n + 1 > cap) break;
            out[n++] = (uint16_t)c;
        }
    }
    return n;
}

int swkbd_allowed(uint16_t c, uint32_t disabled, int digits_only) {
    int digit = c >= '0' && c <= '9';
    if (digits_only && !digit) return 0;
    if (c < 0x20 || c == 0x7f) return 0;
    if ((disabled & 1u << 1 && c == ' ') || (disabled & 1u << 2 && c == '@') || (disabled & 1u << 3 && c == '%')) return 0;
    if ((disabled & 1u << 4 && c == '/') || (disabled & 1u << 5 && c == '\\') || (disabled & 1u << 6 && digit)) return 0;
    return 1;
}

// Drop disallowed characters and keep at most max units without splitting a surrogate pair.
static size_t clean(uint16_t *t, size_t n, size_t max, uint32_t disabled, int digits_only) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        int pair = t[i] >= 0xd800 && t[i] < 0xdc00 && i + 1 < n;
        size_t k = pair ? 2 : 1;
        if (!pair && !swkbd_allowed(t[i], disabled, digits_only)) continue;
        if (o + k > max) break;
        t[o++] = t[i];
        if (pair) t[o++] = t[++i];
    }
    return o;
}

static void request_from(const uint8_t *arg, SwkbdRequest *r) {
    memset(r, 0, sizeof *r);
    int32_t max_len = (int32_t)rd32(arg + KB_MAX_LEN), min_len = (int32_t)rd32(arg + KB_MIN_LEN);
    r->max_len = max_len <= 0 || max_len > KB_LIMIT ? KB_LIMIT : max_len;
    r->min_len = min_len < 0 ? 0 : min_len > r->max_len ? r->max_len : min_len;
    r->password = rd32(arg + KB_PASSWORD) != 0;
    r->numeric = rd32(arg + KB_TYPE) == KB_TYPE_NUMPAD;
    r->disabled = rd32(arg + KB_DISABLED);
    static const struct { int off; size_t max; } texts[] = {{KB_HEADER, 0x40}, {KB_GUIDE, 0x100}, {KB_SUB, 0x80}};
    for (size_t i = 0; i < 3 && !r->prompt[0]; i++) {
        const uint16_t *t = (const uint16_t *)(arg + texts[i].off);
        size_t n = u16_len(t, texts[i].max);
        memcpy(r->prompt, t, n * 2);
        r->prompt[n] = 0;
    }
    uint64_t work = rd64(arg + ARG_WORK), work_size = rd64(arg + ARG_WORK_SIZE);
    int32_t init_off = (int32_t)rd32(arg + KB_INIT_OFF), init_len = (int32_t)rd32(arg + KB_INIT_LEN);
    size_t n = 0;
    if (init_len > 0 && work && init_off >= 0 && (uint64_t)init_off + (uint64_t)init_len * 2 <= work_size) {
        const uint16_t *t = (const uint16_t *)(uintptr_t)(work + (uint64_t)init_off);
        n = u16_len(t, (size_t)(init_len > KB_LIMIT ? KB_LIMIT : init_len));
        memcpy(r->initial, t, n * 2);
    }
    n = clean(r->initial, n, (size_t)r->max_len, r->disabled, r->numeric);
    r->initial[n] = 0;
}

// Result ShowKeyboard(String *out, const ShowKeyboardArg &arg[, Trigger]); String = {pointer, byte size}
static void ov_show_keyboard(Cpu *c) {
    uint64_t *str = arg_p(c, 0);
    const uint8_t *arg = arg_p(c, 1);
    char lr[96];
    if (!str || !arg) rt_fatal("nn::swkbd::ShowKeyboard from %s: null argument", ldr_describe(c->x[30] - 4, lr, sizeof lr));
    static SwkbdRequest req;   // one keyboard at a time (the applet is modal too)
    static PlatMutex one = PLAT_MUTEX_INIT;
    int utf8 = arg[KB_UTF8] != 0;
    uint16_t u[KB_LIMIT * 2 + 1];
    size_t n = 0;
    int confirmed;
    const char *forced = cfg_get("PLUCKOMP_SWKBD_ANSWER");
    int away = kern_core_away();
    plat_mutex_lock(&one);
    request_from(arg, &req);
    if (forced) {
        confirmed = strcmp(forced, "<cancel>") != 0;
        if (!strcmp(forced, "<initial>")) n = u16_len(req.initial, KB_LIMIT), memcpy(u, req.initial, n * 2);
        else if (confirmed) n = utf8_to_utf16(forced, u, KB_LIMIT * 2);
    } else {
        confirmed = text_entry_run(&req, u, KB_LIMIT * 2, &n);
    }
    n = confirmed ? clean(u, n, (size_t)req.max_len, req.disabled, req.numeric) : 0;
    if (confirmed && (int)n < req.min_len) confirmed = 0, n = 0;
    uint64_t buf = str[0], size = str[1];
    if (buf && size) {
        if (utf8) utf16_to_utf8(u, n, (char *)(uintptr_t)buf, size);
        else {
            size_t units = size / 2, k = n;   // one unit kept for the terminator
            if (units) {
                if (k > units - 1) { k = units - 1; if (k && u[k - 1] >= 0xd800 && u[k - 1] < 0xdc00) k--; }
                memcpy((void *)(uintptr_t)buf, u, k * 2);
                ((uint16_t *)(uintptr_t)buf)[k] = 0;
            }
        }
    }
    char prompt[0x101 * 3 + 1], shown[KB_LIMIT * 3 + 1];
    utf16_to_utf8(req.prompt, u16_len(req.prompt, 0x100), prompt, sizeof prompt);
    utf16_to_utf8(u, n, shown, sizeof shown);
    if (req.password) snprintf(shown, sizeof shown, "(password, %zu units, not logged)", n);
    rt_log("swkbd: from %s: \"%s\" (%d-%d units, disabled keys %#x, %s out)%s -> %s%s%s",
           ldr_describe(c->x[30] - 4, lr, sizeof lr), prompt, req.min_len, req.max_len, req.disabled,
           utf8 ? "UTF-8" : "UTF-16", forced ? " [PLUCKOMP_SWKBD_ANSWER]" : "",
           confirmed ? "\"" : "cancelled", confirmed ? shown : "", confirmed ? "\"" : "");
    plat_mutex_unlock(&one);
    kern_core_back(&away);
    ret_x(c, confirmed ? 0 : SWKBD_CANCELED);
}

HOST_OVERRIDE("_ZN2nn5swkbd12ShowKeyboardEPNS0_6StringERKNS0_15ShowKeyboardArgE", ov_show_keyboard);
HOST_OVERRIDE("_ZN2nn5swkbd12ShowKeyboardEPNS0_6StringERKNS0_15ShowKeyboardArgENS0_7TriggerE", ov_show_keyboard);
