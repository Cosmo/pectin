"""Never open a device. The test writer copies only to a private regular file."""
from dataclasses import replace
import hashlib
import json
import lzma
from pathlib import Path
import plistlib
import sys
import tempfile
from threading import Event
import unittest
from unittest.mock import patch
from uuid import uuid4

from pectin_imager import drives
from pectin_imager.flash import media, sparse, targets
from recipes.tools.imager_prepare import layout

SIZE = 8 * layout.MIB
DEVICE = {"win32": "991", "linux": "sdzzz", "darwin": "disk991"}.get(sys.platform, "991")
DISK = drives.Drive(DEVICE, "Synthetic card", SIZE, "test-id")


def fixture(case, folder):
    """Tiny GPT fixture with production validation and test-only partition sizes."""
    case.enterContext(patch.multiple(layout, MIN_DRIVE=SIZE, BOOT=layout.MIB, ISC_SIZE=layout.MIB))
    case.enterContext(patch.object(drives, "MIN_BYTES", SIZE))
    front, back, parts = layout.partition_map(SIZE, uuid4())
    raw = bytearray(front.ljust(SIZE - len(back), b"\0") + back)
    boot = parts[1][2]
    raw[boot + 82:boot + 90] = b"FAT32   "
    raw[boot + 510:boot + 512] = b"\x55\xaa"
    for _, _, start, _, _ in parts[2:]:
        raw[start + 32:start + 40] = b"NXSB\0\x10\0\0"
    data = bytes(raw)
    path = folder / "Test card.img.xz"
    pack(path, data)
    return path, data


def pack(path, data):
    archive = lzma.compress(data, preset=0)
    path.write_bytes(archive)
    checksum = hashlib.sha256(archive).hexdigest()
    Path(str(path) + ".sha256").write_text(f"{checksum}  {path.name}\n")


class ImageTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.folder = Path(self.temp.name).resolve()
        self.path, self.data = fixture(self, self.folder)

    def prepare_raw(self, built=None):
        return media.stage(media.select(self.path, built), SIZE, self.folder, lambda _: None, Event())

    def test_unpack_once_without_reading_back_or_hashing(self):
        receipt = media.built_image(self.path, SIZE, hashlib.sha256(self.data).hexdigest())
        Path(str(self.path) + ".sha256").unlink()
        opened = []
        original = Path.open

        def track(path, mode, *args, **kwargs):
            opened.append((path, mode))
            return original(path, mode, *args, **kwargs)

        with patch.object(Path, "open", track), patch.object(hashlib, "sha256", side_effect=AssertionError), \
                patch.object(lzma, "LZMADecompressor", wraps=lzma.LZMADecompressor) as decoder:
            image = self.prepare_raw(receipt)
        self.assertEqual(decoder.call_count, 1)
        self.assertEqual(opened, [(self.path, "rb"), (image.path, "xb")])
        self.assertEqual(image.path.read_bytes(), self.data)
        self.assertFalse(Path(str(image.path) + ".sha256").exists())

    def test_matching_raw_image_does_not_scan_data(self):
        raw = self.folder / "source.img"
        raw.write_bytes(self.data)
        with patch.object(Path, "open", side_effect=AssertionError):
            image = media.stage(media.select(raw), SIZE, self.folder, lambda _: None, Event())
        self.assertEqual(image.path, raw)

    def test_wrong_capacity_or_backup_gpt(self):
        with tempfile.TemporaryDirectory() as tmp, self.assertRaisesRegex(ValueError, "requires"):
            media.stage(media.select(self.path), SIZE - 512, Path(tmp), lambda _: None, Event())
        pack(self.path, self.data[:-1] + b"\xff")
        image = self.prepare_raw()
        with image.path.open("rb") as stream, self.assertRaisesRegex(ValueError, "backup GPT"):
            sparse.plan(stream, SIZE, ())

    def test_larger_drive_requires_a_private_fitted_copy(self):
        for path in (self.path, self.folder / "source.img"):
            if path.suffix == ".img":
                path.write_bytes(self.data)
                path.with_suffix(".img.sha256").write_text(f"{hashlib.sha256(self.data).hexdigest()}  {path.name}\n")
            original = path.read_bytes()
            with tempfile.TemporaryDirectory() as tmp:
                image = media.stage(media.select(path), SIZE + 512, Path(tmp), lambda _: None, Event())
                self.assertNotEqual(image.path, path)
                self.assertEqual(image.path.read_bytes(), self.data)
                with image.path.open("rb") as f, self.assertRaisesRegex(ValueError, "exact drive"):
                    sparse.plan(f, SIZE + 512, ())
            self.assertEqual(path.read_bytes(), original)
        with self.assertRaisesRegex(ValueError, "at least"):
            targets.guard(DISK, self.path, SIZE+512)

    def test_truncated_trailing_and_corrupt_xz_stop_preparation(self):
        original = self.path.read_bytes()
        for sample in (original[:-1], original + b"trailing", b"invalid archive"):
            with self.subTest(length=len(sample)), tempfile.TemporaryDirectory() as tmp:
                self.path.write_bytes(sample)
                with self.assertRaises((ValueError, lzma.LZMAError)):
                    media.stage(media.select(self.path), SIZE, Path(tmp), lambda _: None, Event())

    def test_cancel_before_unpacking(self):
        stop = Event()
        stop.set()
        with self.assertRaises(InterruptedError):
            media.stage(media.select(self.path), SIZE, self.folder, lambda _: None, stop)

    def test_pass_speed_uses_raw_capacity_and_ignores_wait_for_access(self):
        self.assertEqual(sparse.statistics(250_000_000_000, 25, 5, 100),
                         "62.50 / 250.00 GB    ~500.0 MB/s    6:15 left")
        self.assertNotIn("MB/s", sparse.statistics(250_000_000_000, 25, 25, 0))
        self.assertNotIn("left", sparse.statistics(250_000_000_000, 100, 0, 100))

    def test_swapped_disk_never_starts_writer(self):
        image = self.prepare_raw()
        for replacement in ([], [replace(DISK, identity="other")], [replace(DISK, capacity=SIZE + 512)],
                            [replace(DISK, name="other")], [replace(DISK, identity="")], [DISK, DISK]):
            with self.subTest(replacement=replacement), patch.object(drives, "scan", return_value=replacement):
                with self.assertRaises(ValueError):
                    targets.refresh(DISK, image.path, SIZE)

    def test_same_volume_or_changed_image(self):
        with self.assertRaises(ValueError):
            targets.guard(replace(DISK, mounts=(str(self.folder),)), self.path)
        image = media.select(self.path)
        self.path.write_bytes(b"replaced")
        with self.assertRaisesRegex(ValueError, "changed"):
            image.recheck()


