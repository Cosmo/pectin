"""Fetch only the six Pectin boot inputs from a pinned restore archive.

The per-member verification approach follows Cam396/ProjectMalum v0.3.6
docs/INSTALL.md. Keep the archive pins in sync with PectinSetup/Release.swift.
"""
from contextlib import contextmanager
import ctypes
import hashlib
import io
import os
from pathlib import Path
import sys
import tempfile
import urllib.request
import zipfile

import progress
import restore
from tools.installer.core.artifact import publish, regular, verify_file

URL = ("https://updates.cdn-apple.com/2026FallFCS/c202a724-db7e-4d56-917b-110aa0226507/"
       "UniversalMac_27.2.1_26B131_Restore.ipsw")
SIZE = 25_595_954_706
ARCHIVE_SHA256 = "233e85a09887579d47d0b195e7db72be7f204261059c6946f719acf6b300814f"
MEMBERS = ("KernelCache", "DeviceTree", *restore.CACHES)
MANIFEST = "BuildManifest.plist"
MIB = 1 << 20


def require(condition, message):
    if not condition:
        raise ValueError(message)


class DirectOnly(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        raise ValueError("Unexpected redirect from the pinned Apple URL")


class AppleRanges(io.RawIOBase):
    """Seek across a ZIP64 archive with a hard transfer budget and exact 206 checks."""
    def __init__(self, budget):
        super().__init__()
        self.client = urllib.request.build_opener(DirectOnly())
        self.budget = budget
        self.pos = self.transferred = self.requests = 0

    def seekable(self):
        return True

    def readable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=os.SEEK_SET):
        position = (0, self.pos, SIZE)[whence] + offset
        require(0 <= position <= SIZE, "Bad ZIP offset")
        self.pos = position
        return position

    def read(self, n=-1):
        end = SIZE if n < 0 else min(SIZE, self.pos + n)
        count = end - self.pos
        if not count:
            return b""
        require(self.transferred + count <= self.budget and self.requests < 64,
                "Unexpected ZIP layout or HTTP budget exceeded")
        span = f"{self.pos}-{end - 1}"
        request = urllib.request.Request(URL, headers={"Range": f"bytes={span}",
                                                      "Accept-Encoding": "identity"})
        with self.client.open(request, timeout=40) as response:
            require(response.status == 206, "Server did not honor Range")
            require(response.headers.get("Content-Range") == f"bytes {span}/{SIZE}",
                    "Unexpected Content-Range or changed archive size")
            require(response.headers.get("Content-Length", str(count)) == str(count),
                    "Unexpected Content-Length")
            require(response.headers.get("Content-Encoding", "identity") == "identity",
                    "Unexpected HTTP encoding")
            data = response.read(count + 1)
            require(len(data) == count, "Incorrect response length")
        self.requests += 1
        self.transferred += count
        self.pos = end
        return data


def read_manifest(archive):
    names = archive.namelist()
    require(len(names) == len(set(names)), "Duplicate ZIP member")
    info = archive.getinfo(MANIFEST)
    require(info.file_size <= 32 * MIB, "Oversized manifest")
    raw = archive.read(info)
    manifest = restore.identity(raw, "26B131")
    for key in MEMBERS:
        entry = archive.getinfo(manifest[key]["Info"]["Path"])
        require(0 < entry.file_size <= 24 * MIB, f"Unexpected size for {key}")
    return raw, manifest


def verify_ipsw(stream):
    """Always hash bytes on disk, including any prefix from a previous invocation."""
    name = getattr(stream, "name", "IPSW stream")
    require(stream.seek(0, os.SEEK_END) == SIZE, f"Unexpected IPSW length: {name}")
    stream.seek(0)
    digest = hashlib.sha256()
    progress.stream("Checking IPSW SHA-256", stream, SIZE, digest.update)
    require(digest.hexdigest() == ARCHIVE_SHA256,
            f"IPSW SHA-256 mismatch. Inspect the file before retrying: {name}")


@contextmanager
def archive_source(ipsw, budget):
    """Verify the open file once, even when boot and volume preparation share it."""
    if isinstance(ipsw, zipfile.ZipFile):
        yield ipsw
        return
    if ipsw is None:
        with AppleRanges(budget) as source, zipfile.ZipFile(source) as archive:
            yield archive
        return
    with regular(ipsw).open("rb") as stream:
        verify_ipsw(stream)
        with zipfile.ZipFile(stream) as archive:
            yield archive


def fetch(output, ipsw):
    with publish(output, ".zip") as staged:
        with archive_source(ipsw, 32 * MIB) as archive, zipfile.ZipFile(staged, "x") as cache:
            raw, manifest = read_manifest(archive)
            cache.writestr(MANIFEST, raw, compress_type=zipfile.ZIP_DEFLATED)
            for key in MEMBERS:
                data = restore.component(archive, manifest, key)
                cache.writestr(manifest[key]["Info"]["Path"], data)
                print(f"{key}: SHA-384 OK", flush=True)
            if ipsw is None:
                print(f"Read {archive.fp.transferred:,} bytes. Verified boot components only.")


def unpack(cache, library, output):
    """Materialize inputs/apple under a new private directory using an explicit local library."""
    verify_file(cache)
    if os.path.lexists(output):
        raise FileExistsError(f"Choose a new directory: {output}")
    output.parent.mkdir(parents=True, exist_ok=True)
    # restore.read_components uses Apple's libcompression when lzfse is None.
    decoder = None
    if library is not None or sys.platform != "darwin":
        if library is None or not library.is_absolute():
            raise ValueError("Pass the absolute path to a trusted liblzfse library")
        decoder = ctypes.CDLL(str(regular(library.resolve())))
        if not hasattr(decoder, "lzfse_decode_buffer"):
            raise ValueError("Missing liblzfse decoder in the supplied library")
    with tempfile.TemporaryDirectory(dir=output.parent) as temp, zipfile.ZipFile(cache) as archive:
        _, manifest = read_manifest(archive)
        restore.read_components(archive, manifest, Path(temp), lzfse=decoder)
        (Path(temp) / "inputs").rename(output)
    print(f"Verified Apple boot inputs: {output / 'apple'}")
