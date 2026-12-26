// Drives the launcher's Mods page model (installer/src/mods.c) and the scanner it shares with the game
// (runtime/mods_scan.c) on the folder tests/launcher/mods_test.py prepares. Usage: mods_test FOLDER COMMAND [ARG...];
// every command ends by printing the list, one line per mod: <+|-><used 0|1><warn 0|1>|name|files|paks|problem|note.
#include "launcher.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char g_dir[PATH_CAP];
Status g_status;
void launcher_log(const char *fmt, ...) { (void)fmt; }
void ui_log(const char *fmt, ...) { (void)fmt; }

static int find(const char *name) {
    for (int i = 0; i < mods_list()->n; i++)
        if (!strcmp(mods_list()->m[i].name, name)) return i;
    printf("no mod %s\n", name);
    exit(3);
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    str_copy(g_dir, sizeof g_dir, argv[1]);
    g_status.mu = SDL_CreateMutex();
    mods_refresh();
    const char *what = argv[2];
    int rc = 0;
    if (!strcmp(what, "on") || !strcmp(what, "off")) rc = mods_switch(argc > 3 ? find(argv[3]) : -1, !strcmp(what, "on"));
    else if (!strcmp(what, "up")) rc = mods_move(find(argv[3]), -1);
    else if (!strcmp(what, "down")) rc = mods_move(find(argv[3]), 1);
    else if (!strcmp(what, "add")) {
        for (int i = 3; i < argc; i++) mods_queue(argv[i]);
        printf("queued %d\n", mods_waiting());
        char added[400], err[1600];
        rc = mods_add_queued(NULL, added, sizeof added, err, sizeof err);
        printf("added: %s\nerrors: %s\n", added, err);
        mods_refresh();
    }
    const ModList *l = mods_list();
    printf("rc %d\nfingerprint %016llx\nmods %s\n", rc, (unsigned long long)mods_fingerprint(l), l->on ? "on" : "off");
    for (int i = 0; i < l->n; i++) {
        const Mod *m = &l->m[i];
        printf("%c%d%d|%s|%d|%d|%s|%s\n", m->on ? '+' : '-', mods_active(l, m), m->warn, m->name, m->nfiles, m->npaks,
               m->problem, m->note);
    }
    return 0;
}
