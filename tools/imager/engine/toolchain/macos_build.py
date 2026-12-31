"""Compile Pi 5 payloads with native Mac host tools and Apple's signing utilities."""
from contextlib import contextmanager
import os
import platform
import shutil
import subprocess
import sys

from tools.imager_prepare import sources
from tools.installer.core import payload
from tools.installer.core.components import require
from tools.installer.toolchain import macos_tools, metal_build


def mesa_targets(host):
    # Intel needs the host libraries for the shader compiler before targeting ARM.
    require(host in ("x86_64", "arm64"), "Unknown Mac build architecture")
    return ("x86_64", "arm64") if host == "x86_64" else ("arm64",)


def build_metal(cache, work, runtime):
    sources.graphics(cache)
    inputs = work / "inputs"
    for name in ("mesa-26.3.2.tar.xz", "webkit"):
        (inputs / name).symlink_to(cache / name)

    if platform.machine() == "arm64":
        # The worker already has Pectin's native compiler names, SDK and
        # Python build environment. Let the checkout own the whole target.
        subprocess.run(["/usr/bin/make", "graphics", f"PECTIN_INPUTS={inputs}",
                        f"PECTIN_OUTPUT={runtime}"], cwd=payload.PROJECT, check=True)
        metal_build.verify_darwin_link(runtime / payload.DRIVER)
        return

    source = work / "source"
    metal_build.stage_sources(source)
    # Only headers and ARM archives are needed from the pinned target LLVM.
    # Never execute ARM tools on an Intel Mac or link Intel libraries on the Pi.
    subprocess.run(["/usr/bin/tar", "-xzf", metal_build.llvm_bottle(cache), "llvm/23.1.7/include/*",
                    "llvm/23.1.7/lib/libLLVM*.a", "llvm/23.1.7/lib/clang/23/lib/darwin/libclang_rt.osx.a"],
                   cwd=work, check=True)
    sdk = subprocess.check_output(["/usr/bin/xcrun", "--sdk", "macosx", "--show-sdk-path"], text=True).strip()
    env = dict(os.environ, PECTIN_INPUTS=str(inputs), PECTIN_OUTPUT=str(runtime),
               PECTIN_CLANG=shutil.which("clang"), PECTIN_LD64_LLD=shutil.which("ld64.lld"),
               PECTIN_DARWIN_LLVM=str(work / "llvm/23.1.7"), SDKROOT=sdk, PECTIN_GRAPHICS_DIAGNOSTICS="0")
    for arch in mesa_targets(platform.machine()):
        subprocess.run(["/bin/bash", "imager-native/mesa.sh", arch], cwd=source, env=env, check=True)
    subprocess.run(["/bin/bash", "imager-native/graphics.sh"], cwd=source, env=env, check=True)
    # The native macOS build signs the finished bundle and checks both slices with codesign.
    subprocess.run([sys.executable, "-B", "imager-native/metal.py"], cwd=source, env=env, check=True)
    metal_build.verify_darwin_link(runtime / payload.DRIVER)


@contextmanager
def host(tools):
    macos_tools.check_host()
    require((tools / "pectin.sha256").read_text() == macos_tools.fingerprint(),
            "Changed macOS toolchain lock. Prepare a fresh toolchain.")
    with macos_tools.environment(tools):
        macos_tools.verify(tools)
        yield macos_tools.PREFIX, None, build_metal
