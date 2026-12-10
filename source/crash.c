/* crash.c -- writes crash.txt (registers + backtrace) when the game faults
 *
 * Every address is printed as module+offset (link-time address), so it can
 * be symbolized offline against the .so files.
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See the LICENSE file for details.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "error.h"
#include "paths.h"
#include "so_util.h"

// libnx runs the handler on this stack; the default one is too small for stdio
alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

// Switch 2 build: Jit regions (hook trampolines); weak so Switch 1 links
__attribute__((weak)) int geode_exec_region_at(uintptr_t addr, uintptr_t *base) {
  (void)addr; (void)base;
  return -1;
}

static void describe(FILE *f, uintptr_t addr) {
  so_module *m = so_module_at(addr);
  if (m) {
    const char *name = strrchr(m->name, '/');
    name = name ? name + 1 : m->name;
    uintptr_t off = addr - (uintptr_t)m->load_virtbase;
    fprintf(f, "%s+0x%lx", name, (unsigned long)off);
    uintptr_t sym_addr = 0;
    const char *sym = so_symbol_at(m, addr, &sym_addr);
    if (sym && sym_addr && addr - sym_addr < 0x100000)
      fprintf(f, " (%s+0x%lx)", sym, (unsigned long)(addr - sym_addr));
    return;
  }
  uintptr_t base = 0;
  int region = geode_exec_region_at(addr, &base);
  if (region >= 0) {
    fprintf(f, "jit[%d]+0x%lx", region, (unsigned long)(addr - base));
    return;
  }
  fprintf(f, "?");
}

static int readable(uintptr_t addr, size_t n) {
  MemoryInfo mi;
  u32 pi;
  if (addr & 7)
    return 0;
  if (R_FAILED(svcQueryMemory(&mi, &pi, addr)))
    return 0;
  if (!(mi.perm & Perm_R) || mi.type == MemType_Unmapped)
    return 0;
  return addr + n <= mi.addr + mi.size;
}

void __libnx_exception_handler(ThreadExceptionDump *ctx) {
  char path[600];
  snprintf(path, sizeof(path), "%s/crash.txt", path_base());
  FILE *f = fopen(path, "w");
  if (f) {
    fprintf(f, "crash: desc 0x%x esr 0x%x far 0x%lx\n", ctx->error_desc,
            ctx->esr, (unsigned long)ctx->far.x);
    fprintf(f, "pc  0x%lx ", (unsigned long)ctx->pc.x);
    describe(f, ctx->pc.x);
    fprintf(f, "\nlr  0x%lx ", (unsigned long)ctx->lr.x);
    describe(f, ctx->lr.x);
    fprintf(f, "\nsp  0x%lx fp 0x%lx\n", (unsigned long)ctx->sp.x,
            (unsigned long)ctx->fp.x);
    for (int i = 0; i < 29; i++) {
      fprintf(f, "x%-2d 0x%016lx ", i, (unsigned long)ctx->cpu_gprs[i].x);
      describe(f, ctx->cpu_gprs[i].x);
      fputc('\n', f);
    }
    fprintf(f, "modules:\n");
    for (so_module *m = so_first_module(); m; m = m->next)
      fprintf(f, "  0x%lx-0x%lx %s\n", (unsigned long)m->load_virtbase,
              (unsigned long)m->load_virtbase + m->load_size, m->name);
    fprintf(f, "backtrace (frame pointers):\n");
    uintptr_t fp = ctx->fp.x;
    for (int i = 0; i < 48 && fp && readable(fp, 16); i++) {
      uintptr_t next = ((uintptr_t *)fp)[0];
      uintptr_t ret = ((uintptr_t *)fp)[1];
      fprintf(f, "  #%-2d 0x%lx ", i, (unsigned long)ret);
      describe(f, ret);
      fputc('\n', f);
      if (next <= fp)
        break;
      fp = next;
    }
    fprintf(f, "stack words that point into modules:\n");
    uintptr_t sp = ctx->sp.x;
    int shown = 0;
    for (int i = 0; i < 1024 && shown < 40 && readable(sp + i * 8, 8); i++) {
      uintptr_t v = ((uintptr_t *)sp)[i];
      if (so_module_at(v)) {
        fprintf(f, "  sp+0x%x 0x%lx ", i * 8, (unsigned long)v);
        describe(f, v);
        fputc('\n', f);
        shown++;
      }
    }
    fclose(f);
  }
  debug_log("crash: pc 0x%lx far 0x%lx (details in crash.txt)\n",
            (unsigned long)ctx->pc.x, (unsigned long)ctx->far.x);
  // let the system handle it as before (error screen, back to hbmenu)
  svcReturnFromException(MAKERESULT(Module_Kernel, KernelError_UnhandledUserInterrupt));
}

// abort() for the loaded libraries: logs who called it, then aborts
void crash_abort(void) {
  char path[600];
  snprintf(path, sizeof(path), "%s/crash.txt", path_base());
  FILE *f = fopen(path, "w");
  if (f) {
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    fprintf(f, "abort() called from 0x%lx ", (unsigned long)ret);
    describe(f, ret);
    fprintf(f, "\nbacktrace (frame pointers):\n");
    uintptr_t fp = (uintptr_t)__builtin_frame_address(0);
    for (int i = 0; i < 48 && fp && readable(fp, 16); i++) {
      uintptr_t next = ((uintptr_t *)fp)[0];
      uintptr_t r = ((uintptr_t *)fp)[1];
      fprintf(f, "  #%-2d 0x%lx ", i, (unsigned long)r);
      describe(f, r);
      fputc('\n', f);
      if (next <= fp)
        break;
      fp = next;
    }
    fclose(f);
  }
  debug_log("abort() called (details in crash.txt)\n");
  abort();
}
