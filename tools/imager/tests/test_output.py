"""Publishing a rebuild must preserve the last verified image on errors."""
import hashlib
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from pectin_imager import output, service, settings
from test_flash import pack


class OutputTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.enterContext(patch.multiple(settings, HOME=self.folder, CONFIG=self.folder / "config.json"))
        self.path = service.suggest("build-image", self.folder)
        self.checksum = self.path.with_name(self.path.name + ".sha256")

    def publish(self, content):
        options = service.plan("build-image", output=self.path)
        with output.destination(options) as job:
            self.assertNotIn("previous", job)
            staged = Path(job["output"])
            self.assertEqual(staged.name, self.path.name)
            self.assertNotEqual(staged, self.path)
            pack(staged, content)

    def test_success_reuses_name_and_leaves_only_the_pair(self):
        self.publish(b"first image")
        first = self.path.read_bytes()
        self.publish(b"second image")
        self.assertNotEqual(self.path.read_bytes(), first)
        self.assertEqual(set(self.folder.iterdir()), {self.path, self.checksum})
        self.assertEqual(output.previous(self.path)[2], self.checksum.read_text()[:64])

    def test_service_returns_the_published_image_after_a_rebuild(self):
        self.publish(b"old")
        plan = service.plan("build-image", output=self.path)
        tree = self.folder / "sandbox"
        tree.mkdir()
        content = b"complete"
        digest = hashlib.sha256(content).hexdigest()
        with patch.object(service.source, "sandbox") as sandbox, patch.object(service.subprocess, "Popen") as popen:
            sandbox.return_value.__enter__.return_value = tree
            worker = popen.return_value.__enter__.return_value
            worker.stdout = []

            def complete():
                job = json.loads(worker.stdin.write.call_args.args[0])
                pack(Path(job["output"]), content)
                (tree / "verified-image.sha256").write_text(digest)
                return 0

            worker.wait.side_effect = complete
            image = service.execute(plan, emit=lambda _: None)
            image.recheck()
            self.assertEqual(image.path, self.path)
            self.assertEqual(image.raw_sha256, digest)
            self.assertFalse(list(self.folder.glob(".build-*")))
            self.assertFalse(list(self.folder.glob("*.bin*")))

    def test_failed_build_and_changed_destinations(self):
        self.publish(b"first image")
        original = self.path.read_bytes()
        options = service.plan("build-image", output=self.path)
        with self.assertRaisesRegex(ValueError, "stopped"), output.destination(options) as job:
            pack(Path(job["output"]), b"aborted")
            raise ValueError("stopped")
        self.assertEqual(self.path.read_bytes(), original)
        with self.assertRaisesRegex(ValueError, "changed"), output.destination(options) as job:
            pack(Path(job["output"]), b"superseded")
            pack(self.path, b"concurrent build")
            newer = self.path.read_bytes()
        self.assertEqual(self.path.read_bytes(), newer)

    def test_rollback_on_failed_checksum_rename(self):
        self.publish(b"first image")
        original = self.path.read_bytes(), self.checksum.read_bytes()
        rename = os.replace

        def replace(source, target):
            if target == self.checksum:
                raise PermissionError("busy")
            rename(source, target)

        with patch.object(os, "replace", side_effect=replace), self.assertRaises(PermissionError):
            self.publish(b"second image")
        self.assertEqual((self.path.read_bytes(), self.checksum.read_bytes()), original)
        self.assertEqual(set(self.folder.iterdir()), {self.path, self.checksum})
