#!/usr/bin/env bash
# kernel/patches.sh: the kernel patches in the order they go on, one path per line. They are the
# platform's (kernel/patches/) and each device's own (devices/*/kernel/patches/), by number.
set -euo pipefail
cd "$(dirname "$0")/.."
for p in "$PWD"/kernel/patches/*.patch "$PWD"/devices/*/kernel/patches/*.patch; do
  [[ ! -e $p ]] || printf '%s\t%s\n' "${p##*/}" "$p"
done | LC_ALL=C sort | cut -f2
