"""Publish a complete artifact and its sha256sum file, without replacing prior work."""
from contextlib import contextmanager
from pathlib import Path
import os
import tempfile

from tools.imager_prepare.sources import digest


def regular(path):
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Expected a regular file: {path}")
    return path


def checksum(path):
    return path.with_name(path.name + ".sha256")


def verify_file(path):
    expected = regular(checksum(path)).read_text(encoding="utf-8").splitlines()
    actual = digest(regular(path))
    if expected != [f"{actual}  {path.name}"]:
        raise ValueError(f"SHA-256 mismatch for {path.name}")
    return actual


@contextmanager
def publish(path, suffix, *, expected=None, readback=None):
    if not path.name.endswith(suffix) or any(c in path.name for c in "\r\n\\:"):
        raise ValueError(f"Choose an output filename ending in {suffix}")
    sidecar = checksum(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    if any(os.path.lexists(p) for p in (path, sidecar)):
        raise FileExistsError(f"Output or checksum already exists for {path}")
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".pectin-") as scratch:
        staged = Path(scratch) / path.name
        yield staged
        sha = (readback or digest)(staged)
        if expected is not None and sha != expected.hexdigest():
            raise ValueError('Image read-back SHA-256 mismatch')
        checksum(staged).write_bytes(f"{sha}  {path.name}\n".encode())
        # Hard links publish a finished file atomically without clobbering a race winner.
        os.link(staged, path)
        try:
            os.link(checksum(staged), sidecar)
        except BaseException:
            if path.samefile(staged):
                path.unlink()
            raise
        print(f"{sha}  {path}")
