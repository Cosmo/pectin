"""Verify the common kernel and signed Metal payload, independent of update history."""
import hashlib
from pathlib import Path
import plistlib
import re

from graphics.metal.notices import runtime_notices
from kernel.image import BootArguments
from kernel.signatures import signature_records, signed_slices

PROJECT = Path(__file__).resolve().parents[3]
BUILD = "26B131"
KERNEL = "BOOT/kernel_2712.img"
BUNDLE = "Library/GPUBundles/PectinMetal.bundle/Contents/"
DRIVER = BUNDLE + "MacOS/PectinMetal"
INFO = BUNDLE + "Info.plist"
NOTICES = BUNDLE + "Resources/THIRD_PARTY_NOTICES.txt"
RESOURCES = BUNDLE + "_CodeSignature/CodeResources"
FILES = (KERNEL, INFO, DRIVER, NOTICES, RESOURCES)
LIMIT = 128 << 20


def sha(data):
    return hashlib.sha256(data).hexdigest()


def checksums(files):
    return "".join(f"{sha(files[name])}  {name}\n" for name in FILES).encode()


def parse_checksums(data):
    hashes = {}
    for line in data.decode().splitlines():
        digest, sep, name = line.partition("  ")
        if not sep or not re.fullmatch("[a-f0-9]{64}", digest) or name in hashes:
            raise ValueError("Invalid or duplicate SHA256SUMS entry")
        if name.startswith("Library/Apple/") or name == "BOOT/cmdline.txt":
            raise ValueError("Expected a universal non-Intel runtime")
        if name.startswith(BUNDLE) and name not in FILES:
            raise ValueError(f"Unexpected bundle member: {name}")
        hashes[name] = digest
    if not all(name in hashes for name in FILES):
        raise ValueError("Incomplete kernel and Metal checksums")
    return hashes


def check_pair(files, *, notices_sha256=None, project=PROJECT):
    hashes = parse_checksums(files["SHA256SUMS"])
    for name in FILES:
        if not files.get(name) or sha(files[name]) != hashes[name]:
            raise ValueError(f"Missing or changed payload: {name}")
    info = plistlib.loads(files[INFO])
    if (info.get("CFBundleIdentifier"), info.get("CFBundleExecutable"), info.get("NSPrincipalClass")) != (
            "io.github.cosmo.pectin.driver.Metal", "PectinMetal", "PectinV3DDevice"):
        raise ValueError("Incorrect PectinMetal identity")
    if notices_sha256 is not None:
        # An archived update is bound to the reviewed resource hash of its
        # installed baseline, even if the checkout now ships newer notices.
        if hashes[NOTICES] != notices_sha256:
            raise ValueError("Metal notices differ from the update baseline")
    elif files[NOTICES].replace(b"\r\n", b"\n") != runtime_notices().replace(b"\r\n", b"\n"):
        # Windows can check out license inputs with CRLF. The packaged bytes
        # must still match SHA256SUMS exactly and are never rewritten.
        raise ValueError("Missing or outdated Metal notices")

    image = files[KERNEL]
    logo = (project / "platform/bcm2712/pectin.rle").read_bytes()
    if (image[56:60] != b"ARMd" or int.from_bytes(image[16:24], "little") != len(image)
            or not logo or logo not in image[:0x6000] or b"macOS 27.2.1 (26B131)" not in image):
        raise ValueError("Expected the Pectin 26B131 boot image")
    # 26B131 kernels before the panic-log change used debug=0x14e.
    commands = list(re.finditer(rb"debug=0x14[ae] -v -noprogressonce ", image))
    if len(commands) != 1:
        raise ValueError("Cannot identify the 26B131 boot arguments")
    start = commands[0].start()
    command, terminator, _ = image[start:start+1024].partition(b"\0")
    BootArguments.check_integrity_options(command)
    if (not terminator or b"pectin_pi5=1" not in command.split()
            or any(arg.startswith((b"rd=", b"root=")) for arg in command.split())):
        raise ValueError("Expected a universal Pi kernel")
    records = signature_records(image)
    resources = plistlib.loads(files[RESOURCES])
    if resources.get("files2") != {"Resources/THIRD_PARTY_NOTICES.txt": {"hash2": hashlib.sha256(files[NOTICES]).digest()}}:
        raise ValueError("Metal notices differ from CodeResources")
    slices = list(signed_slices(files[DRIVER], bundle=(files[INFO], files[RESOURCES])))
    arches = {(cpu, sub & 0xffffff) for cpu, sub, _ in slices}
    if len(slices) != 2 or arches != {(0x100000c, 0), (0x100000c, 2)}:
        raise ValueError("Expected arm64 and arm64e Metal slices without Intel support")
    if any(digest not in records for _, _, digest in slices):
        raise ValueError("Kernel and Metal CDHashes differ")
    return {("arm64e" if sub & 0xffffff else "arm64"): digest.hex() for _, sub, digest in slices}