class DiskTests(unittest.TestCase):
    def test_paths_are_whole_devices(self):
        for system, key, expected in [("win32", "3", r"\\.\PhysicalDrive3"), ("darwin", "disk2", "/dev/disk2"),
                                      ("linux", "sdb", "/dev/sdb"), ("linux", "mmcblk0", "/dev/mmcblk0")]:
            with patch("sys.platform", system):
                self.assertEqual(targets.destination(replace(DISK, key=key)), expected)
                for bad in ("sdb1", "/tmp/a", "disk0s2", "C:", "--quiet"):
                    with self.assertRaises(ValueError):
                        targets.destination(replace(DISK, key=bad))

    def test_linux_removal_and_system_filter(self):
        ext = dict(name="sdb", type="disk", rm=True, size=62_000_000_000, serial="test", ro=False, **{"log-sec": 512})
        listing = [ext, dict(ext, name="sdc", ro=True), dict(ext, name="sdd", children=[{"mountpoints": ["/"]}])]
        with patch("sys.platform", "linux"), patch.object(drives, "read", return_value=json.dumps({"blockdevices": listing})):
            self.assertEqual([d.key for d in targets.eligible(drives.scan())], ["sdb"])

    def test_macos_apfs_mounts_and_media_identity(self):
        physical = dict(DeviceIdentifier="disk3", Size=62_000_000_000)
        external = {"WholeDisks": ["disk3"], "AllDisksAndPartitions": [physical]}
        container = {"DeviceIdentifier": "disk4", "APFSPhysicalStores": [{"DeviceIdentifier": "disk3s2"}]}
        listing = {"AllDisksAndPartitions": [physical, container]}
        info = dict(Internal=False, WholeDisk=True, DeviceIdentifier="disk3", VirtualOrPhysical="Physical",
                    Writable=True, MediaName="SD", TotalSize=physical["Size"], DeviceBlockSize=512)

        def scan(mount, number):
            container["APFSVolumes"] = [{"MountPoint": mount}]
            media = [{"BSD Name": "disk3", "Whole": True, "Size": physical["Size"],
                      "Writable": True, "IORegistryEntryID": number}]
            replies = [plistlib.dumps(d) for d in (external, listing, media, info)]
            with patch("sys.platform", "darwin"), patch.object(drives, "read", side_effect=replies):
                return targets.eligible(drives.scan())

        self.assertEqual(scan("/System/Volumes/Data", 1), [])
        self.assertEqual(scan("/", 1), [])
        self.assertEqual(scan("/Volumes/Card", 0), [])
        self.assertEqual(scan("/Volumes/Card", 1)[0].mounts, ("/Volumes/Card",))
        self.assertNotEqual(scan("/Volumes/Card", 1), scan("/Volumes/Card", 2))

    def test_windows_skips_unidentified_unsafe_and_non_512_disks(self):
        good = dict(Number=5, FriendlyName="USB Card", Size=62_000_000_000, UniqueId="card",
                    LogicalSectorSize=512, Safe=True, Mounts=["G:\\"])
        disks = [good, dict(good, Number=6, Safe=False), dict(good, Number=7, LogicalSectorSize=4096),
                 dict(good, Number=8, UniqueId="", Guid="{00000000-0000-0000-0000-000000000000}")]
        with patch("sys.platform", "win32"), patch.dict("os.environ", SystemRoot="C:\\Windows"), \
                patch.object(drives, "read", return_value=json.dumps(disks)):
            scanned = targets.eligible(drives.scan())
        self.assertEqual([disk.key for disk in scanned], ["5"])
        self.assertEqual(scanned[0].mounts, ("G:\\",))
