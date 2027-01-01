"""Assemble a Pectin drive image in a new regular file on Linux. See README.md.

The volume writing is adapted from Project Malum's linux_build.py (MIT, third_party/licenses/cam396.txt)
and the layout and settings follow tools/prepare.
"""

import argparse
import json
import os
import plistlib
import shutil
import subprocess
import uuid
from pathlib import Path
from tempfile import TemporaryDirectory

from projects import PECTIN, WORK

# isort: split

import apfs_space
import apfs_write as aw
import gpt
import layout
import prepare
from apfs_files import IFDIR, IFLNK, IN_RECORD, File, TreePath, load
from apfs_read import BLOCK, Container
from kernel.image import DEVICE_TREES

from fetch_system import check_release, lb, media

METAL = Path("Library/GPUBundles/PectinMetal.bundle")
BINARY = Path("Contents/MacOS/PectinMetal")
CORE = Path("System/Library/CoreServices/CoreTypes.bundle/Contents/Library")
LINK = b"com.apple.fs.symlink\0"
FS_OWNED = 4  # APFS XATTR_FS_OWNED, as on the template Safari symlink.
PREFS = "Library/Preferences"
WINDOW = PREFS + "/com.apple.WindowServer.plist"
LOGIN = PREFS + "/com.apple.loginwindow.plist"
SERVICES = "private/var/db/com.apple.xpc.launchd/disabled.plist"
GIB = 1 << 30


def require(condition, error):
    if not condition:
        raise ValueError(error)


def check_runtime(runtime):
    """Match the files with the receipt written by certify_runtime.py."""
    raw = (runtime / "installer.json").read_bytes()
    require(not (runtime / "Library/Apple").exists(), "Rosetta is not supported on Linux yet")
    for folder in (runtime / "BOOT", runtime / "Library", runtime / METAL.parent, runtime / METAL):
        require(not folder.is_symlink(), f"Linked runtime directory: {folder}")
    require(json.loads(raw) == prepare.receipt(runtime, media.BUILD), "Runtime receipt mismatch")
    boot = runtime / "BOOT"
    prepare.verify_boot_files(boot)
    prepare.verify_notices(runtime / METAL)
    require((runtime / METAL / BINARY).stat().st_size > 0, "Empty Metal driver")
    require(
        (PECTIN / "platform/bcm2712/pectin.rle").read_bytes()
        in (boot / "kernel_2712.img").read_bytes()[:0x6000],
        "Missing Pectin logo",
    )
    require(
        not any((boot / name).exists() for name in ("restore.raw", "setup.img", "setup.txt")),
        "Unsupported runtime layout",
    )


def update_preferences(data, name, key, value):
    path = data / name
    path.parent.mkdir(parents=True, exist_ok=True)
    obj = plistlib.loads(path.read_bytes()) if path.exists() else {}
    obj[key] = value
    path.write_bytes(plistlib.dumps(obj, fmt=plistlib.FMT_BINARY))
    path.chown(0, 0)
    path.chmod(0o644)


def provision(data, bundle):
    """Pectin install.sh defaults: Setup Assistant, no SSH, auto-login or Rosetta."""
    (data / CORE).mkdir(parents=True, exist_ok=True)
    (data / CORE / "PectinTypes.bundle").add(lb.from_disk(PECTIN / "platform/PectinTypes.bundle"))
    if bundle is not None:
        driver = CORE / METAL.name / BINARY
        (data / driver).parent.mkdir(parents=True, exist_ok=True)
        (data / driver).write_bytes((bundle / BINARY).read_bytes())
        (data / driver).chmod(0o755)
        (data / METAL).parent.mkdir(parents=True, exist_ok=True)
        (data / METAL).add(lb.from_disk(bundle))
        link = File(IFLNK | 0o755)
        link.xattrs[LINK] = (IN_RECORD | FS_OWNED, f"/{driver}\0".encode())
        parent = (data / METAL / BINARY.parent).file()
        parent.children[BINARY.name.encode() + b"\0"] = (link, link.times[0])
    update_preferences(data, WINDOW, "CAEnableIOSurfaceCompression", False)
    update_preferences(data, LOGIN, "SHOWFULLNAME", True)
    update_preferences(data, SERVICES, "com.apple.fairplayd", True)


