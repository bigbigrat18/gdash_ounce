/* geode_loader.c -- loads the Geode mod loader (Geode.android64.so) on Switch 2
 *
 * Geode's Android build runs as-is. This file stands in for the parts of the
 * Android launcher and dynamic linker it relies on:
 *
 *  - libc++_shared.so, Geode.android64.so and mods (.so) are loaded at
 *    runtime and mapped by kaiHEN's ldr:ro, like the game.
 *  - imports resolve in Android's order (libc first, then the library
 *    itself, then its DT_NEEDED libraries), except the C++ exception symbols
 *    the Geode launcher strips from the game, which go to libc++_shared.
 *  - TulipHook (inside Geode) writes hooks with memcpy after mprotect, and
 *    takes trampoline memory from mmap(PROT_EXEC). Here mprotect does
 *    nothing, mmap(PROT_EXEC) hands out libounce Jit memory, and memcpy
 *    into code (a module's RX/R image or Jit memory) goes through kaiHEN:
 *    kaihenWriteCode for module code, the Jit staging copy + publish for Jit.
 *  - the com/geode/launcher/utils/GeodeUtils JNI methods (jni_fake.c) get
 *    their directories from here.
 *
 * Geode is optional: without Geode.android64.so next to the game library
 * nothing here runs.
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.
 */

#ifdef __SWITCH2__

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <poll.h>
#include <math.h>
#include <sys/stat.h>
#include <switch.h>
#include <kaihen.h>
#include <EGL/egl.h>

#include "error.h"
#include "paths.h"
#include "so_util.h"
#include "imports.h"
#include "libc_shim.h"
#include "net_shim.h"
#include "geode_loader.h"

#define GEODE_SO_NAME "Geode.android64.so"
#define CXX_SO_NAME   "libc++_shared.so"
// Geode maps the launcher's game_version.txt to a GD version: 43 = 2.2091,
// the version Geode 6.x targets (2.2.145)
#define DEFAULT_GAME_VERSION_CODE "43"

#define LINUX_PROT_EXEC          0x4
#define LINUX_MAP_FIXED          0x10
#define LINUX_MAP_FIXED_NOREPLACE 0x100000
#define LINUX_MAP_FAILED         ((void *)-1)
#define LINUX_RTLD_NOLOAD        0x4
#define LINUX_ENOSYS             38
#define LINUX_EINVAL             22
#define LINUX_EEXIST             17
#define LINUX_ENOMEM             12
#define LINUX_EPERM              1

extern so_module game_mod; // main.c

static so_module *cxx_mod;
static so_module *geode_mod;
static int geode_missing_imports;
static char base_dir[512], internal_dir[600];

/* ------------------------------------------------------------------------
 * library memory: the tail of the heap region main.c set aside for .so
 * images. RO takes each image's pages while it is mapped.
 * ------------------------------------------------------------------------ */

static uint8_t *region_cur;
static size_t region_left;
static Mutex load_lock;

void geode_set_library_region(void *base, size_t size) {
  region_cur = (uint8_t *)ALIGN_MEM((uintptr_t)base, 0x1000);
  region_left = size - (region_cur - (uint8_t *)base);
}

/* ------------------------------------------------------------------------
 * executable memory for TulipHook (libounce Jit through kaiHEN)
 * ------------------------------------------------------------------------ */

typedef struct {
  Jit jit;
  uintptr_t rx;
  uint8_t *rw;
  size_t size;
  int used;
} ExecRegion;

#define MAX_EXEC_REGIONS 256
static ExecRegion exec_regions[MAX_EXEC_REGIONS];
static Mutex exec_lock;
static int publish_ranges_broken;

// [code_lo, code_hi) covers every module image and Jit region: most memcpy
// destinations (heap, stacks) are rejected with two compares
static volatile uintptr_t code_lo = UINTPTR_MAX, code_hi = 0;
static int exec_high; // regions in use are below this index

static void code_range_add(uintptr_t lo, uintptr_t hi) {
  if (lo < code_lo) code_lo = lo;
  if (hi > code_hi) code_hi = hi;
}

// for crash.c: index of the Jit region holding addr, or -1
int geode_exec_region_at(uintptr_t addr, uintptr_t *base) {
  for (int i = 0; i < exec_high; i++) {
    ExecRegion *r = &exec_regions[i];
    if (r->used && addr >= r->rx && addr < r->rx + r->size) {
      *base = r->rx;
      return i;
    }
  }
  return -1;
}

static ExecRegion *exec_find(uintptr_t addr, size_t n) {
  for (int i = 0; i < exec_high; i++) {
    ExecRegion *r = &exec_regions[i];
    if (r->used && addr >= r->rx && addr + n <= r->rx + r->size)
      return r;
  }
  return NULL;
}

