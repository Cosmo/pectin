from hashlib import sha256
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import Mock, patch

from engine.core import temporary
from pectin_imager import source


class ProfileTests(unittest.TestCase):
    def test_local_profile(self):
        profile = source.profile()
        self.assertEqual(profile["apple_build"], "26B131")
        self.assertEqual(set(profile["source"]), {"profile", "profile_sha256"})

    def test_reject_unreviewed_origin_and_branch(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(source, "PROFILE", Path(tmp) / "profile.json"):
            for field, value in [("url", "file:///other"), ("commit", "main"), ("tree", "623e4d1"),
                                 ("files_sha256", "x" * 64)]:
                metadata = json.loads((source.ROOT / "profiles/26B131.json").read_bytes())
                metadata["source"][field] = value
                source.PROFILE.write_text(json.dumps(metadata))
                with self.subTest(field=field), self.assertRaises(ValueError):
                    source.profile()

    def test_native_source_cannot_be_overridden(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for folder in ("upstream", "recipes"):
                (root / folder).mkdir()
                (root / folder / "driver.cpp").touch()
            with patch.object(source, "ROOT", root), self.assertRaises(ValueError):
                source.assemble(root / "upstream", {})


class CheckoutTests(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.repo = self.home / "Pectin"
        self.scratch = self.repo / "tools/imager/build/tmp"
        self.cache = self.home / "sources"
        self.pin = source.profile()
        self.apple = self.repo / self.pin["source"]["profile"]
        self.apple.parent.mkdir(parents=True)
        self.apple.write_bytes(b"{}\r\n")
        self.pin["source"]["profile_sha256"] = sha256(b"{}\n").hexdigest()
        self.driver = self.repo / "drivers/local.cpp"
        self.driver.parent.mkdir()
        self.driver.write_bytes(b"first")
        self.enterContext(patch.object(source, "REPOSITORY", self.repo))
        self.enterContext(patch.object(source, "SOURCE_PATHS", ("drivers", "tools")))
        self.enterContext(patch.object(source, "profile", return_value=self.pin))
        self.enterContext(patch.object(source, "git", side_effect=AssertionError("unexpected Git command")))
        self.enterContext(patch.object(source, "acquire", side_effect=AssertionError("unexpected download")))

    def test_retry_only_temporary_directory_sharing_violations(self):
        temp = Mock()
        busy = PermissionError("locked")
        busy.winerror = 32
        temp.cleanup.side_effect = [busy, None]
        with patch.object(temporary.time, "sleep") as sleep:
            temporary.cleanup(temp)
            sleep.assert_called_once()
        temp.cleanup.side_effect = PermissionError("access denied")
        with self.assertRaisesRegex(PermissionError, "access denied"):
            temporary.cleanup(temp)

    def test_working_files_only(self):
        (self.repo / "drivers/new.h").write_bytes(b"new")
        self.driver.write_bytes(b"edited\r\n")
        with source.sandbox(self.scratch, self.cache) as tree:
            self.assertFalse((tree / "tools/imager").exists())
            self.assertTrue((tree / "tools/installer/worker.py").is_file())
            self.assertEqual((tree / "drivers/new.h").read_bytes(), b"new")
            self.assertEqual((tree / "drivers/local.cpp").read_bytes(), b"edited\n")
            (tree / "drivers/local.cpp").write_bytes(b"generated")
        self.assertEqual(self.driver.read_bytes(), b"edited\r\n")
        self.assertFalse(self.cache.exists())
        self.assertEqual(list(self.scratch.iterdir()), [])

    def test_no_remote_fallback_on_incompatible_profile(self):
        self.apple.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "26B131"):
            with source.sandbox(self.scratch, self.cache):
                self.fail("unexpected build")
        self.assertFalse(self.cache.exists())

    def test_local_outputs_need_no_revision(self):
        from pectin_imager import service
        path = service.suggest("build-image", self.home, raw=True)
        self.assertEqual(path.name, "Pectin-26B131.img")
        path.touch()
        self.assertEqual(service.suggest("build-image", self.home, raw=True).name, "Pectin-26B131-1.img")


@unittest.skipUnless(shutil.which("git"), "Git required for export tests")
class LocalGitTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.repo = self.path / "test"
        self.repo.mkdir()
        git = lambda *args: source.git(self.repo, *args)
        git("init", "--quiet", "--template=")
        metadata = source.profile()
        pin = metadata["source"]
        path = self.repo / pin["profile"]
        path.parent.mkdir(parents=True)
        path.write_bytes(b"{}")
        (self.repo / "runtime.c").write_bytes(b"original")
        git("add", ".")
        git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "Fixture")
        pin.update(commit=git("rev-parse", "HEAD"), tree=git("rev-parse", "HEAD^{tree}"),
                   profile_sha256=sha256(b"{}").hexdigest())
        pin["files_sha256"] = source.export(self.repo, pin, self.path / "copy")
        self.pin = pin

    def test_cache_tree_must_match(self):
        source.validate(self.repo, self.pin)
        with self.assertRaises(ValueError):
            source.validate(self.repo, dict(self.pin, tree="a" * 40))
