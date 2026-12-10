/* so_util.h -- utils to load and hook .so modules
 *
 * Copyright (C) 2021 Andy Nguyen, fgsfds
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */

#ifndef __SO_UTIL_H__
#define __SO_UTIL_H__

#include <stdint.h>
#include <stddef.h>
#include <elf.h>

#define ALIGN_MEM(x, align) (((x) + ((align) - 1)) & ~((align) - 1))

#define SO_MAX_SEGMENTS 8

typedef struct {
  char *symbol;
  uintptr_t func;
} DynLibFunction;

#define SO_MAX_NEEDED 16

typedef struct so_module {
  struct so_module *next;
  char name[256];      // path it was loaded from
  char soname[64];     // DT_SONAME, or the file name
  char needed[SO_MAX_NEEDED][64]; // DT_NEEDED, in order
  int num_needed;
  size_t code_size;    // [load_virtbase, +code_size) is RX/R once mapped

  // entire LOAD zone
  void *load_base, *load_virtbase;
  size_t load_size;
  void *load_memrv; // VirtmemReservation *

  // copy of the unmodified program headers (link-time vaddrs),
  // needed for dl_iterate_phdr / exception unwinding
  Elf64_Phdr phdr[SO_MAX_SEGMENTS * 2];
  int phnum;

  // temporary file image
  void *so_base;
  size_t so_size;

  Elf64_Ehdr *elf_hdr;
  Elf64_Phdr *prog_hdr;
  Elf64_Shdr *sec_hdr;
  Elf64_Sym *syms;
  int num_syms;
  char *shstrtab;
  char *dynstrtab;
  // DT_GNU_HASH / DT_HASH tables (point into the image like syms)
  uint32_t *gnu_hash;
  uint32_t *sysv_hash;
  // image offsets of the four tables above, to re-point them
  uintptr_t syms_off, dynstr_off, gnu_hash_off, sysv_hash_off;
} so_module;

// resolves one import of mod; returns 0 when not found
typedef uintptr_t (*so_resolver)(so_module *mod, const char *name);

void hook_arm64(uintptr_t addr, uintptr_t dst);

void so_flush_caches(so_module *mod);
void so_free_temp(so_module *mod);
int so_load(so_module *mod, const char *filename, void *base, size_t max_size);
int so_relocate(so_module *mod);
int so_resolve(so_module *mod, DynLibFunction *funcs, int num_funcs, int taint_missing_imports);
// resolves every import of mod through `resolver`; missing weak imports
// become 0, other missing ones are logged and left pointing at their own
// GOT slot (an obvious crash address). Returns the number missing.
int so_resolve_with(so_module *mod, so_resolver resolver);
// copies the PT_LOAD segments from the file image to load_base again (the
// relocations are destructive; used to retry at another address)
void so_copy_segments(so_module *mod);
// the exported (defined, non-local) symbol `name` of mod, or 0
uintptr_t so_lookup_export(so_module *mod, const char *name);
// the module whose mapped image contains addr, or NULL
so_module *so_module_at(uintptr_t addr);
// a loaded module by path, file name or soname, or NULL
so_module *so_module_named(const char *name);
so_module *so_first_module(void);
// nearest exported symbol at or below addr inside mod (for dladdr)
const char *so_symbol_at(so_module *mod, uintptr_t addr, uintptr_t *sym_addr);
// Switch 2: maps one module on its own after the others are mapped:
// returns the address RO will pick for it (probe map + unmap)
void *so_place_one(so_module *mod);
// Switch 2: maps mod where it was relocated for. Returns that address; if
// RO picked another one, it is unmapped again, mod is moved there (relocate
// it again) and the new address is returned. NULL when RO refused.
void *so_map(so_module *mod);
void so_execute_init_array(so_module *mod);
uintptr_t so_find_addr(so_module *mod, const char *symbol);
uintptr_t so_find_addr_rx(so_module *mod, const char *symbol);
// returns 0 instead of aborting when the symbol is missing
uintptr_t so_try_find_addr_rx(so_module *mod, const char *symbol);
// writable load_base mirror (for patching before so_finalize); 0 when missing
uintptr_t so_try_find_addr(so_module *mod, const char *symbol);
DynLibFunction *so_find_import(DynLibFunction *funcs, int num_funcs, const char *name);
// choose each module's runtime address; call after every so_load and
// before relocating (a no-op on Switch 1, which reserves in so_load)
void so_place_all(void);
void so_finalize(so_module *mod);
int so_unload(so_module *mod);

// dl_iterate_phdr() replacement operating on all loaded modules;
// required by the libunwind embedded in libc++_shared.so
int so_dl_iterate_phdr(int (*callback)(void *info, size_t size, void *data), void *data);

#endif