static void *exec_alloc(size_t len) {
  len = ALIGN_MEM(len, 0x1000);
  mutexLock(&exec_lock);
  ExecRegion *r = NULL;
  for (int i = 0; i < MAX_EXEC_REGIONS && !r; i++)
    if (!exec_regions[i].used)
      r = &exec_regions[i];
  if (!r) {
    mutexUnlock(&exec_lock);
    debug_log("geode: out of executable regions\n");
    return NULL;
  }
  Result rc = jitCreate(&r->jit, len);
  if (R_SUCCEEDED(rc))
    rc = jitTransitionToWritable(&r->jit);
  if (R_SUCCEEDED(rc)) {
    memset(jitGetRwAddr(&r->jit), 0, len);
    rc = jitTransitionToExecutable(&r->jit);
  }
  if (R_FAILED(rc)) {
    mutexUnlock(&exec_lock);
    debug_log("geode: Jit for %zx bytes failed: %x\n", len, rc);
    return NULL;
  }
  r->rx = (uintptr_t)jitGetRxAddr(&r->jit);
  r->rw = jitGetRwAddr(&r->jit);
  r->size = len;
  r->used = 1;
  if (r - exec_regions + 1 > exec_high)
    exec_high = r - exec_regions + 1;
  code_range_add(r->rx, r->rx + len);
  mutexUnlock(&exec_lock);
  return (void *)r->rx;
}

static int exec_free(uintptr_t addr) {
  mutexLock(&exec_lock);
  for (int i = 0; i < MAX_EXEC_REGIONS; i++) {
    ExecRegion *r = &exec_regions[i];
    if (r->used && r->rx == addr) {
      jitClose(&r->jit);
      r->used = 0;
      mutexUnlock(&exec_lock);
      return 1;
    }
  }
  mutexUnlock(&exec_lock);
  return 0;
}

// copies into the staging copy and makes it executable
static void exec_write(ExecRegion *r, uintptr_t dst, const void *src, size_t n) {
  const size_t off = dst - r->rx;
  mutexLock(&exec_lock);
  memcpy(r->rw + off, src, n);
  Result rc = 1;
  if (!publish_ranges_broken) {
    KaihenJitRange range = { off, n };
    rc = kaihenJitPublishRanges(&r->jit, &range, 1);
    if (R_FAILED(rc)) {
      debug_log("geode: kaihenJitPublishRanges failed (%x), publishing whole buffers\n", rc);
      publish_ranges_broken = 1;
    }
  }
  if (R_FAILED(rc)) {
    rc = jitTransitionToWritable(&r->jit);
    memcpy(r->rw + off, src, n);
    if (R_SUCCEEDED(rc))
      rc = jitTransitionToExecutable(&r->jit);
    if (R_FAILED(rc))
      debug_log("geode: Jit publish failed: %x\n", rc);
  }
  mutexUnlock(&exec_lock);
}

/* ------------------------------------------------------------------------
 * writes into mapped module code through kaiHEN
 * ------------------------------------------------------------------------ */

static Service ro_session;
static int ro_session_ok;
static Mutex code_lock;

static int module_code_write(uintptr_t dst, const void *src, size_t n) {
  if (!ro_session_ok)
    return 0;
  KaihenCodeWrite writes[KAIHEN_CODE_WRITE_MAX_RANGES];
  mutexLock(&code_lock);
  while (n) {
    // one request: page-bounded ranges, at most 64 / 64 KiB
    size_t count = 0, total = 0;
    uintptr_t a = dst;
    while (n - total && count < KAIHEN_CODE_WRITE_MAX_RANGES) {
      size_t chunk = 0x1000 - (a & 0xfff);
      if (chunk > n - total) chunk = n - total;
      if (total + chunk > KAIHEN_CODE_WRITE_MAX_PAYLOAD) break;
      writes[count].address = a;
      writes[count].size = (u32)chunk;
      writes[count].flags = 0;
      count++;
      total += chunk;
      a += chunk;
    }
    u32 written = 0;
    Result rc = kaihenWriteCode(&ro_session, writes, count, src, total, &written);
    if (R_FAILED(rc)) {
      debug_log("geode: kaihenWriteCode %p (+%zx) failed: %x\n", (void *)dst, total, rc);
      mutexUnlock(&code_lock);
      return 0;
    }
    dst += total;
    src = (const uint8_t *)src + total;
    n -= total;
  }
  mutexUnlock(&code_lock);
  return 1;
}

// handles dst if it lies in code; returns 1 when it did
static int code_write(void *dst, const void *src, size_t n) {
  const uintptr_t a = (uintptr_t)dst;
  if (a >= code_hi || a + n <= code_lo)
    return 0;
  ExecRegion *r = exec_find(a, n);
  if (r) {
    exec_write(r, a, src, n);
    return 1;
  }
  so_module *m = so_module_at(a);
  if (m && a - (uintptr_t)m->load_virtbase < m->code_size) {
    // copy src first: it may be code too, or overlap dst
    void *tmp = malloc(n);
    memcpy(tmp, src, n);
    module_code_write(a, tmp, n);
    free(tmp);
    return 1;
  }
  return 0;
}

static void *ext_memcpy(void *dst, const void *src, size_t n) {
  if (n && code_write(dst, src, n))
    return dst;
  return memcpy(dst, src, n);
}

static void *ext_memmove(void *dst, const void *src, size_t n) {
  if (n && code_write(dst, src, n))
    return dst;
  return memmove(dst, src, n);
}

static void *ext_memcpy_chk(void *dst, const void *src, size_t n, size_t dstlen) {
  (void)dstlen;
  return ext_memcpy(dst, src, n);
}

