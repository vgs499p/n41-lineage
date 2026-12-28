#!/usr/bin/env bash
# mesa/build.sh OUT: Orchard's Mesa (gallium sgx) for 32-bit Android 12L -> OUT/vendor/lib
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); . "$here/../versions.env"
out=$(mkdir -p "${1:?usage: build.sh OUT}" && cd "$1" && pwd); src=$out/mesa; cd "$out"

[[ -d android-ndk-$NDK_VERSION ]] || {
  curl -fsSLO "https://dl.google.com/android/repository/android-ndk-$NDK_VERSION-linux.zip"
  unzip -q "android-ndk-$NDK_VERSION-linux.zip"; rm "android-ndk-$NDK_VERSION-linux.zip"; }
if [[ ! -d $src/.git ]]; then
  git init -q "$src"
  git -C "$src" fetch -q --depth=1 "$MESA_REPO" "$MESA_COMMIT"
  git -C "$src" checkout -q FETCH_HEAD
  git -C "$src" apply --index "$here"/patches/*.patch
fi

bin=$out/android-ndk-$NDK_VERSION/toolchains/llvm/prebuilt/linux-x86_64/bin
cat > cross.ini <<X
[binaries]
ar = '$bin/llvm-ar'
c = ['$bin/armv7a-linux-androideabi32-clang']
cpp = ['$bin/armv7a-linux-androideabi32-clang++']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$bin/llvm-strip'
pkg-config = '/bin/false'
[built-in options]
c_args = ['-mcpu=cortex-a15', '-mfpu=neon-vfpv4']
cpp_args = ['-mcpu=cortex-a15', '-mfpu=neon-vfpv4']
cpp_link_args = ['-static-libstdc++']
[host_machine]
system = 'android'
cpu_family = 'arm'
cpu = 'armv7'
endian = 'little'
X

[[ -f build/build.ninja ]] || meson setup build "$src" --cross-file cross.ini \
  -Dprefix=/vendor -Dlibdir=lib -Dbuildtype=release -Dstrip=true \
  -Dplatforms=android -Dplatform-sdk-version=32 -Dandroid-stub=true -Dandroid-libbacktrace=disabled \
  -Dgallium-drivers=sgx -Dvulkan-drivers= -Dllvm=disabled \
  -Degl=enabled -Dgles1=enabled -Dgles2=enabled -Dopengl=false -Dglx=disabled -Dgbm=disabled \
  -Degl-lib-suffix=_mesa -Dgles-lib-suffix=_mesa \
  -Dexpat=disabled -Dxmlconfig=disabled -Dzstd=disabled -Dlibunwind=disabled -Dbuild-tests=false \
  -Dallow-fallback-for=libdrm -Dlibdrm:default_library=static
meson compile -C build
rm -rf install; DESTDIR=$out/install meson install -C build --no-rebuild >/dev/null

# Android's EGL loader takes the three API libraries from lib/egl.
rm -rf vendor; mkdir -p vendor/lib/egl
find install -name 'lib*_mesa.so' -exec cp -L {} vendor/lib/egl/ \;
find install -name 'libgallium*.so' -exec cp -L {} vendor/lib/ \;
for f in egl/libEGL_mesa.so egl/libGLESv1_CM_mesa.so egl/libGLESv2_mesa.so; do
  [[ -f vendor/lib/$f ]] || { echo "missing $f"; find install -name '*.so*'; exit 1; }
done
# Name every library they want from the system, to compare with what vendor code may use.
for f in $(find vendor -name '*.so'); do echo "$f:"; "$bin/llvm-readelf" -d "$f" | grep -E 'NEEDED|SONAME'; done
