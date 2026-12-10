/* geode_probe.h -- checks the kaiHEN features a Geode port needs */

#ifndef __GEODE_PROBE_H__
#define __GEODE_PROBE_H__

#include <stdint.h>

// game_code: an RX address of a game function that nothing is running.
// Logs to debug.log and restores everything it changes.
void geode_probe_run(uintptr_t game_code);

#endif
