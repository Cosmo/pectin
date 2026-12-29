#!/bin/bash
# Linux build of Pectin's TF-A timebase and Pi firmware files.
set -euo pipefail
source "$(dirname "$0")/env.sh"
mkdir -p $work/firmware/overlays
python3 -B - <<'PY'
from projects import WORK
from fetch_system import media
import sources
targets = {**media.DTBS,
    "overlays/bcm2712d0.dtbo": "b73210c9256ff4b4963365f9acc49c0f7449f17eeddf21355e23dd011da899ec",
    "overlays/dwc2.dtbo": "3e6f8e33e5749bcb2a5c7808b48123e65e88fc465d64ec16b74d50ffe5037e34"}
for name, digest in targets.items():
    sources.fetch(WORK/'firmware'/name, sources.TREES + name, digest)
sources.fetch(WORK/'tf-a.tar.gz',
    'https://codeload.github.com/ARM-software/arm-trusted-firmware/tar.gz/87cc230066271910096e025cf07376dba6c361d8',
    '70d19ea79f677ea87b432b8954a3bbff8316776da927487eacde5e559e009008')
PY
dir=$(mktemp -d "$work/tfa.XXXXXXXX")
trap 'rm -rf -- "$dir"' EXIT
tar -xf $work/tf-a.tar.gz --strip-components=1 -C "$dir"
patch -s -d "$dir" -p1 --fuzz=0 < $root/third_party/tf-a/timebase.patch
make -C "$dir" -j4 PLAT=rpi5 BUILD_STRING=v2.16.0-dirty CC=clang LD=ld.lld-20 AR=llvm-ar OC=llvm-objcopy OD=llvm-objdump
cp "$dir/build/rpi5/release/bl31.bin" $work/firmware/armstub8-2712.bin
cp $root/config/config.txt $work/firmware/
