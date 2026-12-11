<div align=center>

<img src="extras/banner.png" alt="Banner" width="60%">

</div>
<h1 align=center>Geometry Dash · Switch Port</h1>

<h2 align=center>⚡ Now on GD 2.2091 — with the Geode mod loader ⚡</h2>

> [!IMPORTANT]
> **v2.0 runs Geometry Dash 2.2091 (Android 2.2.145) with [Geode](https://geode-sdk.org) v6.1.0 on Switch 2.**
> Browse the Geode index and install mods right in the game (yes, Eclipse works).
> Geode needs exactly **2.2091** — see [Geode](#geode-switch-2) below.
>
> **v2.1: 1080p handheld, up to 4K docked, 120 Hz, and PC `-uhd` textures**
> (optional) — see [1080p/4K, 120 Hz and -uhd textures](#1080p4k-120-hz-and--uhd-textures-switch-2).
> Thanks to [@shodowlo](https://github.com/shodowlo).

A wrapper/port of the Android releases of **Geometry Dash**, **Meltdown**,
**SubZero**, **World**, and **Lite**. It loads the original arm64 game binaries —
`libcocos2dcpp.so` (RobTop's cocos2d-x 2.2 fork + the game) and the stock
`libfmod.so` — patches them and runs them inside a minimal Android-like
environment natively on the Switch.

### Switch 2 (kaiHEN)

This fork builds for **Switch 2 running [kaiHEN](https://github.com/ouncebrew/kaihen)**
by default, using the [ounce-devkit](https://github.com/ouncebrew/ounce-devkit)
(libounce in place of libnx, OunceVK — NVK + Zink — in place of Switch 1 Mesa).
The install layout below is the same; launch hbmenu by holding **R** while
opening a game, then start the port from there.

What differs from the Switch 1 build:

* **Code mapping goes through kaiHEN's `ldr:ro`.** A kaiHEN game process may not
  call `svcMapProcessCodeMemory` / `svcSetProcessMemoryPermission`, so each
  Android `.so` is described to RO as an NRO in place (text RX, ro R, data RW)
  and RO maps it. See the comment above `so_place_all()` in `source/so_util.c`.
* **SaltyNX** hooks are no-ops (it's a Switch 1 Atmosphere sysmodule).
* Thread pinning uses whatever cores the process core mask grants instead of
  assuming Switch 1's four.
* `debug.log` (loader layout, module addresses, fatal errors) and `stderr.log`
  (OunceVK/Mesa output) are written next to `gdash_ounce.nro`. Grab these if
  something breaks on hardware.

### Download

Grab `gdash_ounce.nro` from the [Releases](../../releases) page (Switch 2 /
kaiHEN). Every push to `main` publishes a new `gdash_ounce.nro` there as the
latest release, and every push builds one under [Actions](../../actions)
(open a run and download its `gdash_switch2` artifact).

### Geode (Switch 2)

[Geode](https://geode-sdk.org) runs on the Switch 2 build. It needs the
**full game 2.2091** (Android `2.2.145`, version code 43) — the version Geode
v6.1.0 targets. Other versions start without Geode (the port refuses to load it
and says why).

1. Set up the game as below with the `libcocos2dcpp.so`, `libfmod.so` and
   `assets/` from a **2.2.145** APK.
2. Download `geode_bundle.zip` from the same release and extract it into the
   game folder. It contains `Geode.android64.so` (Geode v6.1.0, unmodified),
   `libc++_shared.so` (the Android C++ runtime, from Geode's Android launcher)
   and Geode's resources under `geode/internal/`.
3. Start the game: the Geode button is on the main menu. Mods download from the
   index and are installed under `geode/game/geode/mods/`.

To play without Geode, delete `Geode.android64.so`. Geode's files live in
`geode/` in the game folder (`geode/logcat.txt` is its log). If something
crashes, `debug.log`, `crash.txt` and `geode/logcat.txt` are what to send.

How it works (code patching through kaiHEN, JIT pages for hooks, a small
dynamic linker for mods) is written up in [docs/GEODE.md](docs/GEODE.md).

### 1080p/4K, 120 Hz and -uhd textures (Switch 2)

* **Resolution:** 1920x1080 handheld; docked, the console's TV output
  resolution (3840x2160 at 4K). It's picked when the game starts, so restart
  after docking or undocking. Set `screen_width`/`screen_height` in
  `config.txt` to force a size.
* **120 Hz:** on by default (`target_fps = 120`). The handheld screen and
  120 Hz TVs run at 120; a 60 Hz TV runs at 60. Lower `target_fps` if docked
  4K stutters.
* **-uhd textures (optional):** copy the `-uhd` files from the PC/Steam
  version's `Geometry Dash/Resources` folder into `assets/` (e.g.
  `GJ_GameSheet-uhd.png`) and the game uses them, like the PC's High texture
  quality. Without them it keeps the Android `-hd` sprites. `uhd_textures = 0`
  turns this off.

Contributed by [@shodowlo](https://github.com/shodowlo).

### How to install

Your saves and settings folder from the Switch 1 port works as-is: copy it
over and drop `gdash_ounce.nro` in.

You need a **2.2.14x arm64** Android release (**2.2.145** for Geode); extract the files from your own
legally-owned copy of the game.

Compatibility has been checked against the supplied **full game 2.2.145**
arm64 package (code 43), **2.2.148** Meltdown (code 15), SubZero (code 13),
World (code 15), and Lite (code 44), alongside the older full-game library.
The port handles both the older GNU and the newer Android libc++ string layouts
used by these releases.

Create a separate folder for each game you install and fill it:

```
/switch/<anything>/
  gdash_ounce.nro
  libcocos2dcpp.so        # from the APK's lib/arm64-v8a/
  libfmod.so              # from the APK's lib/arm64-v8a/
  assets/                 # the entire contents of the APK's assets/ folder
  config.txt              # created on first run
  prefs.txt               # created on first run; includes anonymous network ID
  cacert.pem               # generated from the Switch firmware trust store
  save/                    # created on first run; game saves
```

### Notes

This will not run in applet/album mode — it needs the full memory of a game
override. Launch hbmenu by holding **R** while opening an installed title
(on kaiHEN, the first R-launch after starting HEN may open the game itself;
close it and do it again), then start the port. On Switch 1 a forwarder also
works.

`config.txt` is created on first run:

* `screen_width` / `screen_height` — render resolution (up to 3840x2160);
  `-1` picks 1920x1080 handheld and the console's TV output resolution docked
  (3840x2160 at 4K). It is picked at start: restart after docking or undocking.
* `target_fps` — frame rate, **120** by default. The port asks the system
  for 120 Hz (handheld screen, or a 120 Hz TV) and falls back to 60 fps on a
  60 Hz display.
* `uhd_textures` — **1** by default: when `assets/` has the `-uhd` sprites
  (e.g. `GJ_GameSheet-uhd.png`), use them as the PC version's High texture
  quality does. The Android build alone stops at the `-hd` sprites, which 1080p
  stretches about 1.7x. `0` keeps `-hd`.
* `cursor_speed` — pointer speed of the stick-driven cursor, px/s at 720p.
* `menu_autosave_interval_seconds` — menu save cooldown, **30** seconds by
  default; `0` disables menu autosaves. Old `autosave_interval_seconds` entries
  are ignored so older test configurations use the new menu-only default.

### How to build

Install the devkitPro Switch toolchain and portlibs:

```sh
pacman -S devkitA64 switch-tools libnx switch-sdl2 switch-mesa switch-libdrm_nouveau
```

For Switch 2, also install the ounce devkit (`libounce`, `ouncevk`,
`libkaihen`) by running `sh install.sh` from
[ounce-devkit](https://github.com/ouncebrew/ounce-devkit).

Then `make` for Switch 2, or `make SWITCH1=1` for the original Switch 1 build.

No local toolchain? Use Docker the same way CI does: the "Build the devkit
image" step in `.github/workflows/build.yml` makes an `ounce-devkit` image
from devkitPro's image plus the three [ounce] packages, then:

```sh
docker run --rm -v "$PWD:/build/gdash" -w /build/gdash ounce-devkit make
```

(The devkit's own `docker build` works too, but it syncs pacman with
pkg.devkitpro.org, which sometimes answers 403.)

### Credits

* naga (NaGaa95) for the original Geometry Dash Switch port this fork builds on.
* The kaiHEN / ounce-devkit contributors for the Switch 2 homebrew runtime and SDK.
* TheOfficialFloW for the original Android so-loader.
* hatoving for the Geometry Dash PS Vita port this one is based on.
* fgsfds for max_nx / the Switch so-loader groundwork reused here.

### Support

Support naga, the original port's author:

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/D1D1P2MOG)

### Legal

This project has no affiliation with RobTop Games. "Geometry Dash" and
related marks belong to their respective owners. No assets or program code
from the original game or its Android release are included here. We do not
condone piracy; users must own a legal copy of the game.

Unless noted otherwise, the source in this repository is under the MIT
License, as stated in the original port and in the headers of its source files.
