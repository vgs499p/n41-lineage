#!/bin/sh
# install-beside.sh FILES: runs as root on the phone, in the Linux Orchard installed there.
# FILES holds zImage, n41.dtb, initramfs.cpio, system.img.zst and vendor.img.zst.
# Adds Android beside that Linux: two images in /android and a boot entry of its own, as
# Orchard's docs/boot-contract.md describes. Leaves the default entry, the Linux and the
# partitions alone. "install-beside.sh --remove" takes it off again, Android's data included.
set -eu
R=${ROOT:-}                      # only for tests
[ -r "$R/etc/orchard/boot-entry" ] || { echo "not a system Orchard installed"; exit 1; }
opts=$(sed -n 's/^options=//p' "$R/etc/orchard/boot-entry")
case " $opts " in *' root=PARTUUID='*) ;; *) echo "its boot entry names no PARTUUID"; exit 1 ;; esac
uuid=${opts#*root=PARTUUID=}; uuid=${uuid%% *}
token=lineage-${uuid%%-*}; version=19.1; id=$token-$version
entry=$R/boot/loader/entries/$id.conf; files=$R/boot/$token; images=$R/android
if [ "${1:-}" = --remove ]; then
    rm -f "$entry"; rm -rf "$files" "$images"; echo "Removed $id"; exit 0
fi
from=${1:?usage: install-beside.sh FILES | --remove}
for f in zImage n41.dtb initramfs.cpio system.img.zst vendor.img.zst; do
    [ -f "$from/$f" ] || { echo "missing: $from/$f"; exit 1; }
done
ls "$R"/lib/firmware/apple/sgx543-n4[12]/gl-event.pds >/dev/null || { echo "no GPU firmware in /lib/firmware/apple"; exit 1; }
# 1.75 GiB of images and 1 GiB for Android's data
free=$(df -Pk "$R/" | awk 'NR==2 {print $4}')
[ "$free" -ge 2883584 ] || { echo "needs 2.75 GiB free, there is $((free / 1024)) MiB"; exit 1; }

mkdir -p "$images" "$files/$version" "$R/boot/loader/entries"
for i in system vendor; do
    zstd -dqf --sparse "$from/$i.img.zst" -o "$images/$i.img.new"; mv "$images/$i.img.new" "$images/$i.img"
done
cp "$from/zImage" "$files/$version/linux"
cp "$from/n41.dtb" "$files/$version/s5l8950x-n41.dtb"
cp "$from/initramfs.cpio" "$files/$version/initrd"
# No fbcon=map:9: the screen shows why a start failed
cat > "$entry.tmp" <<X
title LineageOS (Android 12L)
version $version
sort-key lineage
linux /$token/$version/linux
initrd /$token/$version/initrd
devicetree /$token/$version/s5l8950x-n41.dtb
options root=PARTUUID=$uuid n41.dir=/android firmware_class.path=/vendor/firmware androidboot.hardware=n41 androidboot.selinux=permissive androidboot.usbcontroller=36100000.usb log_buf_len=4M androidboot.boot_devices=none androidboot.verifiedbootstate=orange
architecture arm
X
sync; mv "$entry.tmp" "$entry"; sync
echo "Start it with: orchard launch --entry $id"
