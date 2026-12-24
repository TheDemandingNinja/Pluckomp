// sync_tree (installer/src/util.c) from argv[1] to argv[2], printing how many files it changed. Run by sync_test.py.
#include "launcher.h"
#include <stdio.h>
char g_dir[PATH_CAP];
void launcher_log(const char *fmt, ...) { (void)fmt; }
int main(int argc, char **argv) {
    int changed;
    if (argc < 3) return 2;
    if (sync_tree(argv[1], argv[2], &changed)) return printf("FAIL %s\n", SDL_GetError()), 1;
    printf("%d\n", changed);
    return 0;
}