static void *ext_memmove_chk(void *dst, const void *src, size_t n, size_t dstlen) {
  (void)dstlen;
  return ext_memmove(dst, src, n);
}

static void *ext_mmap(void *addr, size_t len, int prot, int flags, int fd, long off) {
  if (prot & LINUX_PROT_EXEC) {
    if (addr && (flags & (LINUX_MAP_FIXED | LINUX_MAP_FIXED_NOREPLACE))) {
      errno = LINUX_EEXIST; // no placement near a given address
      return LINUX_MAP_FAILED;
    }
    void *p = exec_alloc(len);
    if (!p) {
      errno = LINUX_ENOMEM;
      return LINUX_MAP_FAILED;
    }
    return p;
  }
  return mmap_fake(addr, len, prot, flags, fd, off);
}

static int ext_munmap(void *addr, size_t len) {
  if (exec_free((uintptr_t)addr))
    return 0;
  return munmap_fake(addr, len);
}

static int ext_mprotect(void *addr, size_t len, int prot) {
  (void)addr; (void)len; (void)prot;
  return 0; // code is written through kaiHEN, data is always RW
}

/* ------------------------------------------------------------------------
 * dlopen / dlsym / dladdr for Geode and mods
 * ------------------------------------------------------------------------ */

#define DL_GLOBAL ((void *)0x474c4f42)

static char dl_error[300];
static int dl_error_set;

static void set_dl_error(const char *fmt, ...) {
  va_list va;
  va_start(va, fmt);
  vsnprintf(dl_error, sizeof(dl_error), fmt, va);
  va_end(va);
  dl_error_set = 1;
  debug_log("geode: dl: %s\n", dl_error);
}

static so_module *valid_module(void *handle) {
  for (so_module *m = so_first_module(); m; m = m->next)
    if (m == handle)
      return m;
  return NULL;
}

static uintptr_t ext_resolve(so_module *mod, const char *name);

static void *ext_dlopen(const char *name, int flags) {
  if (!name)
    return DL_GLOBAL;
  so_module *m = so_module_named(name);
  if (m)
    return m;
  if (flags & LINUX_RTLD_NOLOAD)
    return NULL;
  struct stat st;
  const char *path = fix_path(name);
  if (name[0] != '/' || stat(path, &st) != 0) {
    // system libraries (libGLESv2.so, ...) live in the import table
    if (!strncmp(name, "lib", 3) || strstr(name, "/system/"))
      return DL_GLOBAL;
    set_dl_error("library \"%s\" not found", name);
    return NULL;
  }
  m = geode_load_library(path);
  if (!m)
    set_dl_error("could not load \"%s\"", name);
  return m;
}

static void *ext_dlsym(void *handle, const char *name) {
  if (!name)
    return NULL;
  so_module *m = valid_module(handle);
  uintptr_t addr = 0;
  if (m) {
    addr = so_lookup_export(m, name);
  } else {
    // RTLD_DEFAULT (0), RTLD_NEXT (-1), dlopen(NULL) and system libraries
    DynLibFunction *f = so_find_import(dynlib_functions, dynlib_numfunctions, name);
    if (f)
      return (void *)f->func;
    for (m = so_first_module(); m && !addr; m = m->next)
      addr = so_lookup_export(m, name);
  }
  if (!addr)
    set_dl_error("undefined symbol: %s", name);
  return (void *)addr;
}

static int ext_dlclose(void *handle) {
  (void)handle;
  return 0; // modules stay loaded
}

static char *ext_dlerror(void) {
  if (!dl_error_set)
    return NULL;
  dl_error_set = 0;
  return dl_error;
}

typedef struct {
  const char *dli_fname;
  void *dli_fbase;
  const char *dli_sname;
  void *dli_saddr;
} BionicDlInfo;

static int ext_dladdr(const void *addr, BionicDlInfo *info) {
  so_module *m = so_module_at((uintptr_t)addr);
  if (!m || !info)
    return 0;
  uintptr_t sym = 0;
  info->dli_fname = m->name;
  info->dli_fbase = m->load_virtbase;
  info->dli_sname = so_symbol_at(m, (uintptr_t)addr, &sym);
  info->dli_saddr = (void *)sym;
  return 1;
}

/* ------------------------------------------------------------------------
 * libc functions the game never needed
 * ------------------------------------------------------------------------ */

static FILE *logcat;

static void logcat_line(int prio, const char *tag, const char *msg) {
  static const char levels[] = "??VDIWEFS";
  if (!logcat) {
    char path[600];
    snprintf(path, sizeof(path), "%s/logcat.txt", base_dir);
    logcat = fopen(path, "w");
    if (!logcat)
      return;
  }
  fprintf(logcat, "%c %s: %s\n", (prio >= 0 && prio < 9) ? levels[prio] : '?',
          tag ? tag : "", msg ? msg : "");
  fflush(logcat);
}

static int ext_log_write(int prio, const char *tag, const char *msg) {
  logcat_line(prio, tag, msg);
  return 1;
}

static int ext_log_vprint(int prio, const char *tag, const char *fmt, va_list va) {
  char buf[2048];
  vsnprintf(buf, sizeof(buf), fmt, va);
  logcat_line(prio, tag, buf);
  return 1;
}

