#!/bin/bash
# Build the runtime on x86-64 Linux: startup firmware, PectinMetal and the matching kernel image.
set -euo pipefail
source "$(dirname "$0")/env.sh"
./setup.sh
./build_firmware.sh
python3 -B fetch_boot.py
./build_metal.sh
./build_kernel.sh
