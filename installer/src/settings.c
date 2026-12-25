// launcher.toml: the paths of the player's game files and keys file, where updates come from and whether to fetch
// NVIDIA's DLSS library. The keys file is only ever passed on as a path; the launcher does not open it.
//
// A small TOML subset: [sections], key = 'literal' / "basic" strings, and one-line arrays of them. That is all the
// launcher writes; anything else in the file is ignored.
#include "launcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *parse_str(const char *p, char *out, size_t cap) {
    size_t n = 0;
    char q = *p;
    if (q != '\'' && q != '"') return NULL;
    for (p++; *p && *p != q; p++) {
        char c = *p;
        if (q == '"' && c == '\\' && p[1]) {
            c = *++p;
            c = c == 'n' ? '\n' : c == 't' ? '\t' : c;
        }
        if (n + 1 < cap) out[n++] = c;
    }
    out[n] = 0;
    return *p == q ? p + 1 : NULL;
}

void settings_load(Settings *s, const char *path) {
    memset(s, 0, sizeof *s);
    str_copy(s->api, sizeof s->api, PLUCKOMP_API);
    str_copy(s->repo, sizeof s->repo, PLUCKOMP_REPO);
    char *text = read_file(path, NULL);
    if (!text) return;
    char section[64] = "";
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        while (*line == ' ' || *line == '\t') line++;
        char *cr = strchr(line, '\r');
        if (cr) *cr = 0;
        if (*line == '#' || !*line) continue;
        if (*line == '[') {
            char *end = strchr(line, ']');
            if (end) {
                *end = 0;
                str_copy(section, sizeof section, line + 1);
            }
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        char key[64];
        size_t kn = (size_t)(eq - line);
        while (kn && (line[kn - 1] == ' ' || line[kn - 1] == '\t')) kn--;
        snprintf(key, sizeof key, "%.*s", (int)kn, line);
        const char *v = eq + 1;
        while (*v == ' ' || *v == '\t') v++;
        char full[160];
        snprintf(full, sizeof full, "%s.%s", section, key);
        if (!strcmp(full, "game.updates") && *v == '[') {
            v++;
            while (*v && *v != ']' && s->update_count < MAX_UPDATES) {
                while (*v == ' ' || *v == ',') v++;
                if (*v == ']') break;
                v = parse_str(v, s->updates[s->update_count], PATH_CAP);
                if (!v) break;
                if (s->updates[s->update_count][0]) s->update_count++;
            }
            continue;
        }
        char val[PATH_CAP];
        if (!parse_str(v, val, sizeof val)) continue;
        if (!strcmp(full, "game.base")) str_copy(s->base, sizeof s->base, val);
        else if (!strcmp(full, "game.keys")) str_copy(s->keys, sizeof s->keys, val);
        else if (!strcmp(full, "update.api") && *val) str_copy(s->api, sizeof s->api, val);
        else if (!strcmp(full, "update.repo") && *val) str_copy(s->repo, sizeof s->repo, val);
        else if (!strcmp(full, "upscaler.dlss") && (!strcmp(val, "yes") || !strcmp(val, "no")))
            str_copy(s->dlss, sizeof s->dlss, val);
        else if (!strcmp(full, "upscaler.dlss_url")) str_copy(s->dlss_url, sizeof s->dlss_url, val);
    }
    free(text);
}

// A literal string when the value allows one (Windows paths read best without escapes), else a basic string.
static void put_str(Buf *b, const char *v) {
    if (!strchr(v, '\'') && !strchr(v, '\n')) {
        buf_printf(b, "'%s'", v);
        return;
    }
    buf_add(b, "\"", 1);
    for (; *v; v++) {
        if (*v == '"' || *v == '\\') buf_add(b, "\\", 1);
        if (*v == '\n') buf_add(b, "\\n", 2);
        else buf_add(b, v, 1);
    }
    buf_add(b, "\"", 1);
}

int settings_save(const Settings *s, const char *path) {
    Buf b = {0};
    buf_printf(&b, "# Pluckomp launcher settings, written by the launcher.\n"
                   "# Paths to your own files. The launcher passes the keys file's path to the tools and never\n"
                   "# copies, prints or uploads what is in it.\n\n[game]\n# Base game (NSP or XCI)\nbase = ");
    put_str(&b, s->base);
    buf_printf(&b, "\n# Update files (NSP or XCI)\nupdates = [");
    for (int i = 0; i < s->update_count; i++) {
        if (i) buf_add(&b, ", ", 2);
        put_str(&b, s->updates[i]);
    }
    buf_printf(&b, "]\n# Keys dumped from your own console\nkeys = ");
    put_str(&b, s->keys);
    buf_printf(&b, "\n\n[update]\n# Where updates come from: the GitHub API and the repository whose releases are used.\napi = ");
    put_str(&b, s->api);
    buf_printf(&b, "\nrepo = ");
    put_str(&b, s->repo);
    buf_printf(&b, "\n");
    if (s->dlss[0] || s->dlss_url[0]) {
        buf_printf(&b, "\n[upscaler]\n# NVIDIA DLSS: 'yes' once downloaded in Settings; Install, Update and Play fetch "
                       "nvngx_dlss.dll again if it is gone.\ndlss = ");
        put_str(&b, s->dlss);
        buf_printf(&b, "\n");
        if (s->dlss_url[0]) {
            buf_printf(&b, "dlss_url = ");
            put_str(&b, s->dlss_url);
            buf_printf(&b, "\n");
        }
    }
    int rc = write_file_atomic(path, b.s, b.n);
    buf_free(&b);
    return rc;
}