static int ext_log_print(int prio, const char *tag, const char *fmt, ...) {
  va_list va;
  va_start(va, fmt);
  int r = ext_log_vprint(prio, tag, fmt, va);
  va_end(va);
  return r;
}

static int ext_log_buf_print(int buf_id, int prio, const char *tag, const char *fmt, ...) {
  (void)buf_id;
  va_list va;
  va_start(va, fmt);
  int r = ext_log_vprint(prio, tag, fmt, va);
  va_end(va);
  return r;
}

static int enosys(void) {
  errno = LINUX_ENOSYS;
  return -1;
}

static int warn_enosys(const char *what) {
  static char warned[16][24];
  for (int i = 0; i < 16; i++) {
    if (!strcmp(warned[i], what))
      break;
    if (!warned[i][0]) {
      strncpy(warned[i], what, sizeof(warned[i]) - 1);
      debug_log("geode: unsupported call: %s\n", what);
      break;
    }
  }
  return enosys();
}

static int ext_epoll_create1(int flags) { (void)flags; return warn_enosys("epoll_create1"); }
static int ext_epoll_ctl(int a, int b, int c, void *d) { (void)a; (void)b; (void)c; (void)d; return warn_enosys("epoll_ctl"); }
static int ext_epoll_wait(int a, void *b, int c, int d) { (void)a; (void)b; (void)c; (void)d; return warn_enosys("epoll_wait"); }
static int ext_eventfd(unsigned v, int flags) {
  int fd = eventfd_fake(v, flags);
  if (fd < 0)
    debug_log("geode: eventfd failed (errno %d)\n", errno);
  return fd;
}
static int ext_pipe2(int fds[2], int flags) { (void)flags; return pipe_fake(fds); }
static long ext_sendmsg(int fd, const void *m, int f) { (void)fd; (void)m; (void)f; return warn_enosys("sendmsg"); }
static int ext_mmsg(int fd, void *v, unsigned n, int f) { (void)fd; (void)v; (void)n; (void)f; return warn_enosys("sendmmsg/recvmmsg"); }
static int ext_accept4(int fd, void *addr, unsigned *len, int flags) { (void)flags; return accept_fake(fd, addr, len); }
static void *ext_cmsg_nxthdr(void *mhdr, void *cmsg) { (void)mhdr; (void)cmsg; return NULL; }
static void *ext_getservby(const char *a, const char *b) { (void)a; (void)b; return NULL; }
static char *ext_if_indextoname(unsigned idx, char *name) { (void)idx; (void)name; errno = 6; return NULL; }
static long ext_ptrace(long req, ...) { (void)req; errno = LINUX_EPERM; return -1; }
static long ext_process_vm_readv(int pid, const void *l, unsigned long ln, const void *r, unsigned long rn, unsigned long f) {
  (void)pid; (void)l; (void)ln; (void)r; (void)rn; (void)f;
  return enosys();
}
static int ext_prctl(int op, ...) { (void)op; return 0; }
static int ext_pthread_sigmask(int how, const void *set, void *old) { (void)how; (void)set; (void)old; return 0; }
static int ext_raise(int sig) { debug_log("geode: raise(%d)\n", sig); return 0; }
static int ext_register_atfork(void *a, void *b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; return 0; }
static void ext__Exit(int code) { _exit(code); }
static int ext_getpagesize(void) { return 0x1000; }
static const char *ext_getprogname(void) { return "com.robtopx.geometryjump"; }
static int ext_ret0(void) { return 0; }
static int ext_isatty(int fd) { (void)fd; errno = 25; return 0; }
static long ext_pathconf(const char *p, int name) { (void)p; return name == 3 ? 255 : 4096; }
static int ext_readlink(const char *p, char *b, size_t n) { (void)p; (void)b; (void)n; errno = LINUX_EINVAL; return -1; }
static int ext_readlink_chk(const char *p, char *b, size_t n, size_t bl) { (void)bl; return ext_readlink(p, b, n); }
static int ext_symlink(const char *a, const char *b) { (void)a; (void)b; errno = LINUX_EPERM; return -1; }

static int ext_getentropy(void *buf, size_t len) {
  randomGet(buf, len);
  return 0;
}

static void ext_arc4random_buf(void *buf, size_t len) {
  randomGet(buf, len);
}

static char *ext_getcwd(char *buf, size_t size) {
  char tmp[600];
  if (!getcwd(tmp, sizeof(tmp)))
    return NULL;
  const char *p = strchr(tmp, ':') ? strchr(tmp, ':') + 1 : tmp;
  if (!buf) {
    buf = malloc(size ? size : strlen(p) + 1);
    if (!size) size = strlen(p) + 1;
  }
  if (strlen(p) + 1 > size) {
    errno = 34; // ERANGE
    return NULL;
  }
  strcpy(buf, p);
  return buf;
}

static int ext_unlink(const char *p) { return unlink(fix_path(p)); }
static int ext_rmdir(const char *p) { return rmdir(fix_path(p)); }
static int ext_ftruncate(int fd, long len) { return ftruncate(fd, len); }
static int ext_truncate(const char *p, long len) {
  int fd = open(fix_path(p), O_WRONLY);
  if (fd < 0) return -1;
  int r = ftruncate(fd, len);
  close(fd);
  return r;
}
static int ext_fsync(int fd) { return fsync(fd); }

