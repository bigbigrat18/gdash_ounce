#!/bin/sh
# Builds the `ounce-devkit` Docker image: devkitPro's image (devkitA64, libnx
# and the Switch portlibs) plus the Switch 2 devkit (libounce, OunceVK,
# libkaihen). The [ounce] packages are installed from their files directly:
# syncing pacman's databases would hit pkg.devkitpro.org, which often refuses
# CI runners.
set -eu

work=$(mktemp -d)
cd "$work"
curl -fsSL -o ounce.db https://pkg.ouncebrew.org/ounce.db
for pkg in libounce ouncevk libkaihen; do
  file=$(tar -xOf ounce.db --wildcards "$pkg-[0-9]*/desc" | grep -A1 '^%FILENAME%$' | tail -n1)
  echo "$pkg: $file"
  curl -fsSL -o "$file" "https://pkg.ouncebrew.org/$file"
done
cat > Dockerfile <<'DOCKERFILE'
FROM docker.io/devkitpro/devkita64:20260219
COPY *.pkg.tar.zst /tmp/pkgs/
RUN dkp-pacman -U --noconfirm /tmp/pkgs/*.pkg.tar.zst && rm -rf /tmp/pkgs
DOCKERFILE
docker build -t ounce-devkit .
