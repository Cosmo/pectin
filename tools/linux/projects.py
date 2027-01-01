"""Load Pectin's preparation tools and the pinned Project Malum checkout in place."""

import os
import sys
from pathlib import Path

PECTIN = Path(__file__).resolve().parents[2]
WORK = PECTIN / "build/linux"
sys.path[:0] = [
    str(PECTIN / "tools/prepare"),
    str(PECTIN / "kernel"),
    str(WORK / "malum/boards/raspberry-pi-5"),
]
import malum_paths  # noqa: F401

# Malum has modules with the same names, and its folders are in front now.
sys.path.insert(0, str(PECTIN / "platform/device-tree"))

if (WORK / "liblzfse.so.1.0").is_file():
    os.environ.setdefault("MALUM_LZFSE_SO", str(WORK / "liblzfse.so.1.0"))
