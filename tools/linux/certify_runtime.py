"""Write Pectin's format 5 receipt for a runtime that passed tests/runtime.py on this Linux host.

prepare.verify() needs Apple's codesign. The receipt therefore proves only that the files are the
ones built here, not that macOS accepts the plug-in's signature.
"""

import json

from projects import WORK

# isort: split
import prepare


def main():
    runtime = WORK / "runtime"
    prepare.verify_boot_files(runtime / "BOOT")
    prepare.verify_notices(runtime / "Library/GPUBundles/PectinMetal.bundle")
    raw = json.dumps(prepare.receipt(runtime, "26B131"), indent=2).encode()
    (runtime / "installer.json").write_bytes(raw)
    print(f"Runtime ready: {runtime}")


if __name__ == "__main__":
    main()
