"""Run from tools/manager with python3 -B -m unittest discover -s Tests."""
import io
import json
import zipfile
from unittest.mock import patch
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

    def test_signed_transition_includes_only_managed_payloads(self):
        pkg, payload = ota.pkg, ota.payload
        old = {name: b"\xd0\x0d\xfe\xed" + name.encode() for name in pkg.BASE}
        old[pkg.STUB] = b"\0" * 240 + bytes.fromhex("0b57fe5a") + b"Built : 21:15:46, Jan  1 2027\0"
        new = {**old, pkg.STUB: old[pkg.STUB] + b"target",
               **{n: b"\xd0\x0d\xfe\xed" + n.encode() for n in pkg.AUDIO}}
        resources = self.folder / "metal.zip"
        metal = {n: self.files[n] for n in payload.FILES if n != payload.KERNEL}
        with zipfile.ZipFile(resources, "w") as z:
            for n, data in metal.items():
                z.writestr(n, data)

        def package(name, files, version):
            kernel = name.encode()
            path = self.folder / (name + ".boot.zip")
            meta = dict(format=version, build=pkg.BUILD, kernel=pkg.sha(kernel), metal=pkg.hashes(metal),
                        firmware=pkg.hashes(files), tf_a_time=pkg.timestamp(files[pkg.STUB]), nvram=True)
            members = {pkg.KERNEL: kernel, pkg.METAL: metal[payload.DRIVER]}
            if version == pkg.V3:
                members.update({"boot/" + k: data for k, data in files.items()})
            data = pkg.pack(meta, members)
            path.write_bytes(data)
            path.with_name(path.name + ".sha256").write_text(f"{pkg.sha(data)}  {path.name}\n")
            return path

        previous = package("source", old, "Pectin-BOOT-2")
        update = package("target", new, pkg.V3)
        with patch.object(ota.paired, "validate") as validate:
            data, blobs = ota.prepare(previous, update, resources, "test")
            validate.assert_called_once()
            self.assertEqual(len(blobs), 15)
            signed = json.loads(data)
            self.assertEqual(signed["format"], "Pectin-OTA-2")
            self.assertEqual(signed["previousFirmware"], pkg.hashes(old))
            self.assertEqual(signed["previousStamp"], pkg.timestamp(old[pkg.STUB]))
            self.assertEqual(signed["firmware"], pkg.hashes(new))
            self.assertCountEqual([pkg.sha(b) for b in blobs[2:]], signed["firmware"].values())
            with self.assertRaisesRegex(ValueError, "known firmware"):
                ota.prepare(self.runtime(), update, resources, "test")
            legacy = package("legacy", old, "Pectin-BOOT-2")
            data, blobs = ota.prepare(previous, legacy, resources, "test")
            self.assertEqual(json.loads(data)["format"], "Pectin-OTA-1")
            self.assertEqual(len(blobs), 2)

    def test_recovery_name_binds_archive(self):
        path = self.folder / ("backup-" + "0" * 64 + ".recovery.zip")
        path.write_bytes(b"invalid")
        with self.assertRaisesRegex(ValueError, "Imager recovery checksum"):
            ota.baseline(path)
