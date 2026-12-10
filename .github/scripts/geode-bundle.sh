#!/bin/sh
# Builds out/geode_bundle.zip: Geode's Android loader, the Android C++ runtime
# it needs and Geode's resources, laid out to extract into the game folder.
set -eu

GEODE_VERSION=v6.1.0
LAUNCHER_VERSION=1.9.1

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
dl() { curl -fsSL --retry 4 -o "$1" "$2"; }

dl "$work/geode.zip" "https://github.com/geode-sdk/geode/releases/download/$GEODE_VERSION/geode-$GEODE_VERSION-android64.zip"
dl "$work/resources.zip" "https://github.com/geode-sdk/geode/releases/download/$GEODE_VERSION/resources.zip"
dl "$work/launcher.apk" "https://github.com/geode-sdk/android-launcher/releases/download/$LAUNCHER_VERSION/geode-launcher-v$LAUNCHER_VERSION.apk"

b="$work/bundle"
mkdir -p "$b/geode/internal/geode/resources/geode.loader"
unzip -q -j "$work/geode.zip" Geode.android64.so -d "$b"
unzip -q -j "$work/launcher.apk" lib/arm64-v8a/libc++_shared.so -d "$b"
unzip -q "$work/resources.zip" -d "$b/geode/internal/geode/resources/geode.loader"
cat > "$b/README-geode.txt" <<EOT
Geode $GEODE_VERSION for gdash_ounce (Switch 2)

Extract everything here into your game folder (next to gdash_ounce.nro,
libcocos2dcpp.so, libfmod.so and assets/). Needs the full game 2.2091
(Android 2.2.145, version code 43).

  Geode.android64.so    Geode $GEODE_VERSION, Android build, unmodified
  libc++_shared.so      Android C++ runtime (from Geode's Android launcher $LAUNCHER_VERSION)
  geode/internal/geode/resources/geode.loader/   Geode's resources

To play without Geode, delete Geode.android64.so.
Logs: debug.log, crash.txt, geode/logcat.txt
Geode: https://geode-sdk.org (BSL-1.0)
EOT

mkdir -p out
rm -f out/geode_bundle.zip
out=$(cd out && pwd)
(cd "$b" && zip -qr9 "$out/geode_bundle.zip" .)
echo "built out/geode_bundle.zip"
