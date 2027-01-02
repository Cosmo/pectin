"""No Mac or private input needed to test the Manager archive boundary."""
import hashlib
import plistlib
from pathlib import Path
import stat
import struct
import tempfile
import unittest
import zipfile

from engine.filesystem import manager
from pectin_imager import service


class ManagerArchiveTests(unittest.TestCase):
    def setUp(self):
        self.path = Path(self.enterContext(tempfile.TemporaryDirectory())) / "PectinManager.zip"

    def archive(self, *, cpu=0x0100000C, link=False, unexpected=False, signed=True):
        info = plistlib.dumps(dict(CFBundleIdentifier="io.github.vietnhatthai.pectin.manager",
                                    CFBundleExecutable="PectinManager", CFBundleVersion="4",
                                    CFBundleIconFile="Pectin.icns"))
        # These bytes only exercise the image builder's structural checks.
        macho = struct.pack("<12I", 0xfeedfacf, cpu, 0, 2, 1, 16, 0, 0, 0x1d if signed else 1, 16, 48, 16)
        exe = macho + bytes.fromhex("fade0cc0") + bytes(12)
        with zipfile.ZipFile(self.path, "w") as output:
            for name in manager.MEMBERS:
                item = zipfile.ZipInfo(name)
                item.create_system = 3
                item.external_attr = ((stat.S_IFLNK if link else stat.S_IFREG) | 0o755) << 16
                data = exe if name.endswith("MacOS/PectinManager") else info if name.endswith("Info.plist") else b"asset"
                output.writestr(item, data)
            if unexpected:
                output.writestr("../extra", b"no")
        digest = hashlib.sha256(self.path.read_bytes()).hexdigest()
        self.path.with_suffix(".zip.sha256").write_text(f"{digest}  {self.path.name}\n")
        return digest

    def test_manager_is_optional_and_pinned_on_review(self):
        output = self.path.with_name("test.img.xz")
        self.assertNotIn("manager", service.plan("build-image", output=output))
        digest = self.archive()
        selected = service.plan("build-image", output=output, manager=self.path)["manager"]
        self.assertEqual(selected["sha256"], digest)
        _, files = manager.read(self.path, digest)
        self.assertIn(manager.EXECUTABLE, files)
        self.assertTrue(all(path.startswith("Applications/PectinManager.app/Contents/") for path in files))
        with self.assertRaises(ValueError):
            manager.read(self.path, "0" * 64)
        with self.assertRaises(ValueError):
            service.plan("build-boot", manager=self.path)

    def test_reject_wrong_architecture_links_extra_files_and_missing_signature(self):
        for change in (dict(cpu=0x01000007), dict(link=True), dict(unexpected=True), dict(signed=False)):
            with self.subTest(change=change):
                self.archive(**change)
                with self.assertRaises(ValueError):
                    manager.read(self.path)

    def test_reject_changed_zip(self):
        self.archive()
        with self.path.open("ab") as f:
            f.write(b"changed")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            manager.read(self.path)
