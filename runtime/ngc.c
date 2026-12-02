// nn::ngc::ProfanityFilter, answered on the host: Pikmin 4 checks the player's name with it after the software
// keyboard (swkbd.c) returns it, on the ID badge screen. The SDK's own filter mounts the console's word list system
// data through fsp-srv, which the runtime does not serve (the game ended with `sm: service "fsp-srv" is not
// implemented` from nn::ngc::ProfanityFilter::Initialize). Here Initialize succeeds without a word list and every word
// checks as clean: the PC build filters no names.
//
// The game imports these five from sdk; the overrides replace them in every module's GOT (hostfn.c HOST_OVERRIDE).
// The filter object is the game's memory and is left untouched, so construction and destruction do nothing.
#include <stdint.h>

#include "host.h"

static void ngc_nothing(Cpu *c) { (void)c; }
static void ngc_ok(Cpu *c) { ret_x(c, 0); }   // nn::Result success

// Result CheckProfanityWords(Bit32 *pOutCheckResults, Bit32 checkDesiredLanguage, const char **ppWords, size_t count):
// one result mask per word, 0 for "no profanity found"
static void ngc_check_words(Cpu *c) {
    uint32_t *out = (uint32_t *)(uintptr_t)c->x[1];
    uint64_t n = c->x[4];
    if (out && n <= 4096 && mem_guest_readable((uint64_t)(uintptr_t)out, n * 4))
        for (uint64_t i = 0; i < n; i++) out[i] = 0;
    rt_log("ngc: %llu word(s) checked: clean (no word list on the host)", (unsigned long long)n);
    ret_x(c, 0);
}

HOST_OVERRIDE("_ZN2nn3ngc15ProfanityFilterC1Ev", ngc_nothing);
HOST_OVERRIDE("_ZN2nn3ngc15ProfanityFilterD1Ev", ngc_nothing);
HOST_OVERRIDE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvm", ngc_ok);
HOST_OVERRIDE("_ZN2nn3ngc15ProfanityFilter8FinalizeEv", ngc_ok);
HOST_OVERRIDE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKcm", ngc_check_words);
