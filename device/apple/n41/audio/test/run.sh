#!/usr/bin/env bash
# run.sh ZIMAGE: runs the speaker HAL with Android's own tinyalsa in an emulator.
# With a kernel that has snd-aloop it records what was played; without, it tests silence.
# CXX/CC: a compiler that links static 32-bit ARM programs.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); zimage=${1:?usage: run.sh ZIMAGE}
tag=refs/tags/android-12.1.0_r22
w=${WORK:-$(mktemp -d)}; mkdir -p "$w"/inc/{hardware,system,cutils,log,sys,tinyalsa} "$w/ta" "$w/root/dev" "$w/root/proc"
get() { [[ -s $3 ]] || curl -fsS --retry 4 --max-time 60 "https://android.googlesource.com/platform/$1/+/$tag/$2?format=TEXT" | base64 -d > "$3"; }
pids=()
for h in audio hardware audio_effect; do get hardware/libhardware "include/hardware/$h.h" "$w/inc/hardware/$h.h" & pids+=($!); done
for h in audio audio-base audio-base-utils audio-hal-enums audio_common-base audio_policy audio_effect audio_effect-base; do
  get system/media "audio/include/system/$h.h" "$w/inc/system/$h.h" & pids+=($!); done
for h in graphics graphics-base graphics-base-v1.0 graphics-base-v1.1 graphics-base-v1.2 graphics-sw; do
  get system/core "libsystem/include/system/$h.h" "$w/inc/system/$h.h" & pids+=($!); done
for h in native_handle bitops; do get system/core "libcutils/include/cutils/$h.h" "$w/inc/cutils/$h.h" & pids+=($!); done
for h in asoundlib mixer_plugin pcm_plugin; do get external/tinyalsa "include/tinyalsa/$h.h" "$w/inc/tinyalsa/$h.h" & pids+=($!); done
for f in mixer.c mixer_hw.c mixer_plugin.c pcm.c pcm_hw.c pcm_plugin.c snd_utils.c mixer_io.h pcm_io.h snd_utils.h; do
  get external/tinyalsa $f "$w/ta/$f" & pids+=($!); done
for p in "${pids[@]}"; do wait "$p"; done
printf '#pragma once\n#include <stdio.h>\n#define ALOGE(...) (printf("E: " __VA_ARGS__), printf("\\n"))\n#define ALOGW(...) (printf("W: " __VA_ARGS__), printf("\\n"))\n' > "$w/inc/log/log.h"
printf '#pragma once\n#include <stdint.h>\nstatic inline int32_t property_get_int32(const char*, int32_t d) { return d; }\n' > "$w/inc/cutils/properties.h"
[[ -z ${NEED_CDEFS:-} ]] || printf '#pragma once\n#ifdef __cplusplus\n#define __BEGIN_DECLS extern "C" {\n#define __END_DECLS }\n#else\n#define __BEGIN_DECLS\n#define __END_DECLS\n#endif\n' > "$w/inc/sys/cdefs.h"
for f in "$w"/ta/*.c; do ${CC:-arm-linux-gnueabihf-gcc} -O2 -w -D_GNU_SOURCE -I"$w/inc" -I"$w/ta" -c "$f" -o "${f%.c}.o"; done
${CXX:-arm-linux-gnueabihf-g++} -std=c++17 -O2 -w -static -pthread -I"$w/inc" -DCARD_NAME='"Loopback"' \
  "$here/test.cpp" "$here/../audio_hw.cpp" "$w"/ta/*.o -ldl -o "$w/root/init"
(cd "$w/root" && find . | cpio -o -H newc 2>/dev/null) > "$w/initramfs.cpio"
timeout 90 qemu-system-arm -M virt -cpu cortex-a15 -m 512 -nographic -nic none -no-reboot -kernel "$zimage" \
  -initrd "$w/initramfs.cpio" -append 'console=ttyAMA0 quiet panic=-1' < /dev/null > "$w/log" 2>&1 || true
grep -aE '^(ok|FAIL|E:|W:|     |AUDIO TEST)|panic' "$w/log" || tail -30 "$w/log"
grep -aq 'AUDIO TEST PASSED' "$w/log"