static long ext_pwrite64(int fd, const void *buf, size_t n, long off) {
  off_t old = lseek(fd, 0, SEEK_CUR);
  if (lseek(fd, off, SEEK_SET) < 0) return -1;
  long r = write_fake(fd, buf, n);
  lseek(fd, old, SEEK_SET);
  return r;
}

static long ext_pread64(int fd, void *buf, size_t n, long off) {
  off_t old = lseek(fd, 0, SEEK_CUR);
  if (lseek(fd, off, SEEK_SET) < 0) return -1;
  long r = read_fake(fd, buf, n);
  lseek(fd, old, SEEK_SET);
  return r;
}

static long ext_pread64_chk(int fd, void *buf, size_t n, long off, size_t bl) {
  (void)bl;
  return ext_pread64(fd, buf, n, off);
}

static long ext_sendfile(int out_fd, int in_fd, long *offset, size_t count) {
  char buf[0x4000];
  off_t old = 0;
  if (offset) {
    old = lseek(in_fd, 0, SEEK_CUR);
    lseek(in_fd, *offset, SEEK_SET);
  }
  long total = 0;
  while ((size_t)total < count) {
    size_t want = count - total > sizeof(buf) ? sizeof(buf) : count - total;
    long got = read_fake(in_fd, buf, want);
    if (got <= 0) break;
    long put = write_fake(out_fd, buf, got);
    if (put <= 0) break;
    total += put;
    if (put < got) break;
  }
  if (offset) {
    *offset += total;
    lseek(in_fd, old, SEEK_SET);
  }
  return total;
}

static int ext_dup(int fd) { return dup(fd); }

static void *ext_memchr_chk(const void *s, int c, size_t n, size_t bl) { (void)bl; return memchr(s, c, n); }
static int ext_poll_chk(void *fds, unsigned n, int t, size_t sz) { (void)sz; return poll_fake(fds, n, t); }
static int ext_FD_ISSET_chk(int fd, const void *set, size_t sz) {
  (void)sz;
  const unsigned long *bits = set;
  return (bits[fd / 64] >> (fd % 64)) & 1;
}

// bionic's struct statvfs (arm64)
typedef struct {
  unsigned long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree,
                f_favail, f_fsid, f_flag, f_namemax;
  uint32_t spare[6];
} BionicStatvfs;

static int ext_statvfs(const char *p, BionicStatvfs *out) {
  (void)p;
  memset(out, 0, sizeof(*out));
  out->f_bsize = out->f_frsize = 0x4000;
  out->f_blocks = 0x100000;
  out->f_bfree = out->f_bavail = 0x80000;
  out->f_files = out->f_ffree = out->f_favail = 0x100000;
  out->f_namemax = 255;
  return 0;
}

// days since 1970-01-01 for a civil date (Howard Hinnant's algorithm)
static long days_from_civil(long y, unsigned m, unsigned d) {
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long)doe - 719468;
}

static long ext_timegm(struct tm *tm) {
  long days = days_from_civil(tm->tm_year + 1900L, tm->tm_mon + 1, tm->tm_mday);
  return days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
}

static char *ext_mkdtemp(char *tmpl) {
  size_t len = strlen(tmpl);
  if (len < 6) { errno = LINUX_EINVAL; return NULL; }
  for (int tries = 0; tries < 100; tries++) {
    for (size_t i = len - 6; i < len; i++) {
      u8 r;
      randomGet(&r, 1);
      tmpl[i] = "abcdefghijklmnopqrstuvwxyz0123456789"[r % 36];
    }
    if (mkdir(fix_path(tmpl), 0700) == 0)
      return tmpl;
  }
  return NULL;
}

static int ext_flock(int fd, int op) { (void)fd; (void)op; return 0; }

// bionic stdin/stdout/stderr are FILE* variables pointing into __sF
static FILE *ext_stdin = (FILE *)fake_sF[0];
static FILE *ext_stdout = (FILE *)fake_sF[1];
static FILE *ext_stderr = (FILE *)fake_sF[2];

// unlinkat/openat/fdopendir for libc++'s filesystem: paths only, AT_FDCWD
#define LINUX_AT_FDCWD -100
#define LINUX_AT_REMOVEDIR 0x200
static int ext_unlinkat(int dirfd, const char *p, int flags) {
  if (dirfd != LINUX_AT_FDCWD && p[0] != '/') return warn_enosys("unlinkat(dirfd)");
  return (flags & LINUX_AT_REMOVEDIR) ? rmdir(fix_path(p)) : unlink(fix_path(p));
}
static int ext_openat(int dirfd, const char *p, int flags, int mode) {
  if (dirfd != LINUX_AT_FDCWD && p[0] != '/') return warn_enosys("openat(dirfd)");
  return open_fake(p, flags, mode);
}
static void *ext_fdopendir(int fd) { (void)fd; warn_enosys("fdopendir"); return NULL; }

extern double __trunctfdf2(long double);

