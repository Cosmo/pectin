"""Custom sources stay separate from the pinned profile and never execute at preview."""
from contextlib import redirect_stdout
from dataclasses import replace
from io import BytesIO, StringIO
import json
from pathlib import Path, PurePosixPath
import shutil
import tempfile
import unittest
from unittest.mock import patch

from pectin_imager import cli, revisions, service, settings, source

LINK = "https://github.com/example/pectin"
SHA = "b" * 40
REVIEWED = revisions.Revision("example/pectin", "refs/pull/17/head", SHA, "c" * 40, "d" * 64)


class SelectorTests(unittest.TestCase):
    def test_supported_selectors(self):
        for path, ref, selector in [
            ("", "", "HEAD"), (".git/", "main", "refs/heads/main"), ("", "ABCDEF1", "abcdef1"),
            ("/pull/17", "", "refs/pull/17/head"), ("/pull/17/files?view=unified", "", "refs/pull/17/head"),
            ("/pull/17/commits/" + SHA, "", SHA),
            ("/tree/test/graphics", "", "refs/heads/test/graphics"), ("/commit/" + SHA, "", SHA),
        ]:
            with self.subTest(path=path):
                self.assertEqual(revisions.parse(LINK + path, ref), ("example/pectin", selector))
        self.assertEqual(revisions.parse("623e4d1"), ("Cosmo/pectin", "623e4d1"))

    def test_malformed_links_and_ambiguous_refs(self):
        bad = ["", "http://github.com/a/b", "file:///repo", "git@github.com:a/b", "--upload-pack=x",
               "https://github.com@other.site/a/b", "https://github.com.example/a/b", LINK + "/pull/3/merge",
               LINK + "/issues/1", LINK + "/commit/main", LINK + "/tree/a/../b", LINK + "/tree/a%20b",
               LINK + "/pull/-1", LINK + "/pull/0", LINK + "/tree/a~1", LINK + "/tree/a:other"]
        for link in bad:
            with self.subTest(link=link), self.assertRaises(ValueError):
                revisions.parse(link)
        for link, ref in [(LINK + "/pull/17", "main"), (SHA, "main"), (LINK, "-u"), (LINK, "a..b")]:
            with self.subTest(ref=ref), self.assertRaises(ValueError):
                revisions.parse(link, ref)

    def test_archive_rejects_ambiguous_windows_paths(self):
        self.assertTrue(source.safe_path(PurePosixPath("drivers/board.cpp")))
        for path in ("../../outside", "test/file:stream", ".git/hooks/file", "drivers/COM1", "NUL.txt",
                     "aux .c", "kernel. /test.py", "C:\\file"):
            with self.subTest(path=path):
                self.assertFalse(source.safe_path(PurePosixPath(path)))

    def test_short_hash_is_verified(self):
        with patch("urllib.request.urlopen", return_value=BytesIO(SHA.encode())):
            self.assertEqual(revisions._resolve("example/pectin", LINK, SHA[:8], None), SHA)
        with patch("urllib.request.urlopen", return_value=BytesIO(b"f" * 40)), self.assertRaises(ValueError):
            revisions._resolve("example/pectin", LINK, SHA[:8], None)

    def test_cli_preview_and_build_consent(self):
        with patch.object(revisions, "resolve", return_value=REVIEWED), redirect_stdout(StringIO()), \
                patch("pectin_imager.jobs.run") as run:
            cli.dispatch(cli.parser(), ["source", LINK + "/pull/17"])
            run.assert_not_called()
            with self.assertRaisesRegex(ValueError, "trust-commit"):
                cli.dispatch(cli.parser(), ["build-update", "--source", LINK + "/pull/17"])
            run.assert_not_called()
            cli.dispatch(cli.parser(), ["build-update", "--source", LINK + "/pull/17", "--trust-commit", SHA])
            plan = run.call_args.args[0]
            self.assertEqual(plan["revision"], REVIEWED)
            self.assertNotIn("compiled", plan)
            self.assertIn("custom-" + SHA[:12], plan["output"])
            self.assertNotIn("revision", service.plan("build-update"))
            with self.assertRaises(ValueError):
                cli.options(cli.parser().parse_args(["build-image", "--size", "62000000000", "--ref", "main"]))
            with self.assertRaises(ValueError):
                service.plan("setup", revision=REVIEWED)

    def test_custom_revision_does_not_approve_a_different_link(self):
        root = Path("sources")
        self.assertNotEqual(REVIEWED.cache(root), replace(REVIEWED, repository="else/pectin").cache(root))
        with self.assertRaises(ValueError):
            replace(REVIEWED, commit="../another").pin(source.profile()["source"])

    def test_changed_pr_stops_before_fetch(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(settings, "HOME", Path(tmp)), \
                patch.object(source, "git", return_value=f"{SHA}\trefs/pull/17/head") as lookup, \
                patch.object(source, "acquire") as acquire:
            with self.assertRaisesRegex(ValueError, "differs"):
                revisions.resolve(LINK + "/pull/17", expected="a" * 40)
            self.assertEqual(lookup.call_args.args[-1], "refs/pull/17/head")
            acquire.assert_not_called()


@unittest.skipUnless(shutil.which("git"), "Git required for export tests")
class CustomBuildTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.home = Path(temp.name).resolve()
        self.enterContext(patch.multiple(settings, HOME=self.home, CONFIG=self.home / "settings.json"))
        self.repo = self.home / "fixture"
        self.repo.mkdir()
        source.git(self.repo, "init", "--quiet", "--template=")
        self.apple = self.repo / source.profile()["source"]["profile"]
        self.apple.parent.mkdir(parents=True)
        # An isolated synthetic profile keeps the integration offline.
        self.apple.write_bytes(b"test profile")
        metadata = source.profile()
        metadata["source"]["profile_sha256"] = source.sha256(self.apple.read_bytes()).hexdigest()
        self.enterContext(patch.object(source, "profile", return_value=metadata))
        (self.repo / "driver.cpp").write_text("original")
        (self.repo / "setup.py").write_text('raise AssertionError("must not run")')
        self.enterContext(patch.object(revisions, "_resolve", side_effect=lambda *a: self.commit))
        self.enterContext(patch.object(source, "acquire", side_effect=self.acquire))
        self.save()

    def save(self):
        source.git(self.repo, "add", ".")
        source.git(self.repo, "-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "Test")
        self.commit = source.git(self.repo, "rev-parse", "HEAD")

    def acquire(self, cache, url, commit, tree=None):
        self.assertTrue(cache.is_relative_to(self.home / "sources/custom"))
        self.assertEqual(url, LINK + ".git")
        actual = source.git(self.repo, "rev-parse", commit + "^{tree}")
        if tree:
            self.assertEqual(actual, tree)
        return self.repo, actual

    def test_reviewed_snapshot_survives_moving_branch_and_preserves_default(self):
        default = source.profile()["source"].copy()
        revision = revisions.resolve(LINK)
        (self.repo / "driver.cpp").write_text("different")
        self.save()
        self.assertNotEqual(self.commit, revision.commit)
        task = service.plan("build-image", size=62_000_000_000, revision=revision)
        self.assertIn(revision.commit[:12], task["output"])
        self.assertNotIn("compiled", task)
        with source.sandbox(self.home / "work", self.home / "sources", task["revision"]) as tree:
            self.assertEqual((tree / "driver.cpp").read_text(), "original")
            pin = json.loads((tree / "tools/installer/profile.json").read_bytes())
            self.assertEqual(pin["source"]["commit"], revision.commit)
            self.assertEqual(pin["source"]["profile_sha256"], default["profile_sha256"])
        self.assertEqual(source.profile()["source"], default)
        self.assertFalse(tree.exists())
        with self.assertRaisesRegex(ValueError, "contents"):
            with source.sandbox(self.home / "work", self.home / "sources", replace(revision, digest="0" * 64)):
                self.fail("Unexpected digest reached a worker")

    def test_rejects_changed_apple_profile(self):
        self.apple.write_bytes(b"different")
        self.save()
        with self.assertRaisesRegex(ValueError, "26B131"):
            revisions.resolve(LINK)
