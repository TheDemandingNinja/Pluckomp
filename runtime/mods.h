// Player mods in the running game (mods.c): what romfs.c asks for each path, on top of the extracted RomFS. Fixed by
// mods_start before the guest runs, so lookups take no lock. Paths are RomFS paths without the mount name and leading
// slash; a trailing slash is allowed for folders.
#pragma once
#include <stdint.h>

void mods_start(void);                                     // boot.c, before the guest runs; nothing without --mods
const char *mods_file(const char *rel);                    // the host file of a mod at this path, or NULL
int mods_folder(const char *rel);                          // a mod has files below this path
// The names of mods' files (kind PLAT_FS_FILE) and folders (PLAT_FS_DIR) directly in rel, each once.
void mods_each(const char *rel, int (*cb)(const char *name, int kind, uint64_t size, void *ctx), void *ctx);
