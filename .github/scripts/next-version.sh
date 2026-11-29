#!/bin/sh
# Prints the version of the next release: APP_VERSION from the Makefile, or,
# when a release tag for that version already exists, one patch version above
# the newest release tag (vX.Y.Z, optionally with a suffix like -switch2).
set -eu

base=$(sed -n 's/^APP_VERSION[[:space:]]*:=[[:space:]]*//p' Makefile | tr -d '[:space:]')
tags=$(git tag --list 'v[0-9]*' | sed -n 's/^v\([0-9]*\.[0-9]*\.[0-9]*\).*$/\1/p' | sort -t. -k1,1n -k2,2n -k3,3n)
latest=$(printf '%s\n' "$tags" | tail -n1)

taken() { printf '%s\n' "$tags" | grep -qx "$1"; }
newer() { [ "$(printf '%s\n%s\n' "$1" "$2" | sort -t. -k1,1n -k2,2n -k3,3n | tail -n1)" = "$1" ] && [ "$1" != "$2" ]; }

if [ -z "$latest" ] || { ! taken "$base" && newer "$base" "$latest"; }; then
  echo "$base"
else
  echo "$latest" | awk -F. '{ printf "%d.%d.%d\n", $1, $2, $3 + 1 }'
fi
