"""Package a verified kernel and its original signed Metal bundle for an existing Pi."""
import gzip
import hashlib
import io
import json
from pathlib import Path
import plistlib
import re
import tarfile

from graphics.metal.notices import runtime_notices
from kernel.image import BootArguments
from kernel.signatures import signature_records, signed_slices
from tools.installer.core.artifact import verify_file

PROJECT = Path(__file__).resolve().parents[3]
BUILD = "26B131"
KERNEL = "BOOT/kernel_2712.img"
BUNDLE = "Library/GPUBundles/PectinMetal.bundle/Contents/"
DRIVER = BUNDLE + "MacOS/PectinMetal"
INFO = BUNDLE + "Info.plist"
NOTICES = BUNDLE + "Resources/THIRD_PARTY_NOTICES.txt"
RESOURCES = BUNDLE + "_CodeSignature/CodeResources"
FILES = (KERNEL, INFO, DRIVER, NOTICES, RESOURCES)
ROOT = f"Pectin-Update-{BUILD}"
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


def check_pair(files):
    hashes = parse_checksums(files["SHA256SUMS"])
    for name in FILES:
        if not files.get(name) or sha(files[name]) != hashes[name]:
            raise ValueError(f"Missing or changed payload: {name}")
    info = plistlib.loads(files[INFO])
    if (info.get("CFBundleIdentifier"), info.get("CFBundleExecutable"), info.get("NSPrincipalClass")) != (
            "io.github.cosmo.pectin.driver.Metal", "PectinMetal", "PectinV3DDevice"):
        raise ValueError("Incorrect PectinMetal identity")
    # Git on Windows can check out the license inputs with CRLF. The packaged
    # bytes must still match SHA256SUMS exactly and are never rewritten.
    if files[NOTICES].replace(b"\r\n", b"\n") != runtime_notices().replace(b"\r\n", b"\n"):
        raise ValueError("Missing or outdated Metal notices")

    image = files[KERNEL]
    logo = (PROJECT / "platform/bcm2712/pectin.rle").read_bytes()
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


def read_archive(path):
    """Read selected regular members only. Never extract or run an input archive."""
    verify_file(path)
    files = {}
    root = None
    allowed = {*FILES, "SHA256SUMS", "PREVIOUS.sha256", "update.json", "LICENSE", "update.sh", "pectin-boot"}
    with tarfile.open(path, "r:gz") as archive:
        for index, member in enumerate(archive):
            if index >= 128 or member.offset_data + member.size > 256 << 20:
                raise ValueError("Oversized update archive")
            prefix, _, name = member.name.partition("/")
            if root is None:
                root = prefix
            if (not re.fullmatch(r"[a-zA-Z0-9._-]+", prefix) or prefix in (".", "..")
                    or prefix != root or ".." in name.split("/") or name.startswith("/") or "\\" in name):
                raise ValueError("Invalid archive layout")
            if (not member.isreg() or member.issparse() or member.size > LIMIT
                    or member.size <= 0 or name in files):
                raise ValueError(f"Invalid update member: {member.name}")
            if name in allowed:
                files[name] = archive.extractfile(member).read()
            else:
                raise ValueError(f"Unexpected update member: {name}")
    if root != ROOT or files.keys() != allowed:
        raise ValueError("Incomplete Pectin update package")
    return files


def package_files(files, previous, slices):
    new = checksums(files)
    old = parse_checksums(previous)
    if set(old) != set(FILES) or previous != "".join(f"{old[n]}  {n}\n" for n in FILES).encode():
        raise ValueError("Invalid previous version manifest")
    for name in FILES:
        if name not in (KERNEL, DRIVER) and old[name] != sha(files[name]):
            raise ValueError("Bundle resources changed. A two-file update is unsafe.")
    if old[KERNEL] == sha(files[KERNEL]):
        raise ValueError("The kernel is already at this version")
    metadata = {"format": 1, "build": BUILD, "cdhash": slices,
                "previous": sha(previous), "target": sha(new)}
    return {**{name: files[name] for name in FILES},
            "PREVIOUS.sha256": previous, "SHA256SUMS": new,
            "update.json": (json.dumps(metadata, indent=2, sort_keys=True) + "\n").encode(),
            "update.sh": Path(__file__).with_name("update.sh").read_bytes().replace(b"\r\n", b"\n"),
            "pectin-boot": (PROJECT / "tools/storage/boot/pectin-boot").read_bytes().replace(b"\r\n", b"\n"),
            "LICENSE": (PROJECT / "LICENSE").read_bytes().replace(b"\r\n", b"\n")}


def write_archive(path, files):
    with path.open("xb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", compresslevel=6, mtime=0) as stream:
        with tarfile.open(fileobj=stream, mode="w|") as archive:
            for name, data in sorted(files.items()):
                entry = tarfile.TarInfo(ROOT + "/" + name)
                entry.mode = 0o755 if name in ("update.sh", "pectin-boot", DRIVER) else 0o644
                entry.size = len(data)
                archive.addfile(entry, io.BytesIO(data))


def verify(path):
    from tools.installer.core.reference import previous_manifest

    files = read_archive(path)
    if files["PREVIOUS.sha256"] != previous_manifest():
        raise ValueError("The archive does not match the reviewed 53baed0 baseline")
    slices = check_pair(files)
    expected = package_files(files, files["PREVIOUS.sha256"], slices)
    if files != expected:
        raise ValueError("Unexpected installer or update metadata")
    print(files["update.json"].decode().strip())
    return files
