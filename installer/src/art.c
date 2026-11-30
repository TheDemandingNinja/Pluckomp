// The window's background art, built into Pluckomp.exe so every launcher, also one an update installs, carries it.
// installer/art/background.png is original art (installer/README.md, Background); #embed (C23, clang 19 and later)
// takes its bytes at compile time.
#include "launcher.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
const unsigned char art_background_png[] = {
#embed "../art/background.png"
};
#pragma clang diagnostic pop

const size_t art_background_png_size = sizeof art_background_png;
