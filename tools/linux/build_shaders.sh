#!/bin/bash
# Host-side fixed shader compiler. The linked plug-in still needs a Darwin SDK.
set -euo pipefail
source "$(dirname "$0")/env.sh"
python3 -B - <<'PY'
from projects import WORK
import sources
sources.fetch(WORK/'mesa-26.3.2.tar.xz', 'https://archive.mesa3d.org/mesa-26.3.2.tar.xz',
              'a517285df253e605b5f5cb3ed600c2b2d44540e32ce46aa118d244bec89b103d')
PY
patches=("$root"/third_party/mesa/patches/{render,register-pressure,byte-dot,snorm8,rgb9e5,unread-attributes}.patch)
revision=$(cat "${patches[@]}" | sha256sum | cut -d' ' -f1)
base="$work/mesa-$revision"
mkdir -p "$base"
if [[ ! -d "$base/src" ]]; then
    tmp=$(mktemp -d "$base/src.XXXXXX")
    trap 'rm -rf -- "$tmp"' EXIT
    tar -xf $work/mesa-26.3.2.tar.xz -C "$tmp" --strip-components=1
    for p in "${patches[@]}"; do (cd "$tmp" && git apply --whitespace=nowarn -p1 < "$p"); done
    mv "$tmp" "$base/src"
    trap - EXIT
fi
build="$base/build"
if [[ ! -f "$build/build.ninja" ]]; then
    CC=clang CXX=clang++ meson setup "$build" "$base/src" --wrap-mode=nodownload \
        -Dbuildtype=release -Db_ndebug=true -Dvulkan-drivers=broadcom -Dgallium-drivers= \
        -Dllvm=disabled -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
        -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dvulkan-layers= -Dtools= \
        -Dzstd=disabled -Dexpat=enabled -Dxmlconfig=disabled -Dlibunwind=disabled \
        -Dlmsensors=disabled -Dvalgrind=disabled -Dbuild-tests=false -Dvideo-codecs= -Dperfetto=false
fi
libs=(src/broadcom/libbroadcom_v3d.a src/compiler/nir/libnir.a src/compiler/libcompiler.a
      src/compiler/spirv/libvtn.a src/util/libmesa_util.a src/util/blake3/libblake3.a
      src/c11/impl/libmesa_util_c11.a)
cp $root/third_party/mesa/compat/include/pectin_packed_dot.h "$base/src/src/broadcom/compiler/"
ninja -C "$build" -j8 "${libs[@]}"
shaders="$root/graphics/metal/shaders"
out="$work"
(
  cd "$build"
  python3 - "$shaders" "$out" "${libs[@]}" <<'PY'
import json, shlex, subprocess, sys
from pathlib import Path
src, out = map(Path, sys.argv[1:3])
db = json.loads(Path('compile_commands.json').read_text())
cmd = next(i['command'] for i in db if i['file'].endswith('/nir_to_vir.c'))
flags = [f for f in shlex.split(cmd) if f.startswith(('-D','-I','-U'))]
subprocess.run(['clang++','-std=c++20','-O2','-Wno-c++11-narrowing','-Wno-c99-designator',
                *flags,'-I'+str(src.parents[1]/'v3d'),'-DV3D_VERSION=71',src/'compile.cpp','-o',out/'compile-fixed',
                '-Wl,--start-group',*sys.argv[3:],'-Wl,--end-group','-lexpat','-lz','-pthread','-ldl'],check=True)
PY
)
python3 -B "$shaders/link.py" "$out/compile-fixed" "$out/pectin_programs.h"
