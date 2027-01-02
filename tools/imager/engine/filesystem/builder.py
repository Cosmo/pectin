"""Create a fresh Pectin 26B131 image without opening block devices or mounting APFS."""
from pathlib import Path
import platform
import shutil
import sys
import tempfile
from uuid import uuid4

from graphics.metal.adhoc import sign_slices
from kernel.image import DEVICE_TREES
from tools.prepare import layout
from tools.imager_prepare import sources
from tools.installer.core import payload, workspace
from tools.installer.core.artifact import verify_file
from tools.installer.core.components import require
from tools.installer.filesystem import boot as boot_volume, disk_image, file_io, volume_inputs, volume_tools, volumes


def boot_files(cache, root, kernel, stub):
    config = payload.PROJECT / "config"
    files = {
        "kernel_2712.img": kernel,
        "armstub8-2712.bin": stub,
        "config.txt": layout.boot_config((config / "config.txt").read_text()).encode(),
        "cmdline.txt": layout.boot_command((config / "cmdline.txt").read_text(), root).encode(),
        ".metadata_never_index": b"",
        "overlays": {},
    }
    if hasattr(layout, "empty_banks"):
        files["nvram.bin"] = layout.empty_banks()
    require(("initramfs nvram.bin " in files["config.txt"].decode()) == ("nvram.bin" in files),
            "The selected firmware config and BOOT layout disagree on NVRAM")
    for name in DEVICE_TREES:
        data = (cache / "firmware" / name).read_bytes()
        require(data[:4] == b"\xd0\x0d\xfe\xed", f"Invalid device tree {name}")
        if name.startswith("overlays/"):
            files["overlays"][Path(name).name] = data
        else:
            files[name] = data
    return files


def checked_stub(path):
    require(path.stat().st_size < 2 << 20, "Oversized TF-A image")
    digest = verify_file(path)
    data = path.read_bytes()
    require(payload.sha(data) == digest and data[240:244] == bytes.fromhex("0b57fe5a")
            and b"rpi5: counter %u Hz" in data, "Invalid Pi 5 TF-A image")
    return data


def boot(tool, cache, work, path, root, kernel, tfa):
    stub = checked_stub(tfa)
    sources.firmware(cache)
    files = boot_files(cache, root, kernel, stub)
    with path.open("x+b") as image:
        file_io.allocate(image, layout.BOOT)
        boot_volume.write(tool.fat, image, layout.BOOT, files, volume_id=uuid4().int & 0xffffffff,
                          hidden_sectors=disk_image.START // layout.SECTOR)
    print(f"Verified BOOT, device trees and overlays, root PARTUUID={root}", flush=True)


def verify_runtime(files):
    payload.check_pair(files)
    sign_slices(files[payload.DRIVER], files[payload.INFO], files[payload.RESOURCES], reference=True)
    print(f"Kernel SHA-256 {payload.sha(files[payload.KERNEL])}", flush=True)
    print(f"PectinMetal SHA-256 {payload.sha(files[payload.DRIVER])}", flush=True)


def preflight(cache, work, output, size):
    workspace.available(output, (".img.xz", ".img"))
    _, _, parts = layout.partition_map(size, uuid4())
    # Check the selected checkout before compiling the runtime, even with a warm cache.
    sources.boot_trees()
    # Project Malum v0.3.6 apfs_write.MAX_BLOCKS = 10800 * CHUNK, 4 KiB blocks.
    # Repeat this bound with the verified module before volume construction.
    if (parts[2][3] - parts[2][2]) > 10800 * 32768 * 4096:
        raise ValueError("The APFS container exceeds the supported block count.")
    # Scratch holds the occupied APFS extents. The image itself is sparse.
    missing = any(not (cache / n).is_file() for n, _, _ in volume_inputs.VOLUMES.values())
    gib = workspace.GIB
    workspace.check_space((cache, 30 * gib if missing else 0), (work, 18 * gib), (output.parent, 17 * gib))


def build(files, cache, size, output, ipsw=None, *, preset=1, threads=1,
          work_dir=None, tfa, fast=False, private=None, applications=None):
    arch = platform.machine().lower()
    if not ((sys.platform in ("linux", "win32") and arch in ("amd64", "x86_64"))
            or (sys.platform == "darwin" and arch in ("x86_64", "arm64"))):
        raise ValueError("Expected Windows x64, Linux x64 or Intel/Apple silicon macOS")
    workspace.available(output, (".img.xz", ".img"))
    root = uuid4()
    primary, secondary, parts = layout.partition_map(size, root)
    commands = []
    if threads > 1 and not fast:
        commands.append("xz")
    missing = [name for name in commands if not shutil.which(name)]
    require(not missing, "Missing build tools: " + ", ".join(missing))
    cache = cache.resolve()
    cache.mkdir(parents=True, exist_ok=True)
    verify_runtime(files)
    with tempfile.TemporaryDirectory(dir=work_dir or cache, prefix="image-") as scratch:
        work = Path(scratch).resolve()
        tool = volume_tools.filesystem(cache, work)
        system_size = parts[2][3] - parts[2][2]
        require(system_size <= tool.write.MAX_BLOCKS * tool.read.BLOCK, "Unsupported APFS container size")
        boot(tool, cache, work, work / "boot.cdr", root, files[payload.KERNEL], tfa)
        volumes.iboot(tool, work / "isc.raw")
        volume_inputs.prepare(cache, ipsw, work)
        volumes.system(tool, cache, work / "macos.raw", system_size, files, private, applications=applications)
        (work / "start").write_bytes(primary.ljust(disk_image.START, b"\0"))
        (work / "end").write_bytes(secondary)
        return disk_image.export(work, output, preset, threads=threads, fast=fast)
