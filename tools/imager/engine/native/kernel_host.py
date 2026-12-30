"""Run the stock driver generator and boot packer with native host tools."""
from collections import Counter
import hashlib
import os
from pathlib import Path
import subprocess
import sys

from interfaces.bindings import PROFILE as DRIVER_ABI, load_symbols
from fileset import check_translation, map_instructions
from image import output_file
from translation import compatibility_26b131, el1
from tools.installer.core.update import PROJECT as ROOT
from tools.installer.native.launchers import host_tools

KERNEL = ROOT / "kernel"


def prepare_kernel(source, reference, platform, apple):
    """Produce the two inputs needed by the interface generator from one work copy."""
    image = bytearray(source)
    tool = reference.parent / ("a76-host.exe" if sys.platform == "win32" else "a76-host")
    host = ["clang"]
    flags = [*host, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror"]
    unit = KERNEL / "translation/host.c"
    if sys.platform == "win32":
        obj = tool.with_suffix(".o")
        subprocess.run([*flags, "-Dmain=run_pectin_converter", "-c", unit, "-o", obj], check=True)
        subprocess.run([*flags, unit.with_name("stdio_main.c"), obj, "-o", tool], check=True)
    else:
        subprocess.run([*flags, unit, "-o", tool], check=True)
    map_instructions(image, lambda span: subprocess.check_output([tool], input=span))
    applied = Counter()
    compatibility_26b131.apply_version_rules(image, applied)
    print(f"26B131 compatibility adjustments: {sum(applied.values())}")
    check_translation(source, image)
    if hashlib.sha256(image).hexdigest() != DRIVER_ABI["translated_sha256"]:
        raise ValueError("Unexpected translation result for 26B131")
    symbols, _ = load_symbols(apple / "vma2_raw.img")
    sites = el1.interrupt_sites(symbols)
    el1.check_fresh(image, sites)
    linked = el1.link(reference.parent, sites)
    with output_file(reference) as before, output_file(platform) as after:
        before.write(image)
        linked.bind(image)
        after.write(image)
    return linked


def compile_runtime(profile, inputs, runtime):
    apple = inputs / "apple"
    work = runtime / "work"
    work.mkdir()
    (runtime / "BOOT").mkdir()
    os.environ.update(PECTIN_INPUTS=str(inputs), PECTIN_OUTPUT=str(runtime),
                      PECTIN_DOWNLOADS_DIR=str(apple), PECTIN_WORK_DIR=str(work),
                      PECTIN_PROBES_DIR=str(ROOT / "platform/device-tree"),
                      PECTIN_WIFI_NATIVE_RUNTIME="1", PECTIN_SETUP="1", PECTIN_EL2_DIAGNOSTICS="0")
    from kernel import build

    if "pectin_pi5=1" not in profile["arguments"].split():
        raise ValueError("Expected Pi 5 board discovery")
    source = (apple / "vma2_raw.img").read_bytes()
    if hashlib.sha256(source).hexdigest() != "b9dd1cdf46a499b43fbd2a304ee0da2a2311bfbde5f7bc7bd1cf1e3b9c4b8142":
        raise ValueError("Unexpected 26B131 kernelcache")
    translated, shim, drivers = (work / name for name in
        ("vma2_arm64.img", "vma2_arm64_e_shim.img", "vma2_arm64_e_kext.img"))
    caches = [apple / (name + ".trustcache") for name in build.CACHES]
    with host_tools(work, KERNEL):
        if sys.platform == "darwin":
            linked = build.prepare_kernel(source, translated, shim)
        else:
            linked = prepare_kernel(source, translated, shim, apple)
        del source
        # pack.py consumes objects/apple_usb_frame. Run in that directory so
        # the linker sees relative INCLUDE names without Windows separators.
        objects = work / "objects"
        objects.mkdir()
        subprocess.run([sys.executable, "-IB", KERNEL / "interfaces/build.py",
                        "--kc-ref", translated, "--kc-in", shim, "--kc-out", drivers,
                        "--build-dir", "."], cwd=objects, check=True)
        build.patch.finish(drivers, work / "vma2_arm64_e.img", linked)
        build.run("pack.py", "--extra-args", profile["arguments"], "--sip-config", profile["configuration"],
                  "--mem-gb", "3", "--product-name", "Raspberry Pi 5", "--soc-name", "Broadcom BCM2712",
                  "--pi5-identity", "--wifi-firmware-dir", inputs / "firmware",
                  "--splash", ROOT / "platform/bcm2712/pectin.rle",
                  "--trustcaches", ",".join(map(str, caches)), "--extra-bins", build.BUNDLE / "Contents/MacOS/PectinMetal",
                  "--extra-cdhashes", "", "--out", build.BOOT / "kernel_2712.img")
    return caches
