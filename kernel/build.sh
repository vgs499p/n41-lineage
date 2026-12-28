#!/usr/bin/env bash
# kernel/build.sh OUT: Orchard's Linux 7.4 for the N41 with Android's options.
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
for p in "$here"/patches/*.patch; do [[ -e $p ]] && git -C "$src" apply --index "$p"; done

"${mk[@]}" rustavailable
"${mk[@]}" orchard_applearmv7_defconfig
"$src/scripts/kconfig/merge_config.sh" -m -O "$src" "$src/.config" "$here/android.config"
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
cp "$src/arch/arm/boot/dts/apple/s5l8950x-n41.dtb" "$out/n41.dtb"
