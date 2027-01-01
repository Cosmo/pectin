"""Read external drive metadata. No disk is opened for writing here."""
from dataclasses import dataclass, field
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys

from recipes.tools.imager_prepare.layout import MIN_DRIVE as MIN_BYTES


def size(value):
    text = str(value).strip().replace(",", "").replace(" ", "")
    if not text.isascii() or not text.isdecimal():
        raise ValueError("Enter the exact capacity in bytes.")
    n = int(text)
    if n < MIN_BYTES or n % 512:
        raise ValueError("Use a drive of at least 31 GB with a size divisible by 512 bytes.")
    return n


@dataclass(frozen=True)
class Drive:
    key: str
    name: str
    capacity: int
    identity: str = field(default="", repr=False)
    mounts: tuple = field(default=(), repr=False, compare=False)

    def __str__(self):
        return f"{self.key}   {self.name}   ·   {self.capacity / 1e9:.2f} GB   ({self.capacity:,} bytes)"


def fingerprint(*values):
    """Use fresh OS identifiers to bind a selection. Keep serial numbers out of logs."""
    parts = [str(v).strip() for v in values if v and str(v).strip(" \t\r\n0-{}")]
    return hashlib.sha256(json.dumps(parts).encode()).hexdigest() if parts else ""


def read(*cmd):
    flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    return subprocess.check_output(cmd, timeout=35, creationflags=flags, stderr=subprocess.PIPE)


def windows():
    ps = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    script = """$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new()
$disks = @(Get-Disk | Where-Object { $_.IsSystem -eq $false -and $_.IsBoot -eq $false -and
  $_.IsOffline -eq $false -and $_.BusType -in @('USB','SD','MMC','1394') } | ForEach-Object {
    $d = $_
    $parts = @()
    if ($d.NumberOfPartitions -gt 0) { $parts = @(Get-Partition -DiskNumber $d.Number) }
    [pscustomobject]@{Number=$d.Number; FriendlyName=$d.FriendlyName; Size=$d.Size
      LogicalSectorSize=$d.LogicalSectorSize; UniqueId=$d.UniqueId; Serial=$d.SerialNumber
      Guid=$d.Guid; Path=$d.Path; Mounts=@($parts | ForEach-Object {$_.AccessPaths} | Where-Object {$_})
      Safe=($d.IsReadOnly -eq $false -and $parts.Count -eq $d.NumberOfPartitions -and
            @($parts | Where-Object {$_.IsBoot -or $_.IsSystem}).Count -eq 0)}
})
ConvertTo-Json -InputObject $disks -Depth 4 -Compress"""
    for d in json.loads(read(ps, "-NoProfile", "-NonInteractive", "-Command", script)):
        stable = fingerprint(d.get("Serial"), d.get("UniqueId"), d.get("Guid"))
        token = fingerprint(stable, d.get("Path")) if stable and d.get("Safe") is True else ""
        yield d["Number"], d["FriendlyName"], d["Size"], d["LogicalSectorSize"], token, tuple(d.get("Mounts", ()))


def descendants(node):
    yield node
    for child in node.get("children", []):
        yield from descendants(child)


def linux():
    fields = "NAME,TYPE,SIZE,LOG-SEC,MODEL,RM,TRAN,MOUNTPOINTS,RO,SERIAL,WWN,PTUUID"
    items = json.loads(read("lsblk", "-Jb", "-o", fields))
    for d in items["blockdevices"]:
        key = d["name"]
        if d["type"] != "disk" or not (d["rm"] or d["tran"] in ("usb", "mmc")):
            continue
        if not re.fullmatch(r"(sd[a-z]+|mmcblk[0-9]+|nvme[0-9]+n[0-9]+)", key):
            continue
        mounts = tuple(m for item in descendants(d) for m in item.get("mountpoints") or [] if m)
        if any(p in mounts for p in ("/", "/boot", "/boot/efi", "/home", "/usr", "/var", "[SWAP]")):
            continue
        sysfs = Path("/sys/class/block") / key
        seq = sysfs / "diskseq"
        cid = sysfs / "device/cid"
        token = ""
        if d.get("ro") is False:
            token = fingerprint(d.get("wwn"), d.get("serial"), d.get("ptuuid"),
                                cid.read_text() if cid.is_file() else "", seq.read_text() if seq.is_file() else "")
        yield key, d.get("model") or key, d["size"], d["log-sec"], token, mounts


def macos():
    def diskutil(*args):
        return plistlib.loads(read("/usr/sbin/diskutil", *args))

    disks = diskutil("list", "-plist", "external", "physical")
    if not disks["WholeDisks"]:
        return
    # APFS mounts (including boot snapshots) live on a synthesized disk. The
    # external/physical list alone omits them, as does "diskutil apfs list".
    all_disks = diskutil("list", "-plist")["AllDisksAndPartitions"]
    media = plistlib.loads(read("/usr/sbin/ioreg", "-ar", "-c", "IOMedia", "-d", "1"))
    sessions = {d["BSD Name"]: d for d in media if d.get("Whole") and d.get("BSD Name")}
    for key in disks["WholeDisks"]:
        if not re.fullmatch(r"disk[0-9]+", key):
            continue
        d = diskutil("info", "-plist", key)
        if (d.get("Internal") is not False or not d.get("WholeDisk") or d.get("DeviceIdentifier") != key
                or d.get("VirtualOrPhysical") == "Virtual"):
            continue
        physical = next((item for item in all_disks if item["DeviceIdentifier"] == key), None)
        if not physical or physical["Size"] != d["TotalSize"]:
            continue
        volumes = [d, *physical.get("Partitions", [])]
        for container in all_disks:
            stores = container.get("APFSPhysicalStores", [])
            if any(store["DeviceIdentifier"].startswith(key + "s") for store in stores):
                volumes.extend(container.get("APFSVolumes", []))
        mounts = tuple(p["MountPoint"] for p in volumes if p.get("MountPoint"))
        if any(p == "/" or p.startswith("/System/Volumes/") for p in mounts):
            continue
        session = sessions.get(key, {})
        token = ""
        if (d.get("Writable") is True and session.get("Writable") is True
                and session.get("Size") == d["TotalSize"] and session.get("IORegistryEntryID")):
            token = fingerprint(session["IORegistryEntryID"], d.get("DeviceTreePath"))
        yield key, d["MediaName"], d["TotalSize"], d["DeviceBlockSize"], token, mounts


def candidates():
    if sys.platform == "win32":
        yield from windows()
    elif sys.platform == "linux":
        yield from linux()
    elif sys.platform == "darwin":
        yield from macos()


def scan():
    drives = []
    for key, name, count, sector, *metadata in candidates():
        if sector == 512 and count >= MIN_BYTES and count % 512 == 0:
            clean = "".join(c for c in str(name) if c.isprintable()).strip()[:60]
            drives.append(Drive(str(key), clean, count, *metadata))
    return drives
