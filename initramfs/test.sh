#!/usr/bin/env bash
# initramfs/test.sh ZIMAGE INITRAMFS: starts the kernel and the first stage in QEMU's "virt"
# machine, on an ext4 disk laid out like the phone's. Shows nothing about Apple's hardware.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); zimage=$1; initramfs=$2
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
# shellcheck disable=SC2086
${CC:-arm-linux-gnueabihf-gcc} ${UAPI:+-isystem $UAPI} -D_GNU_SOURCE -static -Os -s -Wall -o "$w/init" "$here/test-init.c"
mkdir -p "$w"/s/{dev,proc,sys,mnt,data,vendor,debug_ramdisk,second_stage_resources,system/bin} "$w"/v/firmware "$w"/d/android/firmware
cp "$w/init" "$w/s/system/bin/init"; touch "$w/v/marker" "$w/d/android/firmware/marker"
image() { rm -f "$2"; truncate -s "$3" "$2"; mke2fs -q -t ext4 -d "$1" "$2"; }
image "$w/s" "$w/d/android/system.img" 16M
image "$w/v" "$w/d/android/vendor.img" 8M
image "$w/d" "$w/disk.img" 64M
timeout 100 qemu-system-arm -M virt -cpu cortex-a15 -smp 2 -m 1024 -nographic -no-reboot \
  -kernel "$zimage" -initrd "$initramfs" \
  -drive "file=$w/disk.img,format=raw,if=none,id=d" -device virtio-blk-device,drive=d \
  -append "console=ttyAMA0 loglevel=7 printk.devkmsg=on panic=1 n41.root=/dev/vda n41.dir=/android" > "$w/log" 2>&1 || true
grep -aE 'n41-init|TEST|panic|Oops|rust' "$w/log" || tail -40 "$w/log"
[[ -z ${LOG:-} ]] || cp "$w/log" "$LOG"
grep -aq 'TEST RESULT PASS' "$w/log"
