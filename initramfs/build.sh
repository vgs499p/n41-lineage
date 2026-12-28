#!/usr/bin/env bash
# initramfs/build.sh OUT: the static first stage as OUT/initramfs.cpio.
# Apple's firmware is not in it: scripts/make-payload.sh adds yours, on your computer.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); out=${1:?usage: build.sh OUT}
root=$(mktemp -d); trap 'rm -rf "$root"' EXIT
${CC:-arm-linux-gnueabihf-gcc} -static -Os -s -Wall -Wextra -Werror -o "$root/init" "$here/init.c"
mkdir -p "$root"/{dev,proc,sys,host,system}
(cd "$root" && find . | LC_ALL=C sort | cpio -o -H newc --quiet -R 0:0) > "$out/initramfs.cpio"
ls -l "$out/initramfs.cpio"
