#!/usr/bin/env bash
# run.sh ZIMAGE: runs the camera HAL in an emulator, on a kernel with vivid built in.
# CC and CXX: a clang that links static 32-bit ARM programs.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); zimage=${1:?usage: run.sh ZIMAGE}
tag=refs/tags/android-12.1.0_r22
w=${WORK:-$(mktemp -d)}; mkdir -p "$w"/inc/{hardware,system,cutils,log,sys,utils,camera} "$w"/{jpeg,obj,root,meta}
get() { [[ -s $3 ]] || curl -fsS --retry 4 --max-time 60 "https://android.googlesource.com/platform/$1/+/$tag/$2?format=TEXT" | base64 -d > "$3"; }
pids=()
for h in hardware camera3 camera_common gralloc fb; do get hardware/libhardware "include/hardware/$h.h" "$w/inc/hardware/$h.h" & pids+=($!); done
for h in graphics graphics-base graphics-base-v1.0 graphics-base-v1.1 graphics-base-v1.2 graphics-sw; do
  get system/core "libsystem/include/system/$h.h" "$w/inc/system/$h.h" & pids+=($!); done
for h in native_handle compiler; do get system/core "libcutils/include/cutils/$h.h" "$w/inc/cutils/$h.h" & pids+=($!); done
for h in camera_metadata camera_metadata_tags camera_vendor_tags; do get system/media "camera/include/system/$h.h" "$w/inc/system/$h.h" & pids+=($!); done
get system/core libsystem/include/system/camera.h "$w/inc/system/camera.h" & pids+=($!)
get system/media private/camera/include/camera_metadata_hidden.h "$w/inc/camera_metadata_hidden.h" & pids+=($!)
for c in camera_metadata camera_metadata_tag_info; do get system/media "camera/src/$c.c" "$w/meta/$c.c" & pids+=($!); done
for p in "${pids[@]}"; do wait "$p"; done
if [[ ! -s $w/jpeg/jpeglib.h ]]; then
  curl -fsS --retry 4 "https://android.googlesource.com/platform/external/libjpeg-turbo/+archive/$tag.tar.gz" | tar -xz -C "$w/jpeg"
fi
cat > "$w/inc/log/log.h" <<'H'
#pragma once
#include <stdio.h>
#include <stdlib.h>
#define ALOGE(...) (printf("E: " __VA_ARGS__), printf("\n"))
#define ALOGI(...) (printf("     " __VA_ARGS__), printf("\n"))
#define ALOGW ALOGE
#define ALOGV(...) ((void)0)
#define ALOGD(...) ((void)0)
#define android_errorWriteLog(...) ((void)0)
#define LOG_ALWAYS_FATAL_IF(c, ...) ((c) ? abort() : (void)0)
H
cp "$w/inc/log/log.h" "$w/inc/cutils/log.h"
printf '#pragma once\n#include <stdint.h>\nstatic inline int32_t property_get_int32(const char* k, int32_t v) { (void)k; return v; }\n#include <string.h>\n#define PROPERTY_VALUE_MAX 92\nstatic inline int property_get(const char* k, char* o, const char* v) { (void)k; strcpy(o, v); return (int)strlen(o); }\n' > "$w/inc/cutils/properties.h"
[[ -z ${NEED_CDEFS:-} ]] || printf '#pragma once\n#ifdef __cplusplus\n#define __BEGIN_DECLS extern "C" {\n#define __END_DECLS }\n#else\n#define __BEGIN_DECLS\n#define __END_DECLS\n#endif\n' > "$w/inc/sys/cdefs.h"
# The JPEG library without its assembler, by the file list Android has
objs=()
build() { # COMPILER OBJ FLAGS... SRC
  local cc=$1 o=$2; shift 2
  [[ -s $o ]] || $cc -O2 -w -c "$@" -o "$o"
}
for c in $(sed -n '/name: "libjpeg-defaults"/,/^}/p' "$w/jpeg/Android.bp" | grep -oE '"j[a-z0-9_-]+\.c"' | tr -d '"' | sort -u) jsimd_none.c; do
  [[ -e $w/jpeg/$c ]] || continue
  o=$w/obj/${c%.c}.o; [[ " ${objs[*]:-} " == *" $o "* ]] && continue
  objs+=("$o"); build "$CC" "$o" -I"$w/jpeg" "$w/jpeg/$c" &
  (( ${#objs[@]} % 8 )) || wait
done
wait
objs+=("$w/obj/camera_metadata.o")
build "$CC" "$w/obj/camera_metadata.o" -D_GNU_SOURCE -include stddef.h -I"$w/inc" -I"$w/meta" "$w/meta/camera_metadata.c"
$CXX -std=c++17 -D_GNU_SOURCE -O2 -mfpu=neon -w -static -pthread -I"$w/inc" -I"$w/jpeg" -DCAMERA_DRIVER='"vivid"' \
  "$here"/test.cpp "$here"/../{camera,image,video}.cpp "${objs[@]}" -o "$w/root/init"
(cd "$w/root" && find . | cpio -o -H newc 2>/dev/null) > "$w/initramfs.cpio"
timeout 100 qemu-system-arm -M virt -cpu cortex-a15 -m 1024 -nographic -nic none -no-reboot -kernel "$zimage" \
  -initrd "$w/initramfs.cpio" -append 'console=ttyAMA0 loglevel=4 panic=-1 vivid.n_devs=2 vivid.no_error_inj=1' < /dev/null > "$w/log" 2>&1 || true
grep -aE '^(ok|FAIL|E:|     |CAMERA TEST)|panic' "$w/log" || tail -30 "$w/log"
grep -aq 'CAMERA TEST PASSED' "$w/log"
