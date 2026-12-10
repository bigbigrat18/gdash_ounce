/* geode_probe.c -- checks the kaiHEN features a Geode port needs
 *
 * Geode (through TulipHook) patches branches into game code at runtime and
 * builds trampolines in executable memory. On kaiHEN the game's code is RX
 * (mapped by ldr:ro), so both have to go through RO:
 *   1. kaihenWriteCode into the RO-mapped game module
 *   2. libounce's Jit API (backed by kaiHEN through -lkaihen)
 * Each test logs to debug.log and undoes what it changed, so the game boots
 * normally whatever the outcome.
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.
 */

#ifdef __SWITCH2__

#include <string.h>
#include <switch.h>
#include <kaihen.h>

#include "error.h"
#include "geode_probe.h"

#define A64_MOV_W0(imm) (0x52800000u | ((u32)(imm) << 5))
#define A64_RET 0xd65f03c0u

typedef int (*int_fn)(void);

static Result write_code(Service *ro, uintptr_t addr, const void *expected,
                         const void *replacement, u32 size) {
  KaihenCodeWrite w = { addr, size, KaihenCodeWriteFlag_CheckExpected };
  u8 payload[64];
  memcpy(payload, expected, size);
  memcpy(payload + size, replacement, size);
  u32 written = 0;
  Result rc = kaihenWriteCode(ro, &w, 1, payload, size * 2, &written);
  debug_log("  WriteCode %p (%u bytes): rc=0x%x written=%u\n",
            (void *)addr, size, rc, written);
  return rc;
}

// target: an RX address in the game whose first 8 bytes are not running
static int probe_write_code(uintptr_t target) {
  debug_log("[probe] 1. kaihenWriteCode into the game module\n");
  Service ro;
  Result rc = kaihenGetRoSession(&ro);
  if (R_FAILED(rc)) {
    debug_log("  no ldr:ro session: rc=0x%x\n", rc);
    return 0;
  }

  u32 orig[2];
  memcpy(orig, (void *)target, sizeof(orig));
  debug_log("  target %p: %08x %08x\n", (void *)target, orig[0], orig[1]);

  // wrong expected bytes must be refused, with nothing written
  u32 wrong[2] = { ~orig[0], ~orig[1] };
  u32 patch[2] = { A64_MOV_W0(42), A64_RET };
  rc = write_code(&ro, target, wrong, patch, sizeof(patch));
  debug_log("  mismatch check: %s\n",
            rc == KAIHEN_RESULT_CODE_MISMATCH ? "OK (refused)" : "unexpected");

  rc = write_code(&ro, target, orig, patch, sizeof(patch));
  if (R_FAILED(rc)) {
    debug_log("  RESULT: WriteCode FAILED\n");
    return 0;
  }

  u32 now[2];
  memcpy(now, (void *)target, sizeof(now));
  int readback = now[0] == patch[0] && now[1] == patch[1];
  int ret = ((int_fn)target)();
  debug_log("  read back: %08x %08x (%s), call returned %d (%s)\n",
            now[0], now[1], readback ? "OK" : "WRONG", ret,
            ret == 42 ? "OK" : "WRONG");

  rc = write_code(&ro, target, patch, orig, sizeof(orig));
  memcpy(now, (void *)target, sizeof(now));
  int restored = R_SUCCEEDED(rc) && now[0] == orig[0] && now[1] == orig[1];
  debug_log("  restore: %s\n", restored ? "OK" : "FAILED");

  int ok = readback && ret == 42 && restored;
  debug_log("  RESULT: WriteCode %s\n", ok ? "WORKS" : "FAILED");
  return ok;
}

static int jit_call(Jit *j, int value) {
  Result rc = jitTransitionToWritable(j);
  if (R_FAILED(rc)) {
    debug_log("  jitTransitionToWritable: rc=0x%x\n", rc);
    return -1;
  }
  u32 *rw = (u32 *)jitGetRwAddr(j);
  rw[0] = A64_MOV_W0(value);
  rw[1] = A64_RET;
  rc = jitTransitionToExecutable(j);
  if (R_FAILED(rc)) {
    debug_log("  jitTransitionToExecutable: rc=0x%x\n", rc);
    return -1;
  }
  return ((int_fn)jitGetRxAddr(j))();
}

static int probe_jit(void) {
  debug_log("[probe] 2. Jit (trampoline memory)\n");
  Jit j;
  Result rc = jitCreate(&j, 0x10000);
  if (R_FAILED(rc)) {
    debug_log("  jitCreate: rc=0x%x\n  RESULT: Jit FAILED\n", rc);
    return 0;
  }
  debug_log("  type %d, rx %p, rw %p\n", (int)j.type, jitGetRxAddr(&j),
            jitGetRwAddr(&j));

  // twice: TulipHook keeps adding code to the same page
  int a = jit_call(&j, 42);
  int b = jit_call(&j, 43);
  debug_log("  first call %d, rewritten call %d\n", a, b);
  jitClose(&j);

  int ok = a == 42 && b == 43;
  debug_log("  RESULT: Jit %s\n", ok ? "WORKS" : "FAILED");
  return ok;
}

void geode_probe_run(uintptr_t game_code) {
  debug_log("[probe] Geode feasibility probe (libkaihen code writes + JIT)\n");
  int w = game_code ? probe_write_code(game_code) : 0;
  if (!game_code)
    debug_log("  no target function found, skipped WriteCode\n");
  int j = probe_jit();
  debug_log("[probe] summary: WriteCode %s, Jit %s\n", w ? "WORKS" : "FAILED",
            j ? "WORKS" : "FAILED");
}

#endif
