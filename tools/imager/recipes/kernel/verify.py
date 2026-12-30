"""Check the assembled boot payload for both full runtimes and kernel updates."""
from pathlib import Path
import sys

project = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(project / "platform/device-tree"))
from appledt import DeviceTree
from .image import BootArguments

PLUGIN = "PectinMetal"
PRINCIPAL = "PectinV3DDevice"


def verify_kernel(image, executable, root, inputs, *, diagnostics=False):
    wordmark = (project / "platform/bcm2712/pectin.rle").read_bytes()
    if not wordmark or wordmark not in image[:0x6000]:
        raise ValueError("Missing pectin boot wordmark")

    # Match the packed tree to the image before comparing the Apple platform
    # fields. Board discovery supplies the hardware name separately.
    source = inputs / "apple/DeviceTree.vma2macosap.bin"
    original = DeviceTree(source.read_bytes())
    tree_bytes = (root / "work/vma2_pi5.dt").read_bytes()
    if not tree_bytes or image.count(tree_bytes) != 1:
        raise ValueError("Cannot identify the assembled device tree")
    packed = DeviceTree(tree_bytes)
    if packed.get("/device-tree/defaults", "sleep-disabled") is not None:
        raise ValueError("The device tree disables sleep")
    for node, keys in (
        ("/device-tree", ("model", "compatible", "target-type", "target-sub-type")),
        ("/device-tree/product", ("sub-product-type", "fdr-product-type")),
        ("/device-tree/defaults", ("vmm-present",)),
    ):
        for key in keys:
            if packed.get(node, key) != original.get(node, key):
                raise ValueError(f"Changed Apple platform identity at {node}/{key}")

    # Also reject stale images produced before the packaging check was added.
    prefix = b"debug=0x14a "
    if image.count(prefix) != 1:
        raise ValueError("Cannot identify the assembled kernel command line")
    start = image.index(prefix)
    command, terminator, _ = image[start:start+1024].partition(b"\0")
    if not terminator:
        raise ValueError("Unterminated kernel command line")
    BootArguments.check_integrity_options(command)
    if any(arg.startswith(b"rd=") for arg in command.split()):
        raise ValueError("The universal kernel must not select a fixed root device")
    if (b"PectinEL2Classes\0" in image) != diagnostics:
        raise ValueError("EL2 diagnostic profile mismatch")
    if any(name.encode() + b"\0" not in image for name in (PLUGIN, PRINCIPAL)):
        raise ValueError("Missing plug-in name in kernel image")
    if b"IOMobileFramebufferPectinUserClient\0" not in image:
        raise ValueError("Missing WindowServer-compatible framebuffer user client in kernel image")
    for service in ("PectinV3DAccelerator", "PectinMobileFramebuffer"):
        selector = service.encode() + b"\0"
        if selector not in image or selector not in executable:
            raise ValueError(f"Kernel and Metal plug-in must both use {service}. Rebuild the pair.")
