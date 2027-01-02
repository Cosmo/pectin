"""Cache original installer thumbnails separately from Pectin's build inputs."""
from hashlib import sha256
from http.client import HTTPException
import os
from pathlib import Path
import tempfile
from urllib.parse import quote
from urllib.request import urlopen

from . import settings

BASE = "https://raw.githubusercontent.com/grahampugh/erase-install/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/icons/"
ICONS = {
    "27": ("27 Golden Gate", "045d0b85b9bbe1f40f7bbc642f4aa8c4b790f97732a55d7eccd9c5fc7558645d"),
    "26": ("Tahoe", "09e431a65d226e82916159ccf050254ce00011b0b989f803c119c4c19afe0ef0"),
    "15": ("Sequoia", "6948265ecd16fd5a4de51c494dab89da21d7e81efea4de44efff211c3cbae36c"),
    "14": ("Sonoma", "bc13f8646ab16c3a41acd78699a93d39defc580c2b33a80e6df93d76a01ddd75"),
    "generic": ("", "7b7484dde6c9614a7b499b28af18af54f305538eefe1067b3ffbb914ef19b7f2"),
}
LIMIT = 1 << 20


def icons(*, download=False):
    folder = settings.HOME / "artwork"
    for key, (name, digest) in ICONS.items():
        path = folder / f"macos-{key}.png"
        try:
            if path.is_file() and path.stat().st_size <= LIMIT and sha256(path.read_bytes()).hexdigest() == digest:
                yield key, path.as_uri()
            elif download:
                filename = ("Install macOS " + name).strip() + ".png"
                with urlopen(BASE + quote(filename), timeout=6) as response:
                    data = response.read(LIMIT + 1)
                if len(data) > LIMIT or sha256(data).hexdigest() != digest:
                    continue
                folder.mkdir(parents=True, exist_ok=True)
                with tempfile.TemporaryDirectory(dir=folder) as tmp:
                    staged = Path(tmp) / path.name
                    staged.write_bytes(data)
                    os.replace(staged, path)
                yield key, path.as_uri()
        except (OSError, HTTPException):
            # Artwork must never prevent release selection or an offline build.
            continue
