# Geode on Switch 2: research notes

Branch: `geode-test`. Nothing here is built or tested yet.

## Status (hardware, Dec 2026)

Working on Switch 2 with GD 2.2091 (Android 2.2.145, version code 43) and
Geode v6.1.0: the loader boots, the Geode menu opens, the index loads and
mods install and run (tested with Eclipse).

Fixes that got it there:
- GD must be 2.2091: an older lib leaves ~156 Geode imports unresolved.
- pthread calls return Linux errno values (ETIMEDOUT 110): newlib's 116 made
  libc++'s condition_variable throw and killed Geode's async workers.
- eventfd is a loopback UDP socket connected to itself (curl's multi wakeup).
- Unknown JNI methods returning arrays (getScreenInsets) return NULL.
- crash.txt: abort() writes a backtrace; libc++ abort messages go to
  debug.log. Hard faults under hbloader don't reach our exception handler.

## TL;DR

It looks doable. The game version matches, and kaiHEN (libkaihen 20261201) now
has the two pieces a hooking mod loader needs: writing into already-mapped
code, and writable JIT memory. We'd need a small custom build of Geode
(one swapped-out file in TulipHook) plus loader work in this port. Stock mods
should then run unmodified.

## Version match

| | Version |
|---|---|
| This port | GD 2.2.14x arm64 APKs (tested on 2.2.145 / 2.2.148) |
| Geode Android launcher (`android-launcher`, `Constants.kt`) | `SUPPORTED_VERSION_STRING = "2.2.145"`, version codes 37-43 |
| Geode loader | v6.1.0, `GEODE_GD_VERSION 2.2091` (that's 2.2.145 on Android) |

So use a **2.2.145** APK. 2.2.148 isn't supported by Geode yet. Check the
version code: the launcher wants 41-43 without a warning, and the README here
lists 2.2.145 as code 42.

## How Geode boots on Android

1. Launcher (Java) loads `libc++_shared.so`, `libfmod.so`, `libcocos2dcpp.so`.
2. `liblauncherfix.so` redirects `fopen`/`rename` paths and renames a few of the
   game's exported C++ exception symbols so they don't clash with
   `libc++_shared` (the game links libc++ statically).
3. Launcher loads `Geode.android64.so`. Its `JNI_OnLoad` calls `geodeEntry()`.
4. Geode hooks game functions with TulipHook, then loads mods: it unzips each
   `.geode` and `dlopen`s `<id>.android64.so`.
5. Java callbacks Geode calls (static methods on
   `com/geode/launcher/utils/GeodeUtils`): getBaseDirectory,
   getInternalDirectory, getLaunchArguments, getLauncherVersion,
   getPermissionStatus, requestPermission, getScreenInsets, openFolder,
   openWebview, readClipboard, writeClipboard, selectFiles, restartGame,
   reportPlatformCapability.

Our loader already does steps 1-2 itself (load and relocate `.so`s, resolve
imports, fake JNI), so the launcher's role is mostly covered. Step 2's renaming
isn't needed: we pick which module each of Geode's imports resolves to.

## The hard part: code patching

TulipHook's Android path (`src/target/PosixTarget.cpp`):
- trampolines: `mmap(RWX)`, including "near" maps read from `/proc/self/maps`
- hooks: `mprotect(RWX)` on game code, then `memcpy` into it

Neither works on kaiHEN: game code is mapped RX by `ldr:ro`, and there's no
RWX. But libkaihen now has:

- **`kaihenWriteCode`** (RO command 65018): "Writes into the caller's own
  code: its executable and read-only module segments ... such as a hook's
  branch in a function." Up to 64 ranges, 4 KiB each, 64 KiB per call, with an
  optional expected-bytes check. RO publishes to every core's I-cache. This
  replaces `mprotect` + `memcpy`.
- **libounce `Jit` API**, backed by kaiHEN (`-lkaihen`): RW staging memory plus
  an RX mapping, published with `kaihenJitPublishRanges`. This replaces the
  RWX `mmap` for trampolines.
- **`kaihenMapJitImage`**: maps a position-independent ELF in one go with
  per-page R/RW/RX. Another way to load mod `.so`s at runtime, besides `ldr:ro`
  NRO mapping like we already do.

TulipHook already abstracts this behind `Target` (`allocatePage`,
`protectMemory`, `rawWriteMemory`). The iOS target does the same trick for
iOS 26 TXM (writes go through a debugger instead of `mprotect`). So the plan is
a `KaihenTarget`: `rawWriteMemory` → `kaihenWriteCode`, `allocatePage` → `Jit`
memory, `protectMemory` → no-op.

Geode's `Geode.android64.so` would call into the NRO for these through two or
three extra imports our loader resolves (e.g. `__ounce_code_write`,
`__ounce_exec_alloc`), so the TulipHook change stays tiny.

Rejected: trapping the faulting stores in an exception handler and emulating
them. It avoids rebuilding Geode but means decoding every AArch64 store form,
and it's fragile.

## What `Geode.android64.so` v6.1.0 imports (1465 symbols)

NEEDED: `libEGL libz libc libm libdl liblog libGLESv2 libc++_shared
libcocos2dcpp libfmod`.

Compared with our import table (`source/*.c`, about 457 names):
- ~1008 game/cocos C++ symbols: come from `libcocos2dcpp.so` exports.
- ~186 libc++/ABI symbols (`std::`, `__cxa_*`, `_Unwind_Resume`,
  `__gxx_personality_v0`): load the NDK `libc++_shared.so` (from the launcher
  APK or the NDK) as a 4th module.
- ~95 libc/bionic bits we don't shim yet. Mostly easy: `__*_chk` fortify
  wrappers, `realpath/getcwd/readlink/unlink/rmdir/symlink/ftruncate/fsync`,
  `localtime_r/mktime/timegm/strptime`, `getentropy/arc4random_buf`,
  `__system_property_get`, `dladdr`, `eglGetProcAddress`,
  `__android_log_vprint`, `__emutls_get_address`, `stdin/stdout/stderr`.
- Needs real work: **`epoll_create1/epoll_ctl/epoll_wait` + `eventfd` +
  `pipe2`** (Geode 6's async runtime) need an epoll emulation on top of
  `poll`/BSD sockets. `sendmsg/recvmmsg/sendmmsg`, `accept4`.
- Stubs are fine: `ptrace`, `process_vm_readv`, `prctl`, `pthread_sigmask`,
  `__register_atfork`, `raise` (crash-handler stuff).

## Networking / index

The game already reaches boomlings, so sockets and DNS work. The Geode index
(`api.geode-sdk.org`) is HTTPS through Geode's own bundled curl/TLS. It needs a
CA bundle; `net_init()` already exports Horizon's trusted roots for the game's
OpenSSL, so point Geode at the same file.

## Plan

1. **Loader groundwork** (no Geode yet): generalise `main.c` from "fmod + game"
   to an ordered module list; add `libc++_shared.so` as a module; per-module
   import resolution; a real `dlopen/dlsym/dladdr` that can load a `.so` at
   runtime (needed for mods).
2. **Shims**: the ~95 libc symbols above, epoll emulation, the `GeodeUtils`
   JNI static methods (base dir = `<nro dir>/geode`, clipboard/webview/etc.
   stubbed).
3. **Geode build**: CI job that builds Geode v6.1.0 for android64 with the
   patched TulipHook target (Android NDK + Geode CMake, BSL-1.0). Turn off
   Geode's self-updater so it doesn't replace our build with stock.
4. **First hardware test**: Geode with zero mods: reaches the menu, shows the
   Geode button. Then one tiny mod, then the in-game index.

Open questions for hardware testing:
- Does `kaihenWriteCode` accept writes into our RO-mapped NRO-wrapped `.so`
  (it says "module segments", which they are)? Easy probe: patch one
  instruction in the game, read it back.
- Memory: `Geode.android64.so` is 22 MB on disk. Fine against the library heap.
- Threads: `kaihenWriteCode` needs no thread executing the range. Geode
  installs most hooks at startup, so that's OK; enabling or disabling mods at
  runtime may need a restart, which is how Geode works anyway.
