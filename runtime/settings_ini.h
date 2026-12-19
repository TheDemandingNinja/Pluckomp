// Shared by runtime/cfg.c cfg_save and the launcher's prelaunch settings. Callers supply validated,
// canonical PLUCKOMP_ names and single-line values. Empty values remove all occurrences of the key.
// ini_reset (the launcher's Reset game settings) removes every setting and keeps the rest.
#pragma once
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"

// PLUCKOMP_<NAME> for "name", "NAME" or "PLUCKOMP_NAME"; 0 when it does not fit or is not a name.
static int full_name(const char *in, size_t n, char *out, size_t cap) {
    // A UTF-8 signature from a Windows editor must not hide the first setting.
    if (n >= 3 && !memcmp(in, "\xef\xbb\xbf", 3)) in += 3, n -= 3;
    while (n && isspace((unsigned char)*in)) in++, n--;
    while (n && isspace((unsigned char)in[n - 1])) n--;
    if (n >= 9 && !strncasecmp(in, "PLUCKOMP_", 9)) in += 9, n -= 9;
    if (!n || 9 + n >= cap) return 0;
    memcpy(out, "PLUCKOMP_", 9);
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)in[i];
        if (!isalnum(ch) && ch != '_') return 0;
        out[9 + i] = (char)toupper(ch);
    }
    out[9 + n] = 0;
    return 1;
}

static char *ini_edit(char *old, size_t size, const CfgEdit *edits, int count, size_t *length) {
    size_t cap = size + 2;
    for (int i = 0; i < count; i++) cap += strlen(edits[i].name) + strlen(edits[i].value) + 4;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t len = 0;
    for (char *line = old, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) next++;
        char *eq = memchr(line, '=', next - line), name[64];
        if (eq && full_name(line, eq - line, name, sizeof name)) {
            for (int i = 0; i < count; i++) {
                if (strcmp(name, edits[i].name)) continue;
                char *comment = memchr(eq, '#', next - eq);
                line = comment ? comment : next;
                break;
            }
        }
        memcpy(out + len, line, next - line);
        len += next - line;
    }
    if (len && out[len - 1] != '\n') out[len++] = '\n';
    for (int i = 0; i < count; i++) {
        if (!*edits[i].value) continue;
        for (const char *p = edits[i].name + 9; *p; p++) out[len++] = (char)tolower((unsigned char)*p);
        len += (size_t)snprintf(out + len, cap - len, " = %s\n", edits[i].value);
    }
    out[len] = 0;
    *length = len;
    return out;
}

// old without its settings: every `name = value` line goes, a comment after the value stays as its own line, and other
// lines (comments, blank lines, lines that are no setting) stay as they are. *removed is the number of settings removed.
static inline char *ini_reset(const char *old, size_t size, int *removed, size_t *length) {
    char *out = malloc(size + 2);
    if (!out) return NULL;
    size_t len = 0;
    *removed = 0;
    for (const char *line = old, *next; line && line < old + size && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) next++;
        const char *eq = memchr(line, '=', next - line);
        char name[64];
        if (eq && full_name(line, eq - line, name, sizeof name)) {
            const char *comment = memchr(eq, '#', next - eq);
            line = comment ? comment : next;
            ++*removed;
        }
        memcpy(out + len, line, next - line);
        len += next - line;
    }
    if (len && out[len - 1] != '\n') out[len++] = '\n';
    out[len] = 0;
    *length = len;
    return out;
}