static DynLibFunction ext_functions[] = {
  // code writes and executable memory (see the top of the file)
  { "memcpy", (uintptr_t)&ext_memcpy },
  { "memmove", (uintptr_t)&ext_memmove },
  { "__memcpy_chk", (uintptr_t)&ext_memcpy_chk },
  { "__memmove_chk", (uintptr_t)&ext_memmove_chk },
  { "mmap", (uintptr_t)&ext_mmap },
  { "mmap64", (uintptr_t)&ext_mmap },
  { "munmap", (uintptr_t)&ext_munmap },
  { "mprotect", (uintptr_t)&ext_mprotect },
  // dynamic linker
  { "dlopen", (uintptr_t)&ext_dlopen },
  { "dlsym", (uintptr_t)&ext_dlsym },
  { "dlclose", (uintptr_t)&ext_dlclose },
  { "dlerror", (uintptr_t)&ext_dlerror },
  { "dladdr", (uintptr_t)&ext_dladdr },
  { "dl_iterate_phdr", (uintptr_t)&so_dl_iterate_phdr },
  // logging to <geode dir>/logcat.txt
  { "__android_log_write", (uintptr_t)&ext_log_write },
  { "__android_log_print", (uintptr_t)&ext_log_print },
  { "__android_log_vprint", (uintptr_t)&ext_log_vprint },
  { "__android_log_buf_print", (uintptr_t)&ext_log_buf_print },
  // fortify
  { "__memchr_chk", (uintptr_t)&ext_memchr_chk },
  { "__memset_chk", (uintptr_t)&__memset_chk_fake },
  { "__strchr_chk", (uintptr_t)&__strchr_chk_fake },
  { "__strrchr_chk", (uintptr_t)&__strrchr_chk_fake },
  { "__strlen_chk", (uintptr_t)&__strlen_chk_fake },
  { "__strncat_chk", (uintptr_t)&__strncat_chk_fake },
  { "__strncpy_chk", (uintptr_t)&__strncpy_chk_fake },
  { "__vsnprintf_chk", (uintptr_t)&__vsnprintf_chk_fake },
  { "__poll_chk", (uintptr_t)&ext_poll_chk },
  { "__pread64_chk", (uintptr_t)&ext_pread64_chk },
  { "__readlink_chk", (uintptr_t)&ext_readlink_chk },
  { "__FD_ISSET_chk", (uintptr_t)&ext_FD_ISSET_chk },
  // misc bionic
  { "__system_property_get", (uintptr_t)&__system_property_get_fake },
  { "__register_atfork", (uintptr_t)&ext_register_atfork },
  { "__trunctfdf2", (uintptr_t)&__trunctfdf2 },
  { "_Exit", (uintptr_t)&ext__Exit },
  { "getpagesize", (uintptr_t)&ext_getpagesize },
  { "getprogname", (uintptr_t)&ext_getprogname },
  { "getentropy", (uintptr_t)&ext_getentropy },
  { "arc4random_buf", (uintptr_t)&ext_arc4random_buf },
  { "prctl", (uintptr_t)&ext_prctl },
  { "ptrace", (uintptr_t)&ext_ptrace },
  { "process_vm_readv", (uintptr_t)&ext_process_vm_readv },
  { "pthread_sigmask", (uintptr_t)&ext_pthread_sigmask },
  { "raise", (uintptr_t)&ext_raise },
  { "eglGetProcAddress", (uintptr_t)&eglGetProcAddress },
  { "posix_memalign", (uintptr_t)&posix_memalign_fake },
  { "stdin", (uintptr_t)&ext_stdin },
  { "stdout", (uintptr_t)&ext_stdout },
  { "stderr", (uintptr_t)&ext_stderr },
  { "fputwc", (uintptr_t)&putwc_fake },
  // strings / time
  { "strnlen", (uintptr_t)&strnlen },
  { "memmem", (uintptr_t)&memmem },
  { "localtime_r", (uintptr_t)&localtime_r },
  { "mktime", (uintptr_t)&mktime },
  { "timegm", (uintptr_t)&ext_timegm },
  { "strptime", (uintptr_t)&strptime },
  { "nextafterf", (uintptr_t)&nextafterf },
  // files
  { "getcwd", (uintptr_t)&ext_getcwd },
  { "chdir", (uintptr_t)&chdir_fake },
  { "realpath", (uintptr_t)&realpath_fake },
  { "readlink", (uintptr_t)&ext_readlink },
  { "symlink", (uintptr_t)&ext_symlink },
  { "link", (uintptr_t)&ext_symlink },
  { "unlink", (uintptr_t)&ext_unlink },
  { "rmdir", (uintptr_t)&ext_rmdir },
  { "unlinkat", (uintptr_t)&ext_unlinkat },
  { "openat", (uintptr_t)&ext_openat },
  { "fdopendir", (uintptr_t)&ext_fdopendir },
  { "mkdtemp", (uintptr_t)&ext_mkdtemp },
  { "ftruncate", (uintptr_t)&ext_ftruncate },
  { "ftruncate64", (uintptr_t)&ext_ftruncate },
  { "truncate", (uintptr_t)&ext_truncate },
  { "fsync", (uintptr_t)&ext_fsync },
  { "fdatasync", (uintptr_t)&ext_fsync },
  { "pwrite64", (uintptr_t)&ext_pwrite64 },
  { "pread64", (uintptr_t)&ext_pread64 },
  { "sendfile", (uintptr_t)&ext_sendfile },
  { "dup", (uintptr_t)&ext_dup },
  { "flock", (uintptr_t)&ext_flock },
  { "fchmod", (uintptr_t)&ext_ret0 },
  { "fchmodat", (uintptr_t)&ext_ret0 },
  { "fchown", (uintptr_t)&ext_ret0 },
  { "futimens", (uintptr_t)&ext_ret0 },
  { "utime", (uintptr_t)&ext_ret0 },
  { "utimensat", (uintptr_t)&ext_ret0 },
  { "msync", (uintptr_t)&ext_ret0 },
  { "isatty", (uintptr_t)&ext_isatty },
  { "pathconf", (uintptr_t)&ext_pathconf },
  { "statvfs", (uintptr_t)&ext_statvfs },
  // network / events
  { "pipe2", (uintptr_t)&ext_pipe2 },
  { "accept4", (uintptr_t)&ext_accept4 },
  { "sendmsg", (uintptr_t)&ext_sendmsg },
  { "sendmmsg", (uintptr_t)&ext_mmsg },
  { "recvmmsg", (uintptr_t)&ext_mmsg },
  { "__cmsg_nxthdr", (uintptr_t)&ext_cmsg_nxthdr },
  { "getservbyname", (uintptr_t)&ext_getservby },
  { "getservbyport", (uintptr_t)&ext_getservby },
  { "if_indextoname", (uintptr_t)&ext_if_indextoname },
  { "epoll_create1", (uintptr_t)&ext_epoll_create1 },
  { "epoll_ctl", (uintptr_t)&ext_epoll_ctl },
  { "epoll_wait", (uintptr_t)&ext_epoll_wait },
  { "eventfd", (uintptr_t)&ext_eventfd },
};

