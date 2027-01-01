"""Exercise the Manager release client without network access or Apple media."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from engine.filesystem import manager


def release(version, **extra):
    name = f"PectinManager-{version}-arm64.zip"
    tag = "manager-v" + version
    assets = [dict(name=key, state="uploaded", size=len(body), browser_download_url=manager.DOWNLOAD + tag + "/" + key,
                   digest="sha256:" + hashlib.sha256(body).hexdigest())
              for key, body in ((name, b"zip"), (name + ".sha256", b"sha"))]
    return dict(dict(tag_name=tag, draft=False, prerelease=False, assets=assets), **extra)


class Releases(unittest.TestCase):
    def test_only_complete_stable_arm64_versions_in_numeric_order(self):
        versions = [release("0.10.1"), release("0.9.2"), release("1.0.0", draft=True),
                    release("3.0.0", prerelease=True), release("1.2.3", assets=[]),
                    release("4.0.0", tag_name="imager-v4.0.0"), release("1.0.0-rc")]
        self.assertEqual(manager.select_release(versions)[0], "0.10.1")
        with self.assertRaises(ValueError):
            manager.select_release(versions[2:])

    def test_does_not_downgrade_if_latest_metadata_is_invalid(self):
        for change in [dict(browser_download_url="https://bad.example/test"), dict(digest=None),
                       dict(size=manager.LIMIT + 1)]:
            candidate = release("1.2.3")
            candidate["assets"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                manager.select_release([candidate, release("1.2.2")])

    def test_damaged_zip_never_reaches_parser(self):
        data = json.dumps([release("1.0.1")]).encode()
        with tempfile.TemporaryDirectory() as folder, patch.object(manager, "read") as parser, \
                patch.object(manager, "fetch", side_effect=[data, b"sha", b"bad"]):
            with self.assertRaisesRegex(ValueError, "digest mismatch"):
                manager.latest(Path(folder))
            parser.assert_not_called()

    def test_archive_version_has_to_match_the_tag(self):
        data = json.dumps([release("1.0.1")]).encode()
        from plistlib import dumps
        files = {"Applications/" + manager.BASE + "Info.plist": dumps({"CFBundleShortVersionString": "1.0.1"})}
        with tempfile.TemporaryDirectory() as folder, patch.object(manager, "read", return_value=({}, files)), \
                patch.object(manager, "fetch", side_effect=[data, b"sha", b"zip"]):
            self.assertEqual(manager.latest(Path(folder))[1], files)
        files.update(dict.fromkeys(files, dumps({"CFBundleShortVersionString": "1.0.0"})))
        with tempfile.TemporaryDirectory() as folder, patch.object(manager, "read", return_value=({}, files)), \
                patch.object(manager, "fetch", side_effect=[data, b"sha", b"zip"]):
            with self.assertRaisesRegex(ValueError, "release tag"):
                manager.latest(Path(folder))
