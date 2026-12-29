#!/bin/bash
set -euo pipefail
source "$(dirname "$0")/env.sh"
x="$work/cross"
sdk="$x/MacOSX15.5.sdk"
mkdir -p "$x/bin"
# lld selects its object format by argv[0]. A symlink named ld would select ELF.
printf '%s\n' '#!/bin/sh' 'exec ld64.lld-20 "$@"' > "$x/bin/ld.tmp"
chmod +x "$x/bin/ld.tmp"
mv -f "$x/bin/ld.tmp" "$x/bin/ld"
deps="$root/third_party/mesa"
revision=$(cat "$deps"/patches/{render,register-pressure,byte-dot,snorm8,rgb9e5,unread-attributes}.patch | sha256sum | cut -d' ' -f1)
src="$work/mesa-$revision/src"
b="$x/mesa-build"
cat > "$x/darwin.ini" <<EOF
[binaries]
c = ['clang', '--target=arm64-apple-macos15.0', '-isysroot', '$sdk', '-B$x/bin', '-mlinker-version=711']
cpp = ['clang++', '--target=arm64-apple-macos15.0', '-isysroot', '$sdk', '-B$x/bin', '-mlinker-version=711']
objc = ['clang', '--target=arm64-apple-macos15.0', '-isysroot', '$sdk', '-B$x/bin', '-mlinker-version=711']
ar = 'llvm-ar'
strip = 'llvm-strip'
pkg-config = '/usr/bin/false'
[host_machine]
system = 'darwin'
cpu_family = 'aarch64'
cpu = 'cortex-a76'
endian = 'little'
[built-in options]
c_args = ['-I$deps/compat/include']
cpp_args = ['-I$deps/compat/include']
EOF
if [[ ! -e "$b/build.ninja" ]]; then
    meson setup "$b" "$src" --cross-file "$x/darwin.ini" --wrap-mode=nodownload \
      -Dbuildtype=debugoptimized -Db_ndebug=true -Dvulkan-drivers=broadcom -Dgallium-drivers= \
      -Dllvm=disabled -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
      -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dvulkan-layers= -Dtools= \
      -Dzstd=disabled -Dexpat=enabled -Dxmlconfig=disabled -Dlibunwind=disabled \
      -Dlmsensors=disabled -Dvalgrind=disabled -Dbuild-tests=false -Dvideo-codecs= -Dperfetto=false
fi
libs=(src/broadcom/libbroadcom_v3d.a src/broadcom/libv3d_neon.a src/compiler/nir/libnir.a src/compiler/libcompiler.a
      src/compiler/spirv/libvtn.a src/util/libmesa_util.a src/util/blake3/libblake3.a
      src/c11/impl/libmesa_util_c11.a)
ninja -C "$b" -j8 "${libs[@]}"
printf "%s\n" "${libs[@]/#/$b/}" > "$x/mesa.libs"
