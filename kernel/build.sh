#!/usr/bin/env bash
# kernel/build.sh OUT: Orchard's Linux 7.4 with Android's options: one kernel for all
# devices of the platform, and a device tree for each one in devices/.
# Needs clang, lld, rustc + rust-src and bindgen (see .github/workflows/kernel.yml).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); . "$here/../versions.env"
out=$(mkdir -p "${1:?usage: build.sh OUT}" && cd "$1" && pwd); src=$out/linux
mk=(make -C "$src" ARCH=arm LLVM="${LLVM:-1}" -j"$(nproc)")

if [[ ! -d $src/.git ]]; then
  git init -q "$src"
  git -C "$src" fetch -q --depth=1 "$LINUX_REPO" "$LINUX_COMMIT"
  git -C "$src" checkout -q FETCH_HEAD
fi
while read -r p; do echo "$p"; git -C "$src" apply --index "$p"; done < <(bash "$here/patches.sh")

# The rules on Wi-Fi channels per country. cfg80211 asks for them before /vendor is there and
# not again, so they go into the kernel (signed by their maintainer, checked by cfg80211).
mkdir -p "$out/firmware"
for f in regulatory.db regulatory.db.p7s; do
  curl -fsSL --retry 3 -o "$out/firmware/$f" "$REGDB_REPO/plain/$f?h=$REGDB_TAG"
done
(cd "$out/firmware" && printf '%s  %s\n' "$REGDB_SHA256" regulatory.db "$REGDB_SIG_SHA256" regulatory.db.p7s | sha256sum -c)

"${mk[@]}" rustavailable
"${mk[@]}" orchard_applearmv7_defconfig
"$src/scripts/kconfig/merge_config.sh" -m -O "$src" "$src/.config" "$here/android.config"
"$src/scripts/config" --file "$src/.config" --set-str EXTRA_FIRMWARE_DIR "$out/firmware"
"${mk[@]}" olddefconfig

# Kconfig drops options silently; name every one that did not survive.
missing=0
while read -r want; do
  case $want in
    CONFIG_*=*)              grep -qxF "$want" "$src/.config" || { echo "not set: $want"; missing=1; } ;;
    '# CONFIG_'*' is not set') s=${want#\# }; s=${s% is not set}
                             grep -q "^$s=" "$src/.config" && { echo "still on: $s"; missing=1; } ;;
  esac
done < "$here/android.config"
cp "$src/.config" "$out/config.txt"
(( missing == 0 )) || { echo "android.config was not taken in full"; exit 1; }

"${mk[@]}" zImage dtbs
cp "$src/arch/arm/boot/zImage" "$out/"
for port in "$here"/../devices/*/port.toml; do
  get() { sed -nE "s/^$1 *= *\"([^\"]*)\".*/\1/p" "$port"; }
  cp "$src/arch/arm/boot/dts/apple/$(get tree)" "$out/$(get dtb)"
done
