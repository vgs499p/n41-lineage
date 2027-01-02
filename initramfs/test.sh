#!/usr/bin/env bash
# initramfs/test.sh ZIMAGE INITRAMFS: starts the kernel and the first stage in QEMU's "virt"
# machine, on an ext4 disk laid out like the phone's. Shows nothing about Apple's hardware.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); zimage=$1; initramfs=$2
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
# shellcheck disable=SC2086
${CC:-arm-linux-gnueabihf-gcc} ${UAPI:+-isystem $UAPI} -D_GNU_SOURCE -static -Os -s -Wall -o "$w/init" "$here/test-init.c"
mkdir -p "$w"/s/{dev,proc,sys,mnt,config,data,vendor,debug_ramdisk,second_stage_resources,system/bin} "$w"/v/firmware "$w"/d/android "$w"/d/usr/lib/firmware
ln -s usr/lib "$w/d/lib"
cp "$w/init" "$w/s/system/bin/init"; echo old > "$w/v/replaced"; mkdir -p "$w/d/android/over/vendor"; echo new > "$w/d/android/over/vendor/replaced"; touch "$w/v/marker" "$w/d/usr/lib/firmware/marker"
image() { rm -f "$2"; truncate -s "$3" "$2"; mke2fs -q -t ext4 -d "$1" "$2"; }
image "$w/s" "$w/d/android/system.img" 16M
image "$w/v" "$w/d/android/vendor.img" 8M
image "$w/d" "$w/p1" 64M
# One MBR partition from sector 2048, so that it has a PARTUUID (4e343100-01)
{ head -c 440 /dev/zero; printf '\000\061\064\116\000\000'
  printf '\000\000\000\000\203\000\000\000\000\010\000\000\000\000\002\000'; head -c 48 /dev/zero
  printf '\125\252'; head -c $((2047 * 512)) /dev/zero; cat "$w/p1"; } > "$w/disk.img"
timeout 100 qemu-system-arm -M virt -cpu cortex-a15 -smp 2 -m 1024 -nographic -nic none -no-reboot \
  -kernel "$zimage" -initrd "$initramfs" \
  -drive "file=$w/disk.img,format=raw,if=none,id=d" -device virtio-blk-device,drive=d \
  -append "console=ttyAMA0 loglevel=7 printk.devkmsg=on panic=1 root=PARTUUID=4e343100-01 android.dir=/android" > "$w/log" 2>&1 || true
grep -aE 'first-stage|TEST|panic|Oops|rust' "$w/log" || tail -40 "$w/log"
[[ -z ${LOG:-} ]] || cp "$w/log" "$LOG"
grep -aq 'TEST RESULT PASS' "$w/log"
# The log the first stage keeps, as another system would find it after the restart
dd if="$w/disk.img" of="$w/after" bs=512 skip=2048 status=none
e2fsck -fy "$w/after" > /dev/null || true
debugfs -R 'cat /android/boot.log' "$w/after" 2>/dev/null > "$w/boot.log"
grep -aq 'TEST RESULT PASS' "$w/boot.log" || { echo "boot.log lacks the kernel's messages"; exit 1; }
echo "boot.log: $(wc -l < "$w/boot.log") lines"
# USB=1: the kernel has a made-up cable, so the serial port must have been tried
[[ -z ${USB:-} ]] || grep -aq 'TEST ok: log over USB after the change' "$w/log" || { echo "the USB log was not tried"; exit 1; }
