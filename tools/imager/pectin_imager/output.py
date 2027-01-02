"""Publish only a verified image and checksum, keeping the last build on failure."""
from contextlib import contextmanager
import os
from pathlib import Path
import tempfile

from .flash import media


def previous(path):
    sidecar = path.with_name(path.name + ".sha256")
    if not any(os.path.lexists(item) for item in (path, sidecar)):
        return None
    if not path.is_file() or not sidecar.is_file():
        raise ValueError("Choose another name. An incomplete image or checksum already exists.")
    stamps = [list(media.stamp(path)), list(media.stamp(sidecar))]
    with path.open("rb") as stream:
        if stream.read(6) != b"\xfd7zXZ\0":
            raise ValueError("Choose another name. The existing file is not an XZ image.")
    return [*stamps, media.expected_hash(path)]


@contextmanager
def destination(options):
    """A worker never writes to the previous output. Publish after all checks complete."""
    if options["action"] != "build-image":
        yield options
        return
    options = dict(options)
    path = Path(options["output"])
    expected = options.pop("previous")
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".build-") as tmp:
        staged = Path(tmp) / path.name
        yield dict(options, output=str(staged))
        if not previous(staged) or previous(path) != expected:
            raise ValueError("Image missing or output changed during the build.")
        sidecar = path.with_name(path.name + ".sha256")
        new_hash = staged.with_name(sidecar.name)
        if expected is None:
            os.link(staged, path)
            try:
                os.link(new_hash, sidecar)
            except BaseException:
                if path.samefile(staged):
                    path.unlink()
                raise
        else:
            saved = Path(tmp) / "old-image"
            os.link(path, saved)
            os.replace(staged, path)
            try:
                os.replace(new_hash, sidecar)
            except BaseException:
                os.replace(saved, path)
                raise
