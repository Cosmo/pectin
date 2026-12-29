#!/bin/bash
# Linux host, Darwin arm64. Keep target objects separate from native Mesa.
set -euo pipefail
source "$(dirname "$0")/env.sh"
x="$work/cross"
ROOT="$root/graphics"
SDK="$x/MacOSX15.5.sdk"
OUT="$x"
ARCH=arm64
deps="$root/third_party/mesa"
revision=$(cat "$deps"/patches/{render,register-pressure,byte-dot,snorm8,rgb9e5,unread-attributes}.patch | sha256sum | cut -d' ' -f1)
m="$work/mesa-$revision/src"
b="$x/mesa-build"
mkdir -p "$x/obj" "$x/host/mach-o"
cp "$SDK/usr/include/mach-o/fixup-chains.h" "$x/host/mach-o/"
clang++ -std=c++20 -isystem "$(llvm-config --includedir)" -Icross-include -I"$x/host" \
    -Wall -Wextra -Werror "$ROOT/metal/packaging/slice.cpp" -o "$x/prepare-slice" $(llvm-config --ldflags --libs support)
cat > "$OUT/mesa.flags" <<EOF
-I$deps/compat/include -I$m/include -I$m/src -I$m/src/broadcom -I$m/src/broadcom/cle
-I$m/src/compiler/nir -I$m/src/gallium/include -I$m/src/mesa
-I$b/src -I$b/src/broadcom -I$b/src/broadcom/cle -I$b/src/compiler -I$b/src/compiler/nir
EOF
source "$ROOT/flags.sh"
target=(--target=arm64-apple-macos15.0)
for name in mfv3d_device mfv3d_offline mfv3d_shader mfv3d_job mfv3d_iokit mfws stream \
        air2nir air_math air_bc air_stitch air_reflect mfcs mfcs_zstd_stubs; do
    case "$name" in
      mfws|stream) dir=compositor ;;
      mfv3d_*) dir=v3d ;;
      *) dir=compiler ;;
    esac
    echo "$name"
    clang "${target[@]}" $CFLAGS -I"$x/llvm/include" -c "$ROOT/$dir/$name.c" -o "$x/obj/$name.o"
done
clang++ "${target[@]}" -mcpu=cortex-a76 -isysroot "$SDK" -O2 -std=c++17 -fno-rtti -fno-exceptions \
    -DNDEBUG -I"$x/llvm/include" -c "$ROOT/compiler/air2nir_passes.cpp" -o "$x/obj/air2nir_passes.o"
