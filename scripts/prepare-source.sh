#!/usr/bin/env bash
# Our changes on top of the synced source. Runs before the mtimes are set.
set -euo pipefail
: "${SRC:?}" "${GITHUB_WORKSPACE:?}" "${MESA_VENDOR:?}"
here=$GITHUB_WORKSPACE
rm -rf "$SRC/device/apple" "$SRC/vendor/apple-mesa"
mkdir -p "$SRC/device/apple" "$SRC/vendor/apple-mesa"
cp -R "$here/device/apple/armv7" "$SRC/device/apple/"
for d in "$here"/devices/*/; do
  [[ -f $d/port.toml ]] || { echo "::error::$d is empty: git submodule update --init"; exit 1; }
  rsync -a --exclude .git "$d" "$SRC/device/apple/$(basename "$d")/"
done
cp -R "$MESA_VENDOR/lib" "$SRC/vendor/apple-mesa/"
while read -r patch; do
  project=$(dirname "${patch#"$here"/patches/}")
  echo "Patching $project: $(basename "$patch")"
  patch -d "$SRC/$project" -p1 --fuzz=0 --no-backup-if-mismatch < "$patch"
done < <(find "$here/patches" -name '*.patch' | sort)
