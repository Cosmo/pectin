"""Translate only freshly enumerated, unambiguous physical disks into Imager targets."""
from pathlib import Path
import re
import sys

from .. import drives


def destination(drive):
    key = drive.key
    if sys.platform == "win32" and re.fullmatch(r"[0-9]+", key):
        return "\\\\.\\PhysicalDrive" + key
    if sys.platform == "darwin" and re.fullmatch(r"disk[0-9]+", key):
        return "/dev/" + key
    if sys.platform == "linux" and re.fullmatch(r"(sd[a-z]+|mmcblk[0-9]+|nvme[0-9]+n[0-9]+)", key):
        return "/dev/" + key
    raise ValueError("Select a whole external drive.")


def eligible(scanned):
    return [d for d in scanned if d.identity and sum(x.identity == d.identity for x in scanned) == 1]


def guard(drive, path, capacity=None):
    from .. import settings, source

    drives.size(drive.capacity)
    if not drive.identity:
        raise ValueError("Choose a uniquely identifiable writable drive.")
    if capacity is not None and drive.capacity < capacity:
        raise ValueError(f"The image needs at least {capacity:,} bytes. This drive has {drive.capacity:,}.")
    protected = (path, source.ROOT, settings.HOME, Path(sys.executable), Path.cwd(), Path.home(),
                 *settings.paths().values())
    for mount in drive.mounts:
        if not mount:
            continue
        if mount.startswith("\\\\?\\Volume{"):
            # Drive letters and mounted folders are listed separately by Get-Partition.
            if any(str(p).casefold().startswith(mount.casefold()) for p in protected):
                raise ValueError("Move the image and workspace off the destination drive.")
            continue
        base = Path(mount).resolve()
        if not Path(mount).is_absolute() or base == Path(base.anchor) and sys.platform != "win32":
            raise ValueError("Cannot safely identify the volumes on this drive.")
        for item in protected:
            if item.resolve().is_relative_to(base):
                raise ValueError("The drive contains the image, application or workspace. Choose a different drive.")
    return destination(drive)


def current(selected):
    matches = [d for d in eligible(drives.scan()) if d == selected]
    if len(matches) != 1:
        raise ValueError("Drive removed, changed or no longer writable. Select it again.")
    return matches[0]


def refresh(selected, path, capacity):
    return guard(current(selected), path, capacity)
