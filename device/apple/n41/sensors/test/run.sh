#!/usr/bin/env bash
# run.sh ZIMAGE: runs the motion sensor HAL in an emulator, on a kernel with i2c-stub built in.
# CXX: a clang that links static 32-bit ARM programs.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); zimage=${1:?usage: run.sh ZIMAGE}
tag=refs/tags/android-12.1.0_r22
w=${WORK:-$(mktemp -d)}; mkdir -p "$w"/inc/{hardware,system,cutils,log,sys} "$w/root"
get() { [[ -s $3 ]] || curl -fsS --retry 4 --max-time 60 "https://android.googlesource.com/platform/$1/+/$tag/$2?format=TEXT" | base64 -d > "$3"; }
pids=()
for h in hardware sensors sensors-base; do get hardware/libhardware "include/hardware/$h.h" "$w/inc/hardware/$h.h" & pids+=($!); done
for h in graphics graphics-base graphics-base-v1.0 graphics-base-v1.1 graphics-base-v1.2 graphics-sw; do
  get system/core "libsystem/include/system/$h.h" "$w/inc/system/$h.h" & pids+=($!); done
get system/core libcutils/include/cutils/native_handle.h "$w/inc/cutils/native_handle.h" & pids+=($!)
for p in "${pids[@]}"; do wait "$p"; done
printf '#pragma once\n#include <stdio.h>\n#define ALOGE(...) (printf("E: " __VA_ARGS__), printf("\\n"))\n' > "$w/inc/log/log.h"
[[ -z ${NEED_CDEFS:-} ]] || printf '#pragma once\n#ifdef __cplusplus\n#define __BEGIN_DECLS extern "C" {\n#define __END_DECLS }\n#else\n#define __BEGIN_DECLS\n#define __END_DECLS\n#endif\n' > "$w/inc/sys/cdefs.h"
$CXX -std=c++17 -O2 -w -static -pthread -I"$w/inc" -DACCEL_NAME='"lis3dsh"' -DGYRO_NAME='"ap3gdl-d5"' \
  "$here/test.cpp" "$here/../sensors.cpp" -o "$w/root/init"
(cd "$w/root" && find . | cpio -o -H newc 2>/dev/null) > "$w/initramfs.cpio"
timeout 60 qemu-system-arm -M virt -cpu cortex-a15 -m 512 -nographic -nic none -no-reboot -kernel "$zimage" \
  -initrd "$w/initramfs.cpio" -append 'console=ttyAMA0 loglevel=4 panic=-1 i2c_stub.chip_addr=0x1d,0x6a' < /dev/null > "$w/log" 2>&1 || true
grep -aE '^(ok|FAIL|E:|     |SENSOR TEST)|panic|st-(accel|gyro)' "$w/log" || tail -30 "$w/log"
grep -aq 'SENSOR TEST PASSED' "$w/log"