// only when no module has them (the game exports __emutls_get_address)
extern void *__emutls_get_address(void *);
extern void _Unwind_Resume(void *);
static DynLibFunction ext_fallback[] = {
  { "__emutls_get_address", (uintptr_t)&__emutls_get_address },
  { "_Unwind_Resume", (uintptr_t)&_Unwind_Resume },
};

// The Geode launcher renames these in the game so that they come from
// libc++_shared: the game's statically linked runtime has its own.
static const char *const cxx_first[] = {
  "__gxx_personality_v0", "__cxa_throw", "__cxa_rethrow",
  "__cxa_allocate_exception", "__cxa_end_catch", "__cxa_begin_catch",
  "__cxa_guard_abort", "__cxa_guard_acquire", "__cxa_guard_release",
  "__cxa_free_exception",
};

static uintptr_t table_lookup(const DynLibFunction *t, size_t n, const char *name) {
  for (size_t i = 0; i < n; i++)
    if (!strcmp(t[i].symbol, name))
      return t[i].func;
  return 0;
}

// Android's order: libc (our tables), the library itself, then DT_NEEDED
static uintptr_t ext_resolve(so_module *mod, const char *name) {
  uintptr_t a;
  if (cxx_mod && mod != cxx_mod) {
    for (size_t i = 0; i < sizeof(cxx_first) / sizeof(*cxx_first); i++)
      if (!strcmp(name, cxx_first[i]) && (a = so_lookup_export(cxx_mod, name)))
        return a;
  }
  if ((a = table_lookup(ext_functions, sizeof(ext_functions) / sizeof(*ext_functions), name)))
    return a;
  if ((a = table_lookup(dynlib_functions, dynlib_numfunctions, name)))
    return a;
  if ((a = so_lookup_export(mod, name)))
    return a;
  for (int i = 0; i < mod->num_needed; i++) {
    so_module *dep = so_module_named(mod->needed[i]);
    if (dep && dep != mod && (a = so_lookup_export(dep, name)))
      return a;
  }
  for (so_module *m = so_first_module(); m; m = m->next)
    if (m != mod && (a = so_lookup_export(m, name)))
      return a;
  return table_lookup(ext_fallback, sizeof(ext_fallback) / sizeof(*ext_fallback), name);
}

/* ------------------------------------------------------------------------
 * loading
 * ------------------------------------------------------------------------ */

