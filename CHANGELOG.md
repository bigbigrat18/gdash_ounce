# Changelog

## 2.1.0 — 2026-12-11 — 1080p/4K, 120 Hz and -uhd textures

Thanks to [@shodowlo](https://github.com/shodowlo) for this update
(bigbigrat18/gdash_ounce#5).

- Render at 1920x1080 handheld (was 1280x720). Docked, use the console's TV
  output resolution, up to 3840x2160 at 4K. Picked at start: restart after
  docking or undocking.
- 120 Hz: the port asks the system for 120 Hz (handheld screen, or a 120 Hz TV)
  and falls back to 60 fps on a 60 Hz display. New `target_fps` option in
  `config.txt` (default 120).
- `-uhd` textures: when `assets/` has the PC version's `-uhd` sprites (from
  `Geometry Dash/Resources` of the Steam version), the game uses them like the
  PC's High texture quality. New `uhd_textures` option (default 1).
- The stick cursor moves at the same speed at any frame rate.

## 2.0.0 — 2026-12-10 — GD 2.2091 + Geode

**Geometry Dash 2.2091 with the Geode mod loader on Switch 2.**

- Load [Geode](https://geode-sdk.org) v6.1.0 on Switch 2: put `Geode.android64.so`,
  `libc++_shared.so` and Geode's resources (`geode_bundle.zip` in the release)
  next to the game. Needs the full game 2.2091 (Android 2.2.145, code 43).
- Hooks work: code patches go through kaiHEN's `ldr:ro` WriteCode, and hook
  trampolines live in JIT memory.
- A small dynamic linker for Android libraries: `dlopen`/`dlsym`/`dladdr`,
  symbol lookup by GNU/SysV hash, `DT_NEEDED` resolution, so Geode mods
  (`.geode` packages) load at runtime. Eclipse tested.
- Geode refuses to start (with a message) on a GD version it doesn't support,
  instead of crashing.
- Networking for Geode: a working `eventfd` (loopback UDP) so curl's multi
  interface runs; the mod index loads.
- Fix pthread calls returning newlib errno values: `ETIMEDOUT` is now Linux's
  110, so C++ `condition_variable::wait_for` no longer throws on a timeout.
- JNI: methods returning arrays that the fake JNI doesn't know return `NULL`.
- Crash info: `abort()` writes `crash.txt` with a backtrace (module+offset),
  and libc++ abort messages ("uncaught exception …") go to `debug.log`.
- `debug.log` records the build time at startup.
- About 95 more libc functions for Geode and mods (fortify `*_chk`, `getentropy`,
  `statvfs`, `pread64`/`pwrite64`, `timegm`, …).
- README: the 2.2.145 full game is version code 43.

## 1.1.1 — 2026-11-29

- Set the app author to dingus/bigbigrat18.
- Publish every push to `main` as the latest GitHub release (`gdash_ounce.nro`),
  numbered from `APP_VERSION` or the next patch version.

## 1.1.0 — 2026-11-25 — Switch 2 (kaiHEN) port

- Build for Switch 2 with the ounce devkit by default (`make SWITCH1=1` for Switch 1).
- Map the Android libraries through kaiHEN's `ldr:ro` service as in-place NRO images.
- Disable SaltyNX hooks on Switch 2; use the full process core mask for thread pinning.
- Write `debug.log` and `stderr.log` next to the `.nro` for hardware debugging.

## 1.0.3 — 2026-11-03

- Support the supplied full game 2.2.145 and updated 2.2.148 ARM64 releases of Meltdown, SubZero, World, and Lite.
- Handle both native C++ string layouts and the updated leaderboard bootstrap.
- Fix UTF-16 JNI startup handling shared by all five updated games, including Unicode lengths, string regions, and critical access.
- Fix A sending an extra bottom-right touch in custom-level menus (issue #7).
- Restore the working quick-save path for progress and local levels, with pending writes awaited.
- Restrict autosaves to menus with a 30-second cooldown, avoiding periodic gameplay/editor stutters (issue #8).
- Fix the first-save crash caused by unsupported native thread detachment, and reclaim completed save workers.
- Delay the first autosave by 30 seconds and remove the unreliable HOME save trigger; return to a menu before closing.
- Build the release with standard Mesa 20.
