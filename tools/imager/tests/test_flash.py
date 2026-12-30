"""Never open a device. The test writer copies only to a private regular file."""
from dataclasses import replace
import hashlib
import json
import lzma
from pathlib import Path
import plistlib
import struct
import subprocess
import sys
import tempfile
from threading import Event
import unittest
from unittest.mock import patch
from uuid import uuid4
from zlib import crc32

from pectin_imager import drives
from pectin_imager.flash import media, targets, writer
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


def inspect(path, built=None):
    return media.check(path, SIZE, lambda _: None, Event(), built)


class ImageTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.folder = Path(self.temp.name).resolve()
        self.path, self.data = fixture(self, self.folder)

    def test_import_and_build_use_uncompressed_digest(self):
        image = inspect(self.path)
        self.assertEqual(image.raw_sha256, hashlib.sha256(self.data).hexdigest())
        self.assertNotEqual(image.raw_sha256, image.file_sha256)
        receipt = media.built_image(self.path, SIZE, image.raw_sha256)
        with patch.object(lzma, "LZMADecompressor", side_effect=AssertionError):
            self.assertEqual(inspect(self.path, receipt), image)

    def test_wrong_capacity_or_backup_gpt(self):
        with self.assertRaisesRegex(ValueError, "requires"):
            media.check(self.path, SIZE - 512, lambda _: None, Event())
        pack(self.path, self.data[:-1] + b"\xff")
        with self.assertRaisesRegex(ValueError, "GPT"):
            inspect(self.path)

    def test_larger_drives_move_gpt_only_and_preserve_exports(self):
        raw = self.folder / "source.img"
        raw.write_bytes(self.data)
        raw.with_suffix(".img.sha256").write_text(f"{hashlib.sha256(self.data).hexdigest()}  {raw.name}\n")
        for path in (self.path, raw):
            original = path.read_bytes()
            for gap in (512, 5 * layout.MIB):
                with self.subTest(kind=path.suffix, gap=gap), tempfile.TemporaryDirectory() as tmp:
                    capacity = SIZE + gap
                    ticks = []
                    image = media.check(path, capacity, ticks.append, Event(), scratch=Path(tmp).resolve())
                    self.assertEqual(image.capacity, capacity)
                    self.assertEqual(image.unallocated, gap)
                    self.assertEqual(ticks, sorted(ticks))
                    self.assertEqual(ticks[-1], 100)
                    result = image.path.read_bytes()
                    self.assertEqual(len(result), capacity)
                    self.assertEqual(hashlib.sha256(result).hexdigest(), image.raw_sha256)
                    self.assertEqual(result[1024:SIZE-33*512], self.data[1024:-33*512])
                    self.assertEqual(result[SIZE-33*512:-33*512], bytes(gap))
                    self.assertEqual(result[-33*512:-512], self.data[-33*512:-512])
                    last = capacity // 512 - 1
                    self.assertEqual(struct.unpack_from("<I", result, 458)[0], last)
                    for block, here, there, entries in ((result[512:1024], 1, last, 2),
                                                        (result[-512:], last, 1, last-32)):
                        self.assertEqual(struct.unpack_from("<QQQQ", block, 24), (here, there, 34, last-33))
                        self.assertEqual(struct.unpack_from("<Q", block, 72)[0], entries)
                        header = bytearray(block[:92])
                        header[16:20] = bytes(4)
                        self.assertEqual(struct.unpack_from("<I", block, 16)[0], crc32(header))
                    self.assertEqual(path.read_bytes(), original)

    def test_partial_flash_cannot_skip_gpt_preparation(self):
        image = self.prepare_raw()
        larger = replace(DISK, capacity=SIZE+512)
        targets.guard(larger, self.path, SIZE)
        with self.assertRaisesRegex(ValueError, "GPT"):
            writer.flash(None, image, larger, lambda *_: None)
        with self.assertRaisesRegex(ValueError, "at least"):
            targets.guard(DISK, self.path, SIZE+512)

    def test_wrong_checksum_trailing_data_and_cancellation(self):
        stop = Event()
        stop.set()
        with self.assertRaises(InterruptedError):
            media.check(self.path, SIZE, lambda _: None, stop)
        sidecar = Path(str(self.path) + ".sha256")
        sidecar.write_text("0" * 64 + "  " + self.path.name)
        with self.assertRaisesRegex(ValueError, "mismatch"):
            inspect(self.path)
        packed = self.path.read_bytes() + b"trailing"
        self.path.write_bytes(packed)
        sidecar.write_text(hashlib.sha256(packed).hexdigest() + "  " + self.path.name)
        with self.assertRaisesRegex(ValueError, "trailing"):
            inspect(self.path)

    def prepare_raw(self):
        return media.check(self.path, SIZE, lambda _: None, Event(), scratch=self.folder)

    def test_xz_stages_exact_raw_bytes_and_checks_both_gpts(self):
        image = self.prepare_raw()
        self.assertEqual(image.path.read_bytes(), self.data)
        self.assertEqual(inspect(image.path), image)
        broken = self.data[:-1] + b"\xff"
        image.path.write_bytes(broken)
        Path(str(image.path) + ".sha256").write_text(hashlib.sha256(broken).hexdigest() + "  " + image.path.name)
        with self.assertRaisesRegex(ValueError, "GPT"):
            inspect(image.path)

    def test_pass_speed_uses_raw_capacity_and_ignores_wait_for_access(self):
        self.assertEqual(writer.statistics(250_000_000_000, 25, 5, 100),
                         "62.50 / 250.00 GB    ~500.0 MB/s    6:15 left")
        self.assertNotIn("MB/s", writer.statistics(250_000_000_000, 25, 25, 0))
        self.assertNotIn("left", writer.statistics(250_000_000_000, 100, 0, 100))

    def test_swapped_disk_never_starts_writer(self):
        image = self.prepare_raw()
        engine = writer.Writer(Path("dummy"))
        with patch.object(writer, "locate", return_value=engine), \
                patch.object(subprocess, "Popen", side_effect=AssertionError):
            for replacement in ([], [replace(DISK, identity="other")], [replace(DISK, capacity=SIZE + 512)],
                                [replace(DISK, name="other")], [replace(DISK, identity="")], [DISK, DISK]):
                with self.subTest(replacement=replacement), patch.object(drives, "scan", return_value=replacement):
                    with self.assertRaises(ValueError):
                        writer.flash(engine, image, DISK, lambda *_: None)

    def test_same_volume_or_changed_image(self):
        with self.assertRaises(ValueError):
            targets.guard(replace(DISK, mounts=(str(self.folder),)), self.path)
        image = inspect(self.path)
        self.path.write_bytes(b"replaced")
        with self.assertRaisesRegex(ValueError, "changed"):
            image.recheck()

    def test_native_subprocess_round_trip_to_regular_file_only(self):
        image = self.prepare_raw()
        script = self.folder / "mock_cli.py"
        destination = self.folder / "readback.bin"
        script.write_text("""
from pathlib import Path
import hashlib, lzma, sys, time
assert len(sys.argv) == 6 and sys.argv[2] == "--sha256"
stream = open("CONOUT$", "w") if sys.platform == "win32" else sys.stdout
def emit(message):
    end = "\\r" if "%" in message else "\\n"
    print(message, end=end, file=stream, flush=True)
    time.sleep(0.25)
emit("Writing: [->   ] 25 %")
# Ignore the device argument. Only touch the temporary regular file.
assert sys.argv[4].endswith(".img")
payload = Path(sys.argv[4]).read_bytes()
target = Path(sys.argv[1])
assert target.name == "readback.bin"
target.write_bytes(payload)
emit("Verifying: [---> ] 70 %")
assert hashlib.sha256(target.read_bytes()).hexdigest() == sys.argv[3]
emit("\\x1b[0KWrite successful.")
""")
        engine = writer.Writer(Path(sys.executable), ("-I", str(script), str(destination)))
        events = []
        with patch.object(writer, "locate", return_value=engine), patch.object(drives, "scan", return_value=[DISK]):
            writer.flash(engine, image, DISK, lambda *v: events.append(v))
        self.assertIn(("Writing", 25), events)
        self.assertIn(("Verifying", 70), events)
        self.assertEqual(events[-1], ("Verified", 100))
        self.assertEqual(destination.read_bytes(), self.data)

    def test_failed_or_unconfirmed_write_never_reports_success(self):
        image = self.prepare_raw()
        engine = writer.Writer(Path("mock"))
        with patch.object(writer, "locate", return_value=engine), patch.object(drives, "scan", return_value=[DISK]):
            for code, output in [(1, ["Error: Verification failed"]), (0, []), (0, ["Write successful."]),
                                 (1, ["Verifying: [>  ] 30 %", "Write successful."])]:
                with patch.object(subprocess, "Popen") as popen:
                    proc = popen.return_value.__enter__.return_value
                    proc.stdout = output
                    proc.wait.return_value = code
                    with self.assertRaisesRegex(ValueError, "did not confirm"):
                        writer.flash(engine, image, DISK, lambda *_: None)
                    args = popen.call_args.args[0]
                    self.assertEqual(args[-4:], ["--sha256", image.raw_sha256, str(image.path),
                                                 targets.destination(DISK)])
                    self.assertNotIn("--disable-verify", args)
                    self.assertNotIn("--enable-writing-system-drives", args)
                    popen.assert_called_once()


class DiskTests(unittest.TestCase):
    def test_modified_imager_cannot_start(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = Path(tmp) / "imager"
            app.write_bytes(b"official fixture")
            digest = hashlib.sha256(app.read_bytes()).hexdigest()
            writer.check_binary(app, digest)
            app.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "Unrecognized"):
                writer.check_binary(app, digest)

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
