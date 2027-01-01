#!/bin/bash
# Build Pectin's kernel image for the Linux-built PectinMetal, using kernel/build.py and tests/runtime.py unchanged.
set -euo pipefail
source "$(dirname "$0")/env.sh"
bundle=$work/cross/output/Library/GPUBundles/PectinMetal.bundle
for need in "$bundle" $work/inputs/apple/{vma2,mac}_raw.img $work/firmware/armstub8-2712.bin; do
    [[ -e $need ]] || { echo "Missing $need. See README.md." >&2; exit 1; }
done
./setup.sh
python3 -B fetch_kernel.py

bin=$work/kernel/bin
rm -rf -- "$bin"
mkdir -p "$bin"
adapter() { printf '#!/bin/bash\nexec %s "$@"\n' "$2" >"$bin/$1"; chmod 700 "$bin/$1"; }
for tool in gcc ld nm objcopy; do
    adapter "aarch64-elf-$tool" "$work/toolchain/gcc/bin/aarch64-none-elf-$tool"
done
adapter ld.lld "${LLD:-/usr/lib/llvm-20/bin/ld.lld}"
adapter codesign "python3 -B $root/tools/linux/linux_codesign.py"
adapter xcrun ''

# kernel/build.py reads the startup firmware from here.
stub=$root/build/tf-a/build/rpi5/release
mkdir -p "$stub"
cp $work/firmware/armstub8-2712.bin "$stub/bl31.bin"

runtime=$work/runtime
rm -rf -- "$runtime"
mkdir -p "$runtime/Library/GPUBundles"
cp -r "$bundle" "$runtime/Library/GPUBundles/"
export PATH="$bin:$PATH" PYTHONDONTWRITEBYTECODE=1 PECTIN_SETUP=1
export PECTIN_INPUTS=$work/inputs PECTIN_OUTPUT=$runtime
log=$work/kernel/build.log
echo "Building the kernel (log $log)"
{ python3 -B $root/kernel/build.py && python3 -B $root/tests/runtime.py; } >"$log" 2>&1 ||
    { tail -n 40 "$log" >&2; exit 1; }
tail -n 2 "$log"
sha256sum "$runtime/BOOT/kernel_2712.img"
python3 -B certify_runtime.py
