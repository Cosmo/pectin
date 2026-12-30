"""Create a fresh Pectin 26B131 image without opening block devices or mounting APFS."""
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
from uuid import uuid4

from graphics.metal.adhoc import sign_slices
from kernel.image import DEVICE_TREES
import layout
import sources
from tools.installer.core import update, workspace
from tools.installer.core.artifact import verify_file
from tools.installer.core.components import require
from tools.installer.filesystem import boot as boot_volume, disk_image, file_io, volume_inputs, volume_tools, volumes


def armstub(cache, work, prefix):
    dest = work / "third_party/tf-a"
    dest.mkdir(parents=True)
    for name in ("build.sh", "timebase.patch"):
        src = update.PROJECT / "third_party/tf-a" / name
        shutil.copyfile(src, dest / name)
    env = dict(os.environ, PECTIN_INPUTS=str(cache), PECTIN_SETUP="1")
    if prefix != "aarch64-elf-":
        # The stock TF-A script names bare-metal tools. Ubuntu names its
        # private AArch64 cross tools differently. Limit aliases to this job.
        aliases = work / "firmware-tools"
        aliases.mkdir()
        for tool in ("gcc", "ar", "as", "ld", "nm", "objcopy", "objdump"):
            executable = shutil.which(prefix + tool)
            require(executable, f"Missing {prefix}{tool}")
            (aliases / ("aarch64-elf-" + tool)).symlink_to(executable)
        env["PATH"] = str(aliases) + os.pathsep + env["PATH"]
    subprocess.run(["bash", dest / "build.sh"], cwd=work, check=True, env=env)
    stub = (work / "build/tf-a/build/rpi5/release/bl31.bin").read_bytes()
    require(stub, "Missing TF-A boot stub")
    return stub


def boot_files(cache, root, kernel, stub):
    config = update.PROJECT / "config"
    files = {
        "kernel_2712.img": kernel,
        "armstub8-2712.bin": stub,
        "config.txt": layout.boot_config((config / "config.txt").read_text()).encode(),
        "cmdline.txt": layout.boot_command((config / "cmdline.txt").read_text(), root).encode(),
        ".metadata_never_index": b"",
        "overlays": {},
    }
    names = list(DEVICE_TREES)
    for name in names:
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
    require(update.sha(data) == digest and data[240:244] == bytes.fromhex("0b57fe5a")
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


def payload(runtime):
    package = update.verify(runtime)
    files = {name: package[name] for name in update.FILES}
    sign_slices(files[update.DRIVER], files[update.INFO], files[update.RESOURCES], reference=True)
    print(f"Kernel SHA-256 {update.sha(files[update.KERNEL])}", flush=True)
    print(f"PectinMetal SHA-256 {update.sha(files[update.DRIVER])}", flush=True)
    return files


def preflight(cache, work, output, size):
    workspace.available(output, (".img.xz", ".img"))
    _, _, parts = layout.partition_map(size, uuid4())
    # Project Malum v0.3.6 apfs_write.MAX_BLOCKS = 10800 * CHUNK, 4 KiB blocks.
    # Repeat this bound with the verified module before volume construction.
    if (parts[2][3] - parts[2][2]) > 10800 * 32768 * 4096:
        raise ValueError("The APFS container exceeds the supported block count.")
    # Scratch holds the occupied APFS extents. The image itself is sparse.
    missing = any(not (cache / n).is_file() for n, _, _ in volume_inputs.VOLUMES.values())
    gib = workspace.GIB
    workspace.check_space((cache, 30 * gib if missing else 0), (work, 18 * gib), (output.parent, 17 * gib))


def build(runtime, cache, size, output, ipsw=None, *, preset=1, threads=1,
          work_dir=None, tfa, fast=False):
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
    files = payload(runtime)
    with tempfile.TemporaryDirectory(dir=work_dir or cache, prefix="image-") as scratch:
        work = Path(scratch).resolve()
        tool = volume_tools.filesystem(cache, work)
        system_size = parts[2][3] - parts[2][2]
        require(system_size <= tool.write.MAX_BLOCKS * tool.read.BLOCK, "Unsupported APFS container size")
        boot(tool, cache, work, work / "boot.cdr", root, files[update.KERNEL], tfa)
        volumes.iboot(tool, work / "isc.raw")
        volume_inputs.prepare(cache, ipsw, work)
        volumes.system(tool, cache, work / "macos.raw", system_size, files)
        (work / "start").write_bytes(primary.ljust(disk_image.START, b"\0"))
        (work / "end").write_bytes(secondary)
        return disk_image.export(work, output, preset, threads=threads, fast=fast)
