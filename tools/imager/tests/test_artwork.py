from hashlib import sha256
from io import BytesIO
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from urllib.parse import quote

from pectin_imager import artwork, settings


class CreditTests(unittest.TestCase):
    def test_pinned_icons_are_credited(self):
        notes = (Path(__file__).resolve().parents[1] / "ACKNOWLEDGMENTS.md").read_text(encoding="utf8")
        revision = artwork.BASE.split("/")[-3]
        for key, (name, digest) in artwork.ICONS.items():
            filename = ("Install macOS " + name).strip() + ".png"
            self.assertIn(f"/blob/{revision}/icons/{quote(filename)}", notes)
            self.assertIn(f"macos-{key}.png", notes)
            self.assertIn(digest, notes)


class ArtworkTests(unittest.TestCase):
    def setUp(self):
        home = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.enterContext(patch.object(settings, "HOME", home))
        self.icon = home / "artwork/macos-27.png"
        self.enterContext(patch.object(artwork, "ICONS", {"27": ("Example", sha256(b"png").hexdigest())}))

    def test_load_once_and_validate_cached_bytes(self):
        with patch.object(artwork, "urlopen", return_value=BytesIO(b"png")) as fetch:
            self.assertEqual(dict(artwork.icons(download=True)), {"27": self.icon.as_uri()})
            self.assertEqual(dict(artwork.icons(download=True)), {"27": self.icon.as_uri()})
            fetch.assert_called_once()
            self.icon.write_bytes(b"changed")
            self.assertEqual(dict(artwork.icons()), {})

    def test_reject_invalid_download_and_stay_usable_offline(self):
        with patch.object(artwork, "urlopen", side_effect=[BytesIO(b"wrong"), TimeoutError()]):
            for _ in range(2):
                self.assertEqual(dict(artwork.icons(download=True)), {})
                self.assertFalse(self.icon.exists())
