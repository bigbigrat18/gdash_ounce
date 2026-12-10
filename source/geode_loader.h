/* geode_loader.h -- loads the Geode mod loader on Switch 2 (see geode_loader.c) */

#ifndef __GEODE_LOADER_H__
#define __GEODE_LOADER_H__

#include <stddef.h>
#include "so_util.h"

// memory for runtime-loaded libraries (after the game's image)
void geode_set_library_region(void *base, size_t size);
// loads libc++_shared.so and Geode.android64.so from the game folder and
// runs Geode's JNI_OnLoad. Returns 0 (and does nothing) without Geode.
int geode_start(void *vm);
// loads, relocates, maps and initialises one library (also dlopen for mods)
so_module *geode_load_library(const char *path);
// the GeodeUtils getBaseDirectory / getInternalDirectory answers
const char *geode_base_dir(void);
const char *geode_internal_dir(void);

#endif
