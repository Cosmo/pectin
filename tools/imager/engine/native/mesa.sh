#!/bin/bash
# Compile only the Mesa libraries needed by the VideoCore VII driver, for arm64 or x86_64.
set -euo pipefail
ARCH="${1:-arm64}"
PROJECT="$PWD"
ROOT="$PROJECT/build/graphics"
INPUTS="${PECTIN_INPUTS:-$PROJECT/inputs}"
DEPS="$PROJECT/third_party/mesa"
ARCHIVE="$INPUTS/mesa-26.3.2.tar.xz"
MESA="$ROOT/mesa"
OUT="$ROOT/out"
[[ "$ARCH" == arm64 ]] || OUT="$ROOT/$ARCH"
mkdir -p "$ROOT"
hash=$(shasum -a 256 "$ARCHIVE" | cut -d' ' -f1)
test "$hash" = a517285df253e605b5f5cb3ed600c2b2d44540e32ce46aa118d244bec89b103d || { echo "Unexpected Mesa 26.3.2 archive" >&2; exit 1; }
patches=("$DEPS"/patches/{render,register-pressure,byte-dot,snorm8,rgb9e5,unread-attributes}.patch)
revision=$(cat "${patches[@]}" | shasum -a 256 | cut -d' ' -f1)
if [[ ! -f "$MESA/.revision" || "$(cat "$MESA/.revision")" != "$revision" ]]; then
    tmp=$(mktemp -d "$ROOT/.mesa.XXXXXX")
    trap 'rm -rf "$tmp"' EXIT
    tar -xf "$ARCHIVE" -C "$tmp" --strip-components 1
    for patch in "${patches[@]}"; do
        (cd "$tmp" && git apply --whitespace=nowarn -p1 < "$patch")
    done
    echo "$revision" > "$tmp/.revision"
    rm -rf "$MESA" "$ROOT"/*/mesa-build
    mv "$tmp" "$MESA"
    trap - EXIT
fi
BUILD="$OUT/mesa-build"
OUTLIB="$OUT/lib"
if [[ $(uname) == Linux ]]; then
    SDK=${SDKROOT:?Provide the macOS SDK}
    CC=$(command -v clang)
    CXX=$(command -v clang++)
    AR=$(command -v llvm-ar)
    unset SDKROOT
else
    SDK="$(xcrun --sdk macosx --show-sdk-path)"
    CC="$(xcrun -f clang)"
    CXX="$(xcrun -f clang++)"
    AR="$(xcrun -f ar)"
    export SDKROOT="$SDK"
fi

# Mesa's code generators need mako (+ packaging/yaml). They are vendored, not installed.
export PYTHONPATH="$INPUTS/pydeps${PYTHONPATH:+:$PYTHONPATH}"

mkdir -p "$OUTLIB"
if [[ $ARCH == host ]]; then
    # The shader generator runs on Linux. Use the host's real DRM headers
    # and only search our compatibility directory for the packed-dot header.
    export CC CXX
    export CFLAGS="-idirafter $DEPS/compat/include"
    export CXXFLAGS="$CFLAGS"
    mkdir -p "$OUT/bin"
    machine=()
else
NATIVE="$OUT/macos-$ARCH.native"
target="'-arch', '$ARCH'"
link_opts=""
family="$ARCH"
if [[ $(uname) == Linux ]]; then
    target="'--target=arm64-apple-macos15.0'"
    link_opts="'-fuse-ld=lld', "
    family=aarch64
    export CC_FOR_BUILD=clang CXX_FOR_BUILD=clang++
fi
machine=(--native-file "$NATIVE")
cat > "$NATIVE" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
objc = '$CC'
ar = '$AR'
pkg-config = '/usr/bin/false'
[built-in options]
c_args = [$target, '-mmacosx-version-min=15.0', '-isysroot', '$SDK', '-I$DEPS/compat/include']
cpp_args = [$target, '-mmacosx-version-min=15.0', '-isysroot', '$SDK', '-I$DEPS/compat/include']
c_link_args = [${link_opts}$target, '-mmacosx-version-min=15.0', '-isysroot', '$SDK']
cpp_link_args = [${link_opts}$target, '-mmacosx-version-min=15.0', '-isysroot', '$SDK']
objc_args = [$target, '-mmacosx-version-min=15.0', '-isysroot', '$SDK']
objc_link_args = [${link_opts}$target, '-mmacosx-version-min=15.0', '-isysroot', '$SDK']
EOF
if [[ $(uname) == Linux || "$ARCH" != "$(uname -m)" ]]; then
    if [[ "$ARCH" == arm64 ]]; then family=aarch64; fi
    { cat "$NATIVE"; printf '%s\n' '[host_machine]' "system = 'darwin'" "cpu_family = '$family'" "cpu = '$ARCH'" "endian = 'little'"; } > "$OUT/cross"
    machine=(--cross-file "$OUT/cross")
fi
fi

if [ ! -f "$BUILD/build.ninja" ]; then
  rm -rf "$BUILD"
  meson setup "$BUILD" "$MESA" "${machine[@]}" --wrap-mode=nodownload \
    $(cat "$DEPS/options.txt")
fi

# Only the pieces we need; the v3dv Vulkan driver itself is not built (it needs libdrm).
TARGETS=($(cat "$DEPS/targets.txt"))
# macOS ships Bash 3.2, where an empty array trips set -u.
jobs=-j6
if [[ $(uname) == Darwin ]]; then jobs="-j$(sysctl -n hw.activecpu)"; fi
ninja "$jobs" -C "$BUILD" "${TARGETS[@]}"

# Include flags for consumers.
cat > "$OUT/mesa.flags" <<EOF
-I$DEPS/compat/include -I$MESA/include -I$MESA/src -I$MESA/src/broadcom -I$MESA/src/broadcom/cle
-I$MESA/src/compiler/nir -I$MESA/src/gallium/include -I$MESA/src/mesa
-I$BUILD/src -I$BUILD/src/broadcom -I$BUILD/src/broadcom/cle -I$BUILD/src/compiler -I$BUILD/src/compiler/nir
EOF
if [[ $ARCH == host ]]; then
    # Meson produces thin archives here. Link them in place.
    printf '%s ' -Wl,--start-group "${TARGETS[@]/#/$BUILD/}" -Wl,--end-group -lexpat -lz -pthread > "$OUT/mesa.libs"
    echo >> "$OUT/mesa.libs"
    exit
fi

# One fat archive is easier to link into the bundle and the tests.
COMBINED="$OUTLIB/libpectin_mesa.a"
rm -f "$COMBINED"
TMP="$(mktemp -d "$OUT/.ar.XXXXXX")"
i=0
for t in "${TARGETS[@]}"; do
  [ "$t" = "src/broadcom/libbroadcom_v3d.a" ] && continue   # link_whole duplicate of the parts
  i=$((i+1)); d="$TMP/$i"; mkdir -p "$d"
  (cd "$d" && "$AR" x "$BUILD/$t")
  for o in "$d"/*.o; do mv "$o" "$d/${i}_$(basename "$o")"; done
done
# libbroadcom_v3d's own objects (clif_dump, device_info, debug, util)
i=$((i+1)); d="$TMP/$i"; mkdir -p "$d"
(cd "$d" && "$AR" x "$BUILD/src/broadcom/libbroadcom_v3d.a")
for o in "$d"/*.o; do
  case "$(basename "$o")" in
    clif_clif_dump.c.o|common_v3d_device_info.c.o|common_v3d_debug.c.o|common_v3d_util.c.o) mv "$o" "$d/${i}_$(basename "$o")";;
    *) rm -f "$o";;
  esac
done
find "$TMP" -name '*.o' -print0 | xargs -0 "$AR" rcs "$COMBINED"
rm -rf "$TMP"

echo "-lexpat -lz -lc++" > "$OUT/mesa.libs"
echo "OK: $COMBINED ($(du -h "$COMBINED" | cut -f1))"
