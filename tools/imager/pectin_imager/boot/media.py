"""Bind a removable drive to its GPT, FAT32 BOOT mount and read-only APFS extent."""
from contextlib import contextmanager
import os
from pathlib import Path
import plistlib
import re
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace

from engine.core import payload
from engine.core.boot_package import BUILD, LIMIT, require
from engine.filesystem import file_io, profile, volume_tools
from recipes.tools.imager_prepare import layout
from pectin_imager.flash import targets


def geometry(image, capacity):
    # Parse just GPT. An installed Pectin Store may contain persistent settings.
    count = 34 * 512
    image.seek(0)
    front = image.read(count)
    require(len(front) == count, "Short GPT read")
    size, secondary, parts = layout.geometry(front.ljust(2 * layout.MIB, b"\0"))
    require(size == capacity, "GPT size differs from the drive")
    image.seek(size - len(secondary))
    require(image.read(len(secondary)) == secondary, "Backup GPT mismatch")
    image.seek(parts[1][2])
    bpb = image.read(512)
    require(bpb[510:] == b"\x55\xaa" and bpb[71:82].rstrip() == b"BOOT" and bpb[82:90].rstrip() == b"FAT32"
            and int.from_bytes(bpb[11:13], "little") == 512
            and int.from_bytes(bpb[32:36], "little") * 512 == layout.BOOT, "Expected FAT32 BOOT")
    return parts


def read_system(image, part, cache):
    start, end = part[2:4]

    def pread(fd, count, offset):
        require(fd == image.fileno() and 0 < count <= LIMIT and start <= offset <= end-count,
                "Read outside Pectin System")
        return file_io.pread(fd, count, offset)

    with tempfile.TemporaryDirectory() as work:
        tool = volume_tools.filesystem(cache, Path(work), offline=True)
        tool.read.os = SimpleNamespace(pread=pread)
        container = tool.read.Container(image, start)
        table = {v.name: v for v in container.volumes}
        expected = dict(profile.SYSTEM)
        if "Update" in table:
            expected["Update"] = 3 << 6
        require(container.sb["block_count"] * tool.read.BLOCK == end-start
                and len(table) == len(container.volumes) == len({v.sb["uuid"] for v in table.values()})
                and {n: v.sb["role"] for n, v in table.items()} == expected, "Unsupported APFS layout")
        system, data = table["Macintosh HD"], table["Macintosh HD - Data"]
        require(system.sb["volume_group"] == data.sb["volume_group"] == data.sb["uuid"] != bytes(16),
                "System and Data do not belong together")
        fs = tool.files

        def read(volume, name):
            node = fs.load(volume, volume.lookup(name))
            require(node.mode & fs.IFMT == fs.IFREG and node.data and 0 < node.data.size <= LIMIT,
                    "Invalid APFS file " + name)
            return node.contents()

        version = plistlib.loads(read(system, "System/Library/CoreServices/SystemVersion.plist"))
        require(version["ProductBuildVersion"] == BUILD, "Unsupported macOS " + version["ProductBuildVersion"])
        try:
            data.lookup("Library/Apple/usr/libexec/oah/libRosettaRuntime")
        except FileNotFoundError:
            pass
        else:
            raise ValueError("Intel-enabled installations need a matching profile")
        node = fs.load(data, data.lookup(payload.DRIVER))
        require(node.mode & fs.IFMT == fs.IFLNK and
                node.xattrs.get(profile.SYMLINK) == (6, ("/" + profile.DRIVER).encode() + b"\0"),
                "Unexpected Metal link")
        files = {name: read(data, profile.DRIVER if name == payload.DRIVER else name)
                 for name in payload.FILES if name != payload.KERNEL}
        return files, version["ProductVersion"]


def windows_path(drive):
    import _winapi as win
    from pectin_imager.flash import windows

    volumes = windows.volume_paths(drive.mounts)
    require(len(volumes) == 1, "Cannot identify a unique BOOT volume")
    volume, = volumes
    handle = win.CreateFile(volume, 0, 3, 0, win.OPEN_EXISTING, 0, 0)
    try:
        require(windows.control(handle, windows.DEVICE_NUMBER, "<III") == (7, int(drive.key), 2),
                "BOOT no longer belongs to this drive")
    finally:
        win.CloseHandle(handle)
    return Path(volume + "\\")


def linux_path(drive):
    import json
    from .client import partition
    part = partition(drive)
    try:
        result = json.loads(subprocess.check_output(
            ["/usr/bin/findmnt", "-J", "-S", part, "-o", "SOURCE,TARGET,FSTYPE,FSROOT"]))
    except subprocess.CalledProcessError as error:
        raise ValueError("Mount BOOT first") from error
    sysfs = Path("/sys/class/block") / Path(part).name
    require(int((sysfs / "start").read_text()) * 512 == 2 * layout.MIB
            and int((sysfs / "size").read_text()) * 512 == layout.BOOT, "Stale BOOT partition mapping")
    row, = result["filesystems"]
    mount = Path(row["target"])
    require(row["source"] == part and row["fstype"] == "vfat" and row["fsroot"] == "/"
            and str(mount) in drive.mounts and mount.resolve() == mount and mount.is_mount()
            and mount.stat().st_dev == os.stat(part).st_rdev, "Expected the mounted FAT32 BOOT partition")
    return mount


def windows_letter(drive, root):
    from pectin_imager.flash.windows import volume_name
    letters = [p for p in drive.mounts if re.fullmatch(r"[a-zA-Z]:\\", p)]
    if not letters:
        return ""
    require(len(letters) == 1, "BOOT has multiple drive letters")
    letter, = letters
    require(volume_name(letter).casefold() == str(root).casefold(), "BOOT letter changed")
    return letter


def mount_windows(drive, root, unmount):
    letter = windows_letter(drive, root)
    mountvol = Path(os.environ["SystemRoot"]) / "System32/mountvol.exe"
    if unmount:
        require(letter, "BOOT has no drive letter")
        subprocess.run([mountvol, letter, "/D"], check=True)
        require(not windows_letter(targets.current(drive), root), "Cannot confirm letter removal")
        return ""
    if not letter:
        import ctypes
        mask = ctypes.windll.kernel32.GetLogicalDrives()
        require(mask, "Cannot list drive letters")
        letter = next((chr(65+i) + ":\\" for i in range(25, 3, -1) if not mask & (1 << i)), None)
        require(letter, "No free drive letter")
        subprocess.run([mountvol, letter, str(root)], check=True)
        require(windows_letter(targets.current(drive), root) == letter, "Cannot confirm mounted volume")
    return letter


@contextmanager
def opened(drive):
    require(sys.platform in ("win32", "linux"), "Use Windows or Linux for attached BOOT updates")
    drive = targets.current(drive)
    with open(targets.destination(drive), "rb", buffering=0) as image:
        if sys.platform == "win32":
            import msvcrt
            from pectin_imager.flash.windows import verify_handle
            verify_handle(msvcrt.get_osfhandle(image.fileno()), drive)
        else:
            require(stat.S_ISBLK(os.fstat(image.fileno()).st_mode)
                    and image.seek(0, os.SEEK_END) == drive.capacity, "Unexpected block device")
        parts = geometry(image, drive.capacity)
        path = windows_path if sys.platform == "win32" else linux_path
        root = path(drive)

        def refresh():
            current = targets.current(drive)
            require(path(current) == root and geometry(image, drive.capacity) == parts,
                    "Drive or BOOT mount changed")
            return current

        yield image, parts[2], root, refresh, drive
