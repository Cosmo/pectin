"""GNU AArch64 tools for freestanding platform code."""
import sys

PREFIX = {"linux": "aarch64-linux-gnu-", "win32": "aarch64-none-elf-"}.get(sys.platform, "aarch64-elf-")


def gnu(tool):
    return PREFIX + tool


# Distribution GCC defaults (PIE, stack checks and GNU build ID) are not
# appropriate for raw images with a fixed entry point and no C runtime.
FIRMWARE_FLAGS = (["-static", "-no-pie", "-fno-pie", "-fno-stack-protector",
                   "-Wl,--build-id=none"] if sys.platform == "linux" else [])
