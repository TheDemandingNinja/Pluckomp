// The move from 2.0.0 to 2.0.1 in installer/src/tasks.c, in the folder argv[1]. "start" is a launcher's start, "backup"
// the copy of the saves an install makes before it commits. Prints the installed game and whether it is outdated. Run by
// switch_test.py.
#include "settings.c"
#include "tasks.c"
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    str_copy(g_dir, sizeof g_dir, argv[1]);
    str_copy(g_version, sizeof g_version, PLUCKOMP_VERSION);
    g_status.mu = SDL_CreateMutex();
    if (!strcmp(argv[2], "start")) tasks_startup();
    else if (backup_saves()) return printf("FAIL %s\n", g_status.error), 1;
    refresh_game();
    printf("%s %d\n", g_status.game, g_status.outdated);
    return 0;
}
