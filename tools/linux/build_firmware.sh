#!/bin/bash
# Linux build of Pectin's TF-A startup code and Pi firmware files.
set -euo pipefail
source "$(dirname "$0")/env.sh"
mkdir -p $work/firmware/overlays
python3 -B - <<'PY'
from projects import WORK
from fetch_kernel import fetch_gcc
from fetch_system import media
import sources
fetch_gcc()
targets = {**media.DTBS, **sources.DEVICE_TREES}
for name, digest in targets.items():
    sources.fetch(WORK/'firmware'/name, sources.TREES + name, digest)
sources.fetch(WORK/'tf-a.tar.gz',
    'https://codeload.github.com/ARM-software/arm-trusted-firmware/tar.gz/87cc230066271910096e025cf07376dba6c361d8',
    '70d19ea79f677ea87b432b8954a3bbff8316776da927487eacde5e559e009008')
PY
dir=$(mktemp -d "$work/tfa.XXXXXXXX")
trap 'rm -rf -- "$dir"' EXIT
tar -xf $work/tf-a.tar.gz --strip-components=1 -C "$dir"
pectin_patches tf-a
for patch in "${patches[@]}"; do
    patch -s -d "$dir" -p1 --fuzz=0 < "$patch"
done
make -C "$dir" -j4 PLAT=rpi5 CROSS_COMPILE="$work/toolchain/gcc/bin/aarch64-none-elf-" BUILD_STRING=v2.16.0-dirty
cp "$dir/build/rpi5/release/bl31.bin" $work/firmware/armstub8-2712.bin
cp $root/config/config.txt $work/firmware/