def copy_images(file, start, capacity):
    manifest = check_release((WORK / "BuildManifest.plist").read_bytes())
    cursor, places = 0, {}
    for key in lb.ORDER:
        name, pinned = media.IMAGES[key]
        want = pinned or "sha384:" + manifest[key]["Digest"].hex()
        path = WORK / name
        size = path.stat().st_size
        require(0 < size <= capacity - cursor and size % BLOCK == 0, f"Invalid size: {name}")
        print(f"Copying and verifying {key} ({size:,} bytes)", flush=True)
        places[key] = cursor
        with path.open("rb") as src:
            sent = 0
            while sent < size:
                chunk = src.read(min(size - sent, 8 << 20))
                require(chunk, f"Short source: {name}")
                aw.write_all(file.fileno(), chunk, start + cursor + sent)
                sent += len(chunk)
        actual = lb.ipsw_stream.read_back(file.fileno(), start + cursor, size, name, want.split(":")[0])
        require(actual == want, f"Wrong macOS image: {name}")
        cursor += size
    return places, cursor


def write_system(file, part, bundle):
    _, _, start, end, _ = part
    offsets, used = copy_images(file, start, end - start)
    source = Container(file, start)
    (system,) = source.volumes
    data = load(system, system.lookup(lb.TEMPLATE))
    provision(TreePath(data), bundle)
    preboot = File(IFDIR | 0o755)
    cryptex = TreePath(preboot) / "Cryptexes"
    cryptex.mkdir()
    for key, name in lb.CRYPTEXES:
        offset = offsets[key]
        (volume,) = Container(file, start + offset).volumes
        (cryptex / name).add(load(volume, move=lambda b, shift=offset // BLOCK: b + shift))
    writer = aw.ContainerWriter(
        file, start, (end - start) // BLOCK, used // BLOCK, source.sb["next_xid"], source.sb["next_oid"]
    )
    group = uuid.uuid4()
    writer.adopt(system, group)
    writer.volume("Preboot", aw.PREBOOT, preboot)
    writer.volume("VM", aw.VM)
    writer.volume("Macintosh HD - Data", aw.DATA, data, group, group)
    free = writer.finish()
    lb.ipsw_stream.drop_cache(file.fileno())
    print(
        f"APFS metadata and files verified in {writer.read_back():,} blocks, {free * BLOCK:,} bytes free"
    )


def write_boot(file, part, root, boot, staging):
    """mtools supports the overlays/ subdirectory which Malum's flat FAT writer lacks."""
    _, _, start, end, _ = part
    names = ["config.txt", "armstub8-2712.bin", *DEVICE_TREES]
    if not staging:
        names.append("kernel_2712.img")
    files = {name: (boot / name).read_bytes() for name in names}
    require(all(files.values()), "Empty boot file")
    template = (PECTIN / "config/cmdline.txt").read_text()
    files["cmdline.txt"] = layout.boot_command(template, root, hdmi_boot="verbose").encode()
    files[".metadata_never_index"] = b""
    files["nvram.bin"] = layout.empty_banks()
    if staging:
        files["INCOMPLETE.txt"] = b"Layout test only. No kernel or Metal driver. Do not boot.\n"

    def run(*args):
        return subprocess.run(args, check=True, stdout=subprocess.PIPE).stdout

    with TemporaryDirectory(dir=WORK) as tmp:
        fat = Path(tmp) / "boot.fat"
        with fat.open("xb") as f:
            f.truncate(end - start)
        run("mkfs.fat", "-F", "32", "-n", "BOOT", "-h", str(start // 512), fat)
        run("mmd", "-i", fat, "::overlays")
        for name, contents in files.items():
            src = Path(tmp) / "payload"
            src.write_bytes(contents)
            run("mcopy", "-i", fat, src, "::" + name)
        run("fsck.fat", "-n", fat)
        with fat.open("rb") as src:
            for region in layout.apfs.extents(fat, start):
                src.seek(region["skip"])
                remaining = region["length"]
                offset = region["offset"]
                while remaining:
                    piece = src.read(min(remaining, 8 << 20))
                    require(piece, "Short FAT image")
                    aw.write_all(file.fileno(), piece, offset)
                    remaining -= len(piece)
                    offset += len(piece)
        for name, contents in files.items():
            actual = run("mtype", "-i", f"{file.name}@@{start}", "::" + name)
            require(actual == contents, f"FAT read-back mismatch: {name}")
    print(f"BOOT verified ({len(files)} files), root PARTUUID {root}")


def check_container(file, part, roles):
    _, _, start, end, _ = part
    c = Container(file, start)
    require(c.sb["block_count"] * BLOCK == end - start, "Container capacity mismatch")
    volumes = {v.sb["role"]: v for v in c.volumes}
    require(len(volumes) == len(c.volumes) and set(volumes) == roles, "Wrong APFS roles")
    apfs_space.allocated(lambda at, n: os.pread(file.fileno(), n, start + at), end - start)
    print("APFS volume roles and allocation maps verified:", [v.name for v in c.volumes])
    return volumes


def verify_system(file, part, bundle):
    vols = check_container(file, part, {aw.SYSTEM, aw.DATA, aw.PREBOOT, aw.VM})
    system, data, preboot = vols[aw.SYSTEM], vols[aw.DATA], vols[aw.PREBOOT]
    group = data.sb["volume_group"]
    require(
        any(group) and group == system.sb["volume_group"] and data.sb["uuid"] != system.sb["uuid"],
        "System/Data pairing failed",
    )
    preboot.lookup("Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e")
    preboot.lookup("Cryptexes/App/System/Applications/Safari.app/Contents/MacOS/Safari")
    tree = TreePath(load(data))
    safari = tree / "Applications/Safari.app"
    require(
        safari.is_symlink()
        and safari.file().xattrs[LINK][1] == b"../System/Cryptexes/App/System/Applications/Safari.app\0",
        "Unexpected Safari link",
    )
    require(
        plistlib.loads((tree / LOGIN).read_bytes())["SHOWFULLNAME"] is True,
        "Sign-in preference mismatch",
    )
    require(
        plistlib.loads((tree / WINDOW).read_bytes())["CAEnableIOSurfaceCompression"] is False,
        "WindowServer preferences mismatch",
    )
    require((tree / CORE / "PectinTypes.bundle/Contents/Info.plist").is_file(), "Missing PectinTypes")
    if bundle is not None:
        driver = CORE / METAL.name / BINARY
        require((tree / driver).read_bytes() == (bundle / BINARY).read_bytes(), "Driver data mismatch")
        link = tree / METAL / BINARY
        require(
            link.is_symlink() and link.file().xattrs[LINK][1] == f"/{driver}\0".encode(),
            "Invalid PectinMetal symlink",
        )


def build(output, size, runtime=None):
    require(os.geteuid() != 0, "Run as a regular user")
    if runtime is not None:
        check_runtime(runtime)
    else:
        require(output.name.endswith(".incomplete"), "Staging output must end in .incomplete")
    require(not os.path.lexists(output), "Output already exists")
    require(shutil.disk_usage(output.parent).free > 24 * GIB, "Need 24 GiB free for assembly")
    root = uuid.uuid4()
    primary, backup, parts = layout.partition_map(size, root)
    store, efi, system, isc = parts
    require(system[3] - system[2] <= aw.MAX_BLOCKS * BLOCK, "Unsupported APFS size")
    bundle = runtime / METAL if runtime else None
    with TemporaryDirectory(dir=output.parent) as tmp:
        path = Path(tmp) / "image"
        with path.open("x+b", buffering=0) as file:
            file.truncate(size)
            write_boot(file, efi, root, runtime / "BOOT" if runtime else WORK / "firmware", not runtime)
            lb.write_isc(file, {"first_lba": isc[2] // 512, "last_lba": isc[3] // 512 - 1})
            check_container(file, isc, {aw.PREBOOT, aw.XART, aw.HARDWARE})
            write_system(file, system, bundle)
            verify_system(file, system, bundle)
            if runtime:
                check_runtime(runtime)
            aw.write_all(file.fileno(), backup, size - len(backup))
            aw.write_all(file.fileno(), primary, 0)
            os.fsync(file.fileno())
            require(os.pread(file.fileno(), len(backup), size - len(backup)) == backup, "Backup GPT")
            require(
                not any(os.pread(file.fileno(), store[3] - store[2], store[2])), "Store was not empty"
            )
            actual = gpt.partitions(file)
            require(
                [
                    (
                        p["type"],
                        p["name"],
                        p["first_lba"] * 512,
                        (p["last_lba"] + 1) * 512,
                        uuid.UUID(p["guid"]),
                    )
                    for p in actual
                ]
                == parts,
                "GPT mismatch",
            )
        subprocess.run(["sgdisk", "-v", str(path)], check=True)
        os.link(path, output)
    print(
        "Experimental image, boot untested." if runtime else "Layout test only. This file cannot boot."
    )


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--stage", action="store_true", help="nonbootable file for integration testing")
    mode.add_argument("--runtime", type=Path, help="the runtime from build_kernel.sh")
    parser.add_argument("--bytes", type=int, required=True, help="exact disk capacity in bytes")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.output, args.bytes, args.runtime)
