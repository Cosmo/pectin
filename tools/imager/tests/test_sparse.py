"""Use regular temporary files only. Never request UAC or open a device."""
from dataclasses import replace
from io import BytesIO
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from threading import Event
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from pectin_imager import drives
from pectin_imager.flash import media, ranges, sparse, windows, win_helper
from recipes.tools.imager_prepare import layout
from test_flash import DISK, SIZE, fixture

MIB = layout.MIB
RUNS = ((2*MIB, 2*MIB + 512), (3*MIB, 3*MIB + 4096), (6*MIB, 6*MIB + 4096))


class SparseTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.path, self.data = fixture(self, self.folder)
        self.source = BytesIO(self.data)

    def test_preserve_gaps_clear_store_and_publish_primary_last(self):
        capacity = SIZE + 2*MIB
        selection = sparse.plan(self.source, capacity, RUNS)
        primary, backup = layout.map_for_drive(self.data[:2*MIB], capacity)
        self.assertEqual(selection.total, 2*MIB + sum(b-a for a, b in RUNS) + len(backup))
        events = []
        with (self.folder / "drive.bin").open("w+b") as f:
            f.write(b"X" * capacity)
            writes = []
            write = f.write

            def record(data):
                writes.append((f.tell(), len(data)))
                return write(data)

            with patch.object(f, "write", record), patch.object(sparse, "_sync", wraps=sparse._sync) as sync:
                receipt = sparse.transfer(self.source, f, selection, lambda *v: events.append(v), lambda: None)
                self.assertEqual(sync.call_count, 2)
            self.assertEqual(writes[-2:], [(capacity-len(backup), len(backup)), (0, 2*MIB)])
            self.assertEqual(sum(n for _, n in writes), selection.total)
            f.seek(0)
            actual = f.read()
        self.assertEqual(len(receipt), 64)
        self.assertEqual(actual[:2*MIB], primary.ljust(2*MIB, b"\0"))
        self.assertEqual(actual[-len(backup):], backup)
        self.assertEqual(actual[SIZE-len(backup):SIZE], b"X" * len(backup))
        self.assertEqual(actual[4*MIB:5*MIB], b"X" * MIB)
        for a, b in RUNS:
            self.assertEqual(actual[a:b], self.data[a:b])
        for phase in ("Writing", "Verifying"):
            values = [n for label, n in events if label == phase]
            self.assertEqual((values[0], values[-1]), (0, 100))
            self.assertEqual(values, sorted(set(values)))

    def test_corrupt_readback_and_short_io_stop(self):
        selection = sparse.plan(self.source, SIZE, RUNS)
        with (self.folder / "sample.bin").open("w+b") as f:
            def corrupt(label, value):
                if (label, value) == ("Verifying", 0):
                    f.seek(RUNS[0][0])
                    f.write(b"wrong")
            with self.assertRaisesRegex(ValueError, "mismatch"):
                sparse.transfer(self.source, f, selection, corrupt, lambda: None)
            with patch.object(f, "write", return_value=1), self.assertRaisesRegex(OSError, "Short write"):
                sparse.transfer(self.source, f, selection, lambda *_: None, lambda: None)
            with patch.object(f, "readinto", return_value=0), self.assertRaisesRegex(OSError, "Short read"):
                sparse.transfer(self.source, f, selection, lambda *_: None, lambda: None)

    def test_reject_invalid_maps_and_short_drive(self):
        for runs in (RUNS[1:], RUNS[::-1], RUNS + RUNS, ((0, 512),) + RUNS, RUNS + ((SIZE-512, SIZE),),
                     ((2*MIB, 2*MIB+1),) + RUNS[1:], ((2*MIB, 4*MIB),) + RUNS[1:]):
            with self.subTest(runs=runs), self.assertRaises(ValueError):
                sparse.plan(self.source, SIZE, runs)
        with self.assertRaises(ValueError):
            sparse.plan(self.source, SIZE - 512, RUNS)
        broken = BytesIO(self.data[:-1] + b"!")
        with self.assertRaisesRegex(ValueError, "backup GPT"):
            sparse.plan(broken, SIZE, RUNS)

    def test_aligned_runs_and_cached_tools_required(self):
        self.assertEqual(ranges.coalesce([(0, 512), (MIB, 2*MIB), (4*MIB, 5*MIB)]),
                         ((0, 2*MIB), (4*MIB, 5*MIB)))
        with self.assertRaises(ValueError):
            ranges.coalesce([(0, 4096), (512, 2048)])
        with self.assertRaisesRegex(ValueError, "cache"):
            ranges.discover(self.source, self.folder, self.folder, Event())

    def test_boot_includes_zero_clusters_and_refuses_damaged_tables(self):
        geometry = dict(spc=1, fat_sectors=1, data_start=3, cluster_bytes=512, clusters=3)
        bpb = dict(geometry, sectors=6, label="BOOT", type="FAT32", fats=2, reserved=1, root=2)
        files = {"cmdline.txt": b"root=PARTUUID=ABCD", "kernel_2712.img": b"kernel"}
        fat = SimpleNamespace(bpb=lambda *_: bpb, geometry=lambda _: geometry, RESERVED=1,
                              read_files=lambda *_: files)

        def boot(link, different=False):
            table = struct.pack("<IIIII", 0, 0, link, 0, 0x0fffffff).ljust(512, b"\0")
            stream = BytesIO(bytes(512) + table + (bytes(512) if different else table) + bytes(1536))
            return list(ranges.boot_ranges(fat, stream, 0, 3072, "abcd"))

        self.assertEqual(boot(0x0fffffff), [(0, 1536), (1536, 2048), (2560, 3072)])
        for bad in (0, 2, 3, 7):
            with self.assertRaises(ValueError):
                boot(bad)
        with self.assertRaisesRegex(ValueError, "disagree"):
            boot(4, True)
        files["cmdline.txt"] = b"root=PARTUUID=DIFFERENT"
        with self.assertRaisesRegex(ValueError, "identify"):
            boot(4)

    def test_checkpoint_rings_must_be_allocated(self):
        header = bytearray(4096)
        struct.pack_into("<Q", header, 40, 8)
        struct.pack_into("<IIQQ", header, 104, 2, 2, 1, 3)
        tool = SimpleNamespace(checksum=lambda _: bytes(8), allocated=lambda *_: [(0, 4*4096)])
        with self.assertRaisesRegex(ValueError, "checkpoint"):
            list(ranges.apfs_ranges(tool, BytesIO(header), 0, 8*4096, Event()))
        tool.allocated = lambda *_: [(0, 5*4096)]
        self.assertEqual(list(ranges.apfs_ranges(tool, BytesIO(header), 0, 8*4096, Event())), [(0, 5*4096)])
        cancelled = Event()
        cancelled.set()
        with self.assertRaises(InterruptedError):
            list(ranges.apfs_ranges(tool, BytesIO(header), 0, 8*4096, cancelled))

    def test_archive_only_stages_original_size(self):
        with patch.object(media, "_fit_drive", side_effect=AssertionError):
            image = media.check(self.path, SIZE + MIB, lambda _: None, Event(), scratch=self.folder, fit=False)
            self.assertEqual(image.capacity, SIZE)
            self.assertEqual(image.path.read_bytes(), self.data)
            self.assertEqual(media.check(image.path, SIZE + MIB, lambda _: None, Event(), fit=False), image)

    def test_windows_blocks_wrong_disk_length_sector_and_unknown_mounts(self):
        disk = replace(DISK, key="7")
        with self.assertRaises(ValueError):
            windows.volume_paths(("X:\\",))
        guid = "\\\\?\\Volume{12345678-1234-1234-1234-123456789012}\\"
        with patch.object(windows, "volume_name", return_value=guid):
            self.assertEqual(windows.volume_paths((guid, "X:\\", guid)), [guid[:-1]])
        with patch.object(windows, "volume_name", return_value="other"), self.assertRaises(ValueError):
            windows.volume_paths((guid, "X:\\"))
        for response in [[(7, 5, 0)], [(7, 7, 0), (SIZE+512,)], [(7, 7, 0), (SIZE,), (4096,)]]:
            with patch.object(windows, "control", side_effect=response), self.assertRaises(ValueError):
                windows.verify_handle(42, disk)

    @unittest.skipUnless(sys.platform == "win32", "Windows disk controls")
    def test_no_dismount_until_all_volumes_are_locked(self):
        import _winapi
        disk = replace(DISK, key="7")
        with patch.object(windows, "volume_paths", return_value=["a", "b"]), \
                patch.object(_winapi, "CreateFile", side_effect=[11, 22]), \
                patch.object(_winapi, "CloseHandle") as close, \
                patch.object(windows, "control", side_effect=[
                    (7, 7, 1), None, (7, 7, 2), OSError("in use")]) as control:
            with self.assertRaisesRegex(OSError, "in use"), windows.lock_volumes(disk):
                self.fail("Unexpected lock")
            self.assertEqual(close.call_count, 2)
            self.assertNotIn(windows.DISMOUNT_VOLUME, [c.args[1] for c in control.call_args_list])

    @unittest.skipUnless(sys.platform == "win32", "Windows disk controls")
    def test_media_change_before_writing(self):
        selection = sparse.plan(self.source, SIZE, RUNS)
        with (self.folder / "never-written.bin").open("w+b") as out, \
                patch.object(windows.targets, "current", return_value=DISK), \
                patch.object(windows, "open_target", return_value=out), \
                patch.object(windows, "verify_handle", return_value=(1,)), \
                patch.object(windows, "control", return_value=(2,)), \
                patch.object(sparse, "transfer") as transfer:
            with self.assertRaisesRegex(ValueError, "media"):
                windows.write_disk(self.source, DISK, selection, lambda *_: None)
            transfer.assert_not_called()

    @unittest.skipUnless(sys.platform == "win32", "Windows native file locks and pipe")
    def test_windows_non_elevated_helper_on_regular_file(self):
        from multiprocessing.reduction import duplicate

        image = media.check(self.path, SIZE, lambda _: None, Event(), scratch=self.folder, fit=False)
        disk = replace(DISK, capacity=SIZE + MIB)
        target = self.folder / "readback.bin"
        target.write_bytes(b"X" * disk.capacity)
        # Substitute the physical device entry point before invoking the helper.
        script = """
import sys
sys.path.append(sys.argv[1])
from pectin_imager import drives
from pectin_imager.flash import sparse, windows, win_helper
from recipes.tools.imager_prepare import layout
layout.MIN_DRIVE = drives.MIN_BYTES = 8 * layout.MIB
layout.BOOT = layout.ISC_SIZE = layout.MIB
def file_only(source, disk, selection, notify):
    with windows.open_target(sys.argv[2]) as out:
        return sparse.transfer(source, out, selection, notify, lambda: None)
windows.write_disk = file_only
sys.exit(win_helper.main(*sys.argv[3:]))
"""
        def launch(args):
            process = subprocess.Popen([sys.executable, "-IBS", "-c", script,
                                        Path(win_helper.__file__).parents[2], target, *args],
                                       creationflags=subprocess.CREATE_NO_WINDOW)
            self.addCleanup(process.wait, timeout=10)
            return duplicate(int(process._handle))

        events = []
        with windows.lock_source(image.path) as source, patch.object(win_helper, "launch", launch), \
                patch.object(drives, "scan", return_value=[disk]):
            with self.assertRaises(PermissionError):
                image.path.open("r+b")
            selection = sparse.plan(source, disk.capacity, RUNS)
            receipt = win_helper.flash(source, image, disk, selection, lambda *v: events.append(v))
        self.assertEqual(len(receipt), 64)
        self.assertEqual(events[-2:], [("Verifying", 100), ("Verified", 100)])
        data = target.read_bytes()
        self.assertEqual(data[:2*MIB], selection.primary)
        self.assertEqual(data[-len(selection.backup):], selection.backup)
        self.assertEqual(data[4*MIB:5*MIB], b"X" * MIB)
