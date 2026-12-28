#!/usr/bin/env bash
# run.sh ZIMAGE: runs the Bluetooth HAL's socket in an emulator, on a kernel with Bluetooth and
# vhci built in. CXX: a clang that links static 32-bit ARM programs.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); zimage=${1:?usage: run.sh ZIMAGE}
w=${WORK:-$(mktemp -d)}; mkdir -p "$w/inc/log" "$w/root"
printf '#pragma once\n#include <stdio.h>\n#define ALOGE(...) (printf("E: " __VA_ARGS__), printf("\\n"))\n#define ALOGW ALOGE\n' > "$w/inc/log/log.h"
$CXX -std=c++17 -D_GNU_SOURCE -O2 -Wall -static -pthread -I"$w/inc" \
  -D'TEMP_FAILURE_RETRY(x)=({ ssize_t r_; do { r_ = (x); } while (r_ == -1 && errno == EINTR); r_; })' \
  "$here/test.cpp" "$here/../hci_socket.cpp" -o "$w/root/init"
(cd "$w/root" && find . | cpio -o -H newc 2>/dev/null) > "$w/initramfs.cpio"
timeout 60 qemu-system-arm -M virt -cpu cortex-a15 -m 512 -nographic -nic none -no-reboot -kernel "$zimage" \
  -initrd "$w/initramfs.cpio" -append 'console=ttyAMA0 loglevel=4 panic=-1' < /dev/null > "$w/log" 2>&1 || true
grep -aE '^(ok|FAIL|E:|     |BLUETOOTH TEST)|panic|Bluetooth:' "$w/log" || tail -30 "$w/log"
grep -aq 'BLUETOOTH TEST PASSED' "$w/log"
