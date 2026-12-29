#!/usr/bin/busybox sh
# The last step of an install, on the device. Orchard's install system writes our disk image,
# mounts it and runs `python3 /run/orchard/install_device.py finish PLAN` inside it. That is for a
# Linux; Android has no Python, no account and brings its own kernel, so this file is what the
# image calls python3. It speaks the same events on stdout (orchard's docs/install-protocol.md):
# Apple's firmware in, old boot entries out, our boot entry written by Orchard's boot-entries.
set -eu
[ -n "${ROOT:-}" ] || export PATH=/usr/bin
R=${ROOT:-}                             # only for tests
[ "${2:-}" = finish ] && [ -r "${3:-}" ] || { echo "Android has no Python." >&2; exit 127; }
plan=$3
die() { trap - EXIT; printf '{"event": "error", "code": "%s", "detail": "%s"}\n' "$1" "$2"; exit 1; }
done_step() { printf '{"event": "step", "step": "%s", "state": "done"%s}\n' "$1" "${2:-}"; }
trap '[ $? = 0 ] || printf "{\"event\": \"error\", \"code\": \"unexpected\", \"detail\": \"see finish.log\"}\n"' EXIT

# JSON as lines of PATH<tab>VALUE, such as `root.partuuid	1a2b`; a list's items are PATH.0, .1 ...
flat() {
    awk '
    BEGIN { RS = "\001" }
    function ws() { while (index(" \t\r\n", substr(s, i, 1)) && i <= n) i++ }
    function str(  o, ch) {
        o = ""; i++
        while ((ch = substr(s, i, 1)) != "\"") {
            if (i > n) exit 1
            if (ch == "\\") { i++; ch = substr(s, i, 1); if (ch !~ /["\\\/]/) exit 1 }
            o = o ch; i++
        }
        i++; return o
    }
    function val(p,  k, c, m) {
        ws(); c = substr(s, i, 1)
        if (c == "{" || c == "[") {
            i++; k = 0; ws()
            if (substr(s, i, 1) == (c == "{" ? "}" : "]")) { i++; return }
            while (1) {
                ws()
                if (c == "{") { m = str(); ws(); if (substr(s, i++, 1) != ":") exit 1 } else m = k++
                val(p == "" ? m : p "." m)
                ws(); if (substr(s, i, 1) != ",") break
                i++
            }
            if (substr(s, i++, 1) != (c == "{" ? "}" : "]")) exit 1
        } else if (c == "\"") printf "%s\t%s\n", p, str()
        else { m = ""; while (i <= n && substr(s, i, 1) ~ /[-+.0-9a-zA-Z]/) m = m substr(s, i++, 1); if (m == "") exit 1; printf "%s\t%s\n", p, m }
    }
    { s = $0; n = length(s); i = 1; val("") }' "$1"
}
tab=$(printf '\t')
facts=$R/run/tuxidroid-plan
sed '/"map"/s/"map": *{[^}]*}/"map": null/' "$plan" > "$facts.json"   # block numbers, long and not ours
flat "$facts.json" > "$facts" || die plan-invalid "The install plan can't be read"
get() { sed -n "s/^$1$tab//p" "$facts" | head -n 1; }
checked() { # PATH BYTES SHA256
    [ "$(($(wc -c < "$1")))" = "$2" ] && [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$3" ]
}

uuid=$(get root.partuuid); id=$(get entry.id); title=$(get entry.title); tree=$(get entry.devicetree)
case $uuid in ''|*[!0-9a-fA-F-]*) die plan-invalid "The plan names no root" ;; esac
case $id in ''|*[!a-z0-9-]*) die plan-invalid "The plan names no system" ;; esac
[ -s "$R/android/system.img" ] && [ -s "$R/android/vendor.img" ] || die image-invalid "The image holds no Android"
set -- "$R"/usr/lib/modules/*/dtb/"$tree"
[ $# = 1 ] && [ -f "$1" ] || die wrong-device "This Android has no device tree $tree: it is for another device"

bundle=$(get firmware.path)
if [ -n "$bundle" ] && [ "$bundle" != null ]; then
    bundle=$R$bundle
    checked "$bundle" "$(get firmware.bytes)" "$(get firmware.sha256)" || die firmware-mismatch "The firmware differs from the plan"
    ! tar tzf "$bundle" | grep -v '^mixin\.json$' | grep -qv '^lib/firmware/[^/]' || die unsafe-archive "The firmware holds other files"
    ! tar tzf "$bundle" | grep -q '\.\.' || die unsafe-archive "The firmware holds other files"
    work=$R/run/tuxidroid-firmware; mkdir -p "$work" "$R/usr/lib/firmware"
    tar xzf "$bundle" -C "$work"
    ! find "$work" ! -type f ! -type d | grep -q . || die unsafe-archive "The firmware holds other files"
    find "$work" -type f -exec chmod 0644 {} +
    find "$work" -type d -exec chmod 0755 {} +
    # The phone's own files (a baseband's calibration) are root's alone
    if [ -f "$work/mixin.json" ]; then
        flat "$work/mixin.json" | sed -n "s/^private\.[0-9]*$tab//p" | while read -r f; do chmod 0600 "$work/$f"; done
    fi
    [ -n "$R" ] || chown -R 0:0 "$work"
    cp -Rp "$work/lib/firmware/." "$R/usr/lib/firmware/"
    rm -f "$bundle"
    done_step firmware
fi

# Entries of roots that are no longer on the disk
entries=$R/boot/loader/entries
mkdir -p "$entries"
present=" $uuid $(sed -n "s/^present\.[0-9]*$tab//p" "$facts" | tr '\n' ' ') "
present=$(echo "$present" | tr A-F a-f)
for entry in "$entries"/*.conf; do
    [ -f "$entry" ] || continue
    old=$(sed -n 's/^options .*root=PARTUUID=\([^ ]*\).*/\1/p' "$entry" | tr A-F a-f)
    [ -n "$old" ] || continue
    case $present in *" $old "*) continue ;; esac
    named=$(sed -nE 's,^(linux|initrd|devicetree) */*,,p' "$entry")
    rm -f "$entry"
    for f in $named; do
        case $f in *..*) continue ;; esac
        grep -qsF "$f" "$entries"/*.conf || { rm -f "$R/boot/$f"; rmdir -p "$(dirname "$R/boot/$f")" 2>/dev/null || :; }
    done
done
mkdir -p "$entries"
done_step remove-old-entries

# The layer is Orchard's kernel for a Linux. This image has its own.
layer=$(get layer.path); [ -z "$layer" ] || rm -f "$R$layer"
done_step platform-layer

boot=$(get boot.partuuid); [ "$boot" != null ] || boot=
mkdir -p "$R/etc/orchard"
cat > "$R/etc/orchard/boot-entry" <<X
# Android's boot entry: read by Orchard's boot-entries
token=$id-${uuid%%-*}
title=$title
sort_key=$id
devicetree=$tree
options=root=PARTUUID=$uuid rw $(get entry.options)
boot_partuuid=$boot
X
script=$R/run/orchard/boot-entries
for c in sync default; do sh "$script" --root "${R:-/}" --boot "$R/boot" "$c" >&2 || die entry-invalid "Writing the boot entry failed"; done
set -- "$entries/$id-${uuid%%-*}"-*.conf
[ -f "$1" ] || die entry-missing "No boot entry names Android"
done_step boot-entry ", \"entry\": \"${1##*/}\""
done_step boot-default
printf '{"event": "finished"}\n'
