#!/bin/bash
# Build the user-space macOS plug-in entirely on an x86-64 Linux host.
set -euo pipefail
source "$(dirname "$0")/env.sh"
./setup.sh
x="$work/cross"
mkdir -p "$x"
stage() {
    local log="$x/$1.log"
    shift
    echo "Running $* (log $log)"
    "$@" >"$log" 2>&1 || { tail -n 40 "$log" >&2; exit 1; }
}
stage shaders ./build_shaders.sh
stage fetch python3 -B fetch_metal.py
stage mesa ./darwin_mesa.sh
stage compile ./compile_metal.sh
clang++ -std=c++20 -isystem "$(llvm-config --includedir)" -Icross-include -I"$x/host" \
    -Wall -Wextra -Werror $root/tests/metal/test_slice.cpp -o "$x/test-slice" $(llvm-config --ldflags --libs support)
"$x/test-slice"
stage link python3 -B link_metal.py
python3 -B package_metal.py
# For checking the signature with codesign on a Mac.
tar -C "$x/output/Library/GPUBundles" -czf "$work/PectinMetal.tar.gz" PectinMetal.bundle
