"""Run from tools/manager with python3 -B -m unittest discover -s Tests."""
import io
from pathlib import Path
import tarfile
import tempfile
import unittest

import publish_ota as ota


class Publisher(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.files = {name: name.encode() for name in ota.payload.FILES}
        self.files["SHA256SUMS"] = ota.payload.checksums(self.files)

    def runtime(self, *, duplicate=False, build=ota.payload.BUILD):
        path = self.folder / "image.update.tar.gz"
        with tarfile.open(path, "w:gz") as archive:
            for name, data in self.files.items():
                member = tarfile.TarInfo(f"Pectin-Update-{build}/{name}")
                member.size = len(data)
                archive.addfile(member, io.BytesIO(data))
                if duplicate and name == ota.payload.KERNEL:
                    archive.addfile(member, io.BytesIO(data))
        digest = ota.sha(path.read_bytes())
        path.with_name(path.name + ".sha256").write_text(f"{digest}  {path.name}\n", encoding="utf-8")
        return path

    def test_installer_runtime(self):
        self.files["update.sh"] = b"never execute anything from the archive"
        path = self.runtime()
        self.assertEqual(ota.baseline(path), (self.files[ota.payload.KERNEL], self.files[ota.payload.DRIVER]))
        with path.open("ab") as handle:
            handle.write(b"x")
        with self.assertRaisesRegex(ValueError, "Archive SHA-256"):
            ota.baseline(path)

    def test_malformed_runtime(self):
        with self.assertRaisesRegex(ValueError, "Wrong Pectin Installer build"):
            ota.baseline(self.runtime(build="another"))
        with self.assertRaisesRegex(ValueError, "Unexpected baseline member"):
            ota.baseline(self.runtime(duplicate=True))
        self.files[ota.payload.DRIVER] = b"modified"
        with self.assertRaisesRegex(ValueError, "Runtime pair checksum"):
            ota.baseline(self.runtime())

    def test_recovery_name_binds_archive(self):
        path = self.folder / ("backup-" + "0" * 64 + ".recovery.zip")
        path.write_bytes(b"invalid")
        with self.assertRaisesRegex(ValueError, "Imager recovery checksum"):
            ota.baseline(path)
