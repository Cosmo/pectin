"""Cross-build a kernel update on the build host from the verified 26B131 inputs."""
import json
import shutil
import subprocess
import sys

from kernel.translation.toolchain import gnu
from kernel.verify import verify_kernel
from tools.installer.core import update


def check_tools():
    if sys.platform != "linux":
        raise ValueError("Run build-update in Linux or WSL2")
    tools = ["clang", "clang++", "llvm-nm", "llvm-objcopy", "ld.lld",
             *(gnu(name) for name in ("gcc", "ld", "nm", "objcopy"))]
    missing = [tool for tool in tools if not shutil.which(tool)]
    if missing:
        raise ValueError("Missing build tools: " + ", ".join(missing))
    if subprocess.check_output([gnu("gcc"), "-dumpmachine"], text=True).strip() != "aarch64-linux-gnu":
        raise ValueError("Expected an AArch64 Linux cross compiler")
    for tool in ("clang++", "ld.lld", gnu("gcc")):
        print(subprocess.check_output([tool, "--version"], text=True).splitlines()[0], flush=True)


def compile_kernel(inputs, runtime):
    sys.path.insert(0, str(update.PROJECT / "kernel"))
    from tools.installer.native import kernel_host
    profile = json.loads((update.PROJECT / "tools/prepare/26B131.json").read_text())
    return kernel_host.compile_runtime(profile, inputs, runtime)


def packed_once(image, path):
    """Compare the translated kernel in bounded chunks, without a second 80 MiB copy."""
    with path.open("rb") as file:
        # CPython's bytes search can look past a page-aligned mmap on Windows.
        # Search for owned bytes, then compare each candidate through EOF.
        header = file.read(64 << 10)
        if not header:
            return False
        seen = False
        start = 0
        while (position := image.find(header, start)) >= 0:
            start = position + 1
            offset = position + len(header)
            file.seek(len(header))
            while chunk := file.read(1 << 20):
                if not image.startswith(chunk, offset):
                    break
                offset += len(chunk)
            else:
                if seen:
                    return False
                seen = True
        return seen


def check_image(files, runtime, inputs):
    image = files[update.KERNEL]
    verify_kernel(image, files[update.DRIVER], runtime, inputs)
    for name in ("vma2_arm64_e.img", "vma2_el2_pi5.bin"):
        if not packed_once(image, runtime / "work" / name):
            raise ValueError(f"Cannot identify the newly built {name} in the boot image")
