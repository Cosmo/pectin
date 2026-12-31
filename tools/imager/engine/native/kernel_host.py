"""Run the stock driver generator and boot packer with native host tools."""
import hashlib
import os
import subprocess
import sys

from tools.installer.core.payload import PROJECT as ROOT
from tools.installer.native.launchers import host_tools

KERNEL = ROOT / "kernel"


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
        if hasattr(build, "usb_serial"):
            mac = (apple / "mac_raw.img").read_bytes()
            if hashlib.sha256(mac).hexdigest() != build.usb_serial.MAC_SHA256:
                raise ValueError("Unexpected 26B131 Mac17,7 kernelcache")
            linked = build.prepare_kernel(source, mac, translated, shim)
            del mac
        else:
            # Earlier 26B131 trees only take the virtual Mac kernelcache.
            linked = build.prepare_kernel(source, translated, shim)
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
