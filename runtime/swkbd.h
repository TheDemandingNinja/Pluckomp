// Adapted from TotK Recomp runtime/swkbd.h @ afae80c (MIT, Copyright (c) 2026 Valiantsin Dzerakh).
// nn::swkbd::ShowKeyboard (swkbd.c) and its front end, the keyboard panel over the game picture (osk.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

#define KB_LIMIT 500   // the applet's longest text

// The request, front-end independent.
typedef struct {
    uint16_t prompt[0x101];              // header, else guide, else sub text (UTF-16, NUL-terminated; may be empty)
    uint16_t initial[KB_LIMIT + 1];      // starting text, the game's (may be empty)
    int max_len, min_len, password, numeric;
    uint32_t disabled;
} SwkbdRequest;

// Shows the text entry and waits for the answer, on the guest thread that called (its virtual core given up).
// Returns 1 with the text in out (n units), 0 when cancelled.
int text_entry_run(const SwkbdRequest *req, uint16_t *out, size_t cap, size_t *n);

// Whether the applet would let this character through (single UTF-16 units). Disabled-key bits as the applet's: 1 space,
// 2 '@', 3 '%', 4 '/', 5 '\', 6 digits.
int swkbd_allowed(uint16_t c, uint32_t disabled, int digits_only);