so_module *geode_load_library(const char *path) {
  mutexLock(&load_lock);
  so_module *already = so_module_named(path);
  if (already) {
    mutexUnlock(&load_lock);
    return already;
  }

  so_module *mod = calloc(1, sizeof(*mod));
  int rc = so_load(mod, path, region_cur, region_left);
  if (rc < 0) {
    debug_log("geode: could not read %s (%d)\n", path, rc);
    free(mod);
    mutexUnlock(&load_lock);
    return NULL;
  }
  const size_t used = ALIGN_MEM(mod->load_size, 0x1000);
  region_cur += used;
  region_left -= used;

  void *base = so_place_one(mod);
  int missing = 0, mapped = 0;
  for (int attempt = 0; base && attempt < 4 && !mapped; attempt++) {
    if (attempt)
      so_copy_segments(mod); // relocations are not repeatable in place
    so_relocate(mod);
    missing = so_resolve_with(mod, ext_resolve);
    void *got = so_map(mod);
    if (got == base) {
      mapped = 1;
    } else {
      // something else took the spot meanwhile: try again where RO wants it
      debug_log("geode: %s moved from %p to %p, relocating again\n", mod->soname, base, got);
      base = got;
    }
  }
  if (!mapped) {
    debug_log("geode: could not map %s\n", path);
    mutexUnlock(&load_lock);
    return NULL;
  }

  so_flush_caches(mod);
  code_range_add((uintptr_t)mod->load_virtbase, (uintptr_t)mod->load_virtbase + mod->code_size);
  debug_log("geode: loaded %s at %p (%zu KB, %d missing imports)\n", mod->soname,
            mod->load_virtbase, mod->load_size / 1024, missing);
  if (strstr(path, GEODE_SO_NAME))
    geode_missing_imports = missing;
  mutexUnlock(&load_lock);

  so_execute_init_array(mod);
  so_free_temp(mod);
  return mod;
}

const char *geode_base_dir(void) { return base_dir; }
const char *geode_internal_dir(void) { return internal_dir; }

static int file_exists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0;
}

int geode_start(void *vm) {
  char geode_path[600], cxx_path[600];
  snprintf(geode_path, sizeof(geode_path), "%s/%s", path_base(), GEODE_SO_NAME);
  snprintf(cxx_path, sizeof(cxx_path), "%s/%s", path_base(), CXX_SO_NAME);
  if (!file_exists(geode_path)) {
    debug_log("geode: no %s, starting without Geode\n", GEODE_SO_NAME);
    return 0;
  }
  if (!file_exists(cxx_path)) {
    debug_log("geode: %s is missing (needed by Geode)\n", CXX_SO_NAME);
    return 0;
  }

  // Android launcher layout: <base>/game (GD dir), <base>/save, internal files
  snprintf(base_dir, sizeof(base_dir), "%s/geode", path_base());
  snprintf(internal_dir, sizeof(internal_dir), "%s/internal", base_dir);
  mkdir(base_dir, 0777);
  mkdir(internal_dir, 0777);
  {
    char p[600];
    snprintf(p, sizeof(p), "%s/game", base_dir);
    mkdir(p, 0777);
    snprintf(p, sizeof(p), "%s/save", base_dir);
    mkdir(p, 0777);
    // test builds: Geode's log thread hides where a crash happens, so log
    // synchronously unless the user already has Geode settings
    snprintf(p, sizeof(p), "%s/save/geode", base_dir);
    mkdir(p, 0777);
    snprintf(p, sizeof(p), "%s/save/geode/mods", base_dir);
    mkdir(p, 0777);
    snprintf(p, sizeof(p), "%s/save/geode/mods/geode.loader", base_dir);
    mkdir(p, 0777);
    snprintf(p, sizeof(p), "%s/save/geode/mods/geode.loader/settings.json", base_dir);
    if (!file_exists(p)) {
      FILE *f = fopen(p, "w");
      if (f) {
        fputs("{\"log-thread\": false}", f);
        fclose(f);
      }
    }
    snprintf(p, sizeof(p), "%s/game_version.txt", internal_dir);
    if (!file_exists(p)) {
      FILE *f = fopen(p, "w");
      if (f) {
        fputs(DEFAULT_GAME_VERSION_CODE, f);
        fclose(f);
      }
    }
  }

  // the game and fmod are hook targets too
  for (so_module *m = so_first_module(); m; m = m->next)
    code_range_add((uintptr_t)m->load_virtbase, (uintptr_t)m->load_virtbase + m->code_size);

  Result rc = kaihenGetRoSession(&ro_session);
  ro_session_ok = R_SUCCEEDED(rc);
  if (!ro_session_ok)
    debug_log("geode: no ldr:ro session (%x): hooks will not work\n", rc);

  debug_log("geode: loading %s\n", CXX_SO_NAME);
  cxx_mod = geode_load_library(cxx_path);
  if (!cxx_mod)
    return 0;
  debug_log("geode: loading %s\n", GEODE_SO_NAME);
  geode_mod = geode_load_library(geode_path);
  if (!geode_mod)
    return 0;

  // Android's linker refuses a library with unresolved imports; Geode's are
  // game functions, so missing ones mean another GD version than Geode's
  if (geode_missing_imports) {
    fatal_error("Geode does not match this version of the game:\n"
                "%d game functions it needs are missing\n(list in debug.log).\n\n"
                "Use the GD version this Geode release supports,\n"
                "or delete %s to play without Geode.",
                geode_missing_imports, GEODE_SO_NAME);
  }

  typedef int (*JniOnLoad)(void *vm, void *reserved);
  JniOnLoad onload = (JniOnLoad)so_lookup_export(geode_mod, "JNI_OnLoad");
  if (!onload) {
    debug_log("geode: Geode has no JNI_OnLoad\n");
    return 0;
  }
  debug_log("geode: calling JNI_OnLoad (geodeEntry)\n");
  onload(vm, NULL);
  debug_log("geode: Geode is up\n");
  return 1;
}

#endif
