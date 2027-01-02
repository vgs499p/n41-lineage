#!/bin/bash
# image-test.sh IMAGE_FOLDER INSTALL_TOOLS: the end of an install, as Orchard's install system does it
# on the device, on a loop device. Runs as root on Linux with qemu-user for ARM.
set -euo pipefail
image=$1 tools=$2 w=$(mktemp -d); uuid=1a2b3c4d-0000-4000-8000-000000000001 old=99999999-0000-4000-8000-000000000002
tar xzf "$tools" -C "$w" ./boot-entries 2>/dev/null || tar xzf "$tools" -C "$w" boot-entries
python3 - "$image" "$w/disk" <<'P'
import json, subprocess, sys
m = json.load(open(sys.argv[1] + '/root.map.json'))
z = subprocess.Popen(['zstd', '-dc', '--long=27', sys.argv[1] + '/root.blocks.zst'], stdout=subprocess.PIPE)
with open(sys.argv[2], 'wb') as f:
    f.truncate(4 << 30)
    for first, count in m['ranges']:
        f.seek(first * m['block_size'])
        left = count * m['block_size']
        while left:
            b = z.stdout.read(min(left, 1 << 22))
            assert b, 'the image is too short'
            f.write(b); left -= len(b)
assert not z.stdout.read(1) and z.wait() == 0
P
tune2fs -U "$uuid" -L android "$w/disk" >/dev/null; resize2fs "$w/disk" >/dev/null 2>&1
truncate -s 64M "$w/fat"; mkfs.vfat "$w/fat" >/dev/null
mkdir "$w/run" "$w/fw" "$w/new"; n=$w/new
mount -o loop "$w/disk" "$n"
mount -t proc proc "$n/proc"; mount -t sysfs sysfs "$n/sys"; mount -t devtmpfs dev "$n/dev"
mount -t tmpfs -o mode=0755 tmpfs "$n/run"; mkdir -p "$n/run/orchard" "$n/boot"; mount --bind "$w/run" "$n/run/orchard"
mount -t vfat -o loop "$w/fat" "$n/boot"
cp "$n/etc/os-release" "$w/run/os-release"; cp "$w/boot-entries" "$w/run/"
mkdir -p "$n/boot/loader/entries" "$n/boot/old/1"; echo x > "$n/boot/old/1/linux"
printf 'title old\nlinux /old/1/linux\noptions root=PARTUUID=%s rw\n' $old > "$n/boot/loader/entries/old.conf"
mkdir -p "$w/fw/lib/firmware/apple/sgx543-n41"; echo gpu > "$w/fw/lib/firmware/apple/sgx543-n41/gl-event.pds"; echo own > "$w/fw/lib/firmware/apple/cal"
echo '{"private": ["lib/firmware/apple/cal", "lib/firmware/apple/mav5/a.mbn"]}' > "$w/fw/mixin.json"
mkdir -p "$w/fw/lib/firmware/apple/mav5"; echo modem > "$w/fw/lib/firmware/apple/mav5/a.mbn"   # a stand-in for a phone's own
(cd "$w/fw" && tar czf "$w/run/firmware.tar.gz" mixin.json lib/firmware/apple/cal lib/firmware/apple/sgx543-n41/gl-event.pds lib/firmware/apple/mav5/a.mbn); echo layer > "$w/run/layer"
python3 - "$w/run" "$image" $uuid <<'P'
import hashlib, json, pathlib, sys, tomllib
run, image = map(pathlib.Path, sys.argv[1:3])
r, fw = tomllib.loads((image / 'release-armv7.toml').read_text()), (run / 'firmware.tar.gz').read_bytes()
ranges = [[i * 9, 3] for i in range(9000)]   # a large map must not slow the phone down
(run / 'plan.json').write_text(json.dumps({'image': {'map': {'format': 1, 'ranges': ranges}}, 'account': None, 'usb_debugging': {'key': 'QAAAAc+/=='},
    'root': {'partuuid': sys.argv[3]}, 'boot': {'partuuid': 'AAAAAAAA-0000-4000-8000-000000000003'}, 'present': ['AAAAAAAA-0000-4000-8000-000000000003'],
    'layer': {'path': '/run/orchard/layer'},
    'firmware': {'path': '/run/orchard/firmware.tar.gz', 'bytes': len(fw), 'sha256': hashlib.sha256(fw).hexdigest()},
    'entry': {'id': 'android', 'title': r['name'], 'options': r['cmdline'] + ' fbcon=map:9', 'devicetree': pathlib.Path(next((run / '../new/usr/lib/modules').glob('*/dtb/*'))).name}}))
P
for run in first again; do   # an install that was cut off finishes the same root again
    time env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin chroot "$n" /usr/lib/orchard/finish /run/orchard/plan.json 2>"$w/log" | tee "$w/events" || { cat "$w/log"; exit 1; }
    cat "$w/log"
done
tail -1 "$w/events" | grep -qx '{"event": "finished"}'
cat "$n"/boot/loader/entries/*.conf "$n/boot/loader/loader.conf"; find "$n/boot" "$n/android" "$n/usr/lib/firmware" -type f -printf '%M %u %s %P\n'
[ ! -e "$n/boot/old" ] && [ ! -e "$n/boot/loader/entries/old.conf" ]
grep -qx "architecture arm" "$n"/boot/loader/entries/android-1a2b3c4d-*.conf
[ "$(stat -c '%u %a' "$n/usr/lib/firmware/apple/cal")" = '0 600' ]
[ "$(stat -c %a "$n/usr/lib/firmware/apple/sgx543-n41/gl-event.pds")" = 644 ]
[ "$(stat -c '%u %a' "$n/android/data/vendor/modem/a.mbn")" = '0 600' ] && [ ! -e "$n/usr/lib/firmware/apple/mav5" ]
[ "$(stat -c '%u %g %a' "$n/android/data/misc/adb/adb_keys")" = '1000 2000 640' ]
printf '\n\035\n\026persist.sys.usb.config\022\003adb\n\041\n\034persist.vendor.adb_keep_keys\022\0011' > "$w/want"
cmp "$w/want" "$n/android/data/property/persistent_properties" || { od -c "$n/android/data/property/persistent_properties"; exit 1; }
if find "$n/android" "$n/usr" "$n/etc" ! -uid 0 ! -path '*/misc/adb*' | grep .; then echo "these belong to another user"; exit 1; fi
file "$n/android/system.img" "$n/android/vendor.img" | grep -v tmp || :; dumpe2fs -h "$n/android/system.img" >/dev/null 2>&1
umount "$n/boot" "$n/run/orchard" "$n/run" "$n/dev" "$n/sys" "$n/proc" "$n"
e2fsck -fn "$w/disk"
echo "IMAGE TEST PASS"
