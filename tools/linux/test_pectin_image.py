"""Offline regression tests, no IPSW, runtime, mounts or privileges required."""

import plistlib
import tempfile
import unittest
import uuid
from pathlib import Path
from unittest.mock import patch

import pectin_image as pi

SIZE = 120034123776


class ImageTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)

    def test_driver_roundtrip(self):
        data = pi.TreePath(pi.File(pi.IFDIR | 0o755))
        pi.update_preferences(data, pi.WINDOW, "Existing", 12)
        bundle = self.tmp / "test.bundle"
        binary = bundle / pi.BINARY
        binary.parent.mkdir(parents=True)
        binary.write_bytes(b"example payload")
        pi.provision(data, bundle)
        with tempfile.TemporaryFile(buffering=0) as f:
            f.truncate(2 * pi.GIB)
            w = pi.aw.ContainerWriter(f, 0, 2 * pi.GIB // pi.BLOCK)
            w.volume("Data", pi.aw.DATA, data.file())
            w.finish()
            w.read_back()
            tree = pi.TreePath(pi.load(pi.Container(f).volumes[0]))
            self.assertEqual(
                plistlib.loads((tree / pi.WINDOW).read_bytes()),
                {"Existing": 12, "CAEnableIOSurfaceCompression": False},
            )
            self.assertTrue(plistlib.loads((tree / pi.LOGIN).read_bytes())["SHOWFULLNAME"])
            path = pi.CORE / pi.METAL.name / pi.BINARY
            self.assertEqual((tree / path).read_bytes(), binary.read_bytes())
            self.assertTrue((tree / path).file().mode & 0o111)
            link = tree / pi.METAL / pi.BINARY
            self.assertTrue(link.is_symlink())
            self.assertEqual(link.file().xattrs[pi.LINK][0], 6)
            self.assertEqual(link.file().xattrs[pi.LINK][1], f"/{path}\0".encode())
            self.assertFalse((tree / "private/var/db/.AppleSetupDone").exists())

    def test_fat_includes_overlays_and_correct_root(self):
        root = uuid.uuid4()
        boot = pi.layout.partition_map(SIZE, root)[2][1]
        firmware = self.tmp / "fw"
        (firmware / "overlays").mkdir(parents=True)
        for name in ["config.txt", "armstub8-2712.bin", *pi.DEVICE_TREES]:
            (firmware / name).write_bytes(name.encode())
        with (self.tmp / "disk").open("x+b", buffering=0) as f, patch.object(pi, "WORK", self.tmp):
            f.truncate(SIZE)
            pi.write_boot(f, boot, root, firmware, True)

            def contents(name):
                return pi.subprocess.check_output(["mtype", "-i", f"{f.name}@@{boot[2]}", "::" + name])

            self.assertIn(f"root=PARTUUID={str(root).upper()}".encode(), contents("cmdline.txt"))
            self.assertIn(b"Do not boot", contents("INCOMPLETE.txt"))
            self.assertEqual(contents("overlays/dwc2.dtbo"), b"overlays/dwc2.dtbo")
            self.assertEqual(contents("nvram.bin"), pi.layout.empty_banks())

    def test_isc(self):
        isc = pi.layout.partition_map(SIZE, uuid.uuid4())[2][3]
        with tempfile.TemporaryFile(buffering=0) as f:
            f.truncate(SIZE)
            pi.lb.write_isc(f, {"first_lba": isc[2] // 512, "last_lba": isc[3] // 512 - 1})
            pi.check_container(f, isc, {pi.aw.PREBOOT, pi.aw.XART, pi.aw.HARDWARE})
            self.assertEqual(f.seek(0, 2), SIZE)

    def test_never_overwrite_existing_output(self):
        target = self.tmp / "old.incomplete"
        target.write_bytes(b"saved")
        for path in [target, self.tmp / "link.incomplete"]:
            if path != target:
                path.symlink_to(target)
            with self.assertRaisesRegex(ValueError, "already exists"):
                pi.build(path, SIZE)
        self.assertEqual(target.read_bytes(), b"saved")

    def test_no_runtime_no_final_image(self):
        with self.assertRaisesRegex(ValueError, "incomplete"):
            pi.build(self.tmp / "bad.img", SIZE)

    def test_invalid_receipt(self):
        (self.tmp / "installer.json").write_bytes(b"{}")
        with self.assertRaisesRegex(ValueError, "receipt mismatch"):
            pi.check_runtime(self.tmp)

    def test_wrong_release(self):
        with self.assertRaisesRegex(ValueError, "manifest"):
            pi.check_release(b"malformed")

    def test_small_partition(self):
        with self.assertRaises(ValueError):
            pi.layout.partition_map(30_000_000_000, uuid.uuid4())


if __name__ == "__main__":
    unittest.main()
