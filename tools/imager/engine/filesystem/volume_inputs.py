"""Get the three 26B131 arm64 volumes from an IPSW or Apple's ZIP64 HTTP ranges."""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile
import zlib

from tools.installer.core import components, download
from tools.installer.core.components import MIB, require
from tools.installer.core.artifact import regular
from tools.imager_prepare import restore
from tools.installer.filesystem import file_io, volume_tools

# Compressed AEA members are stored (ZIP method 0). The manifest digest
# belongs to the decoded image. AppOS is a raw image compressed by ZIP.
VOLUMES = {
    "OS": ("system.raw", 14289993728, restore.SYSTEM),
    "Cryptex1,SystemOS": ("cryptex.raw", 2894069760, restore.CRYPTEX),
    "Cryptex1,AppOS": ("app.raw", 54525952, "a20efe96a8f94370f95062c83fca934125e4e5f4c4b752c52034c8622f71bfea"),
}
ENVELOPES = {
    "OS": (11274289152, "8ad814c8bf09c6984f149f545131600798522367a96379c439b23043a5ed3e79a6e5566821c7c5dbc22dccde125f9c92"),
    "Cryptex1,SystemOS": (2415919104, "83c38ec9c43eb9b542d5ea739e843873792123a2acdb6c2655c718798b8e56946ecce8ba76e006c4001dad9e8db0d5ee"),
}


def check(path, expected, manifest_digest):
    _, size, sha = expected
    require(regular(path).stat().st_size == size, f"Unexpected size of {path}")
    h, m = hashlib.sha256(), hashlib.sha384()
    with path.open("rb") as f:
        for buf in iter(lambda: f.read(8 * MIB), b""):
            h.update(buf)
            m.update(buf)
            file_io.release_pages(f, f.tell() - len(buf), len(buf))
    require(h.hexdigest() == sha and m.digest() == manifest_digest,
            f"Unexpected APFS payload in {path}")
    print(f"{path.name}: SHA-256 and manifest SHA-384 OK", flush=True)


def range_copy(offset, size, target):
    """Resume from the length of the contiguous prefix already on disk."""
    with target.open("ab") as f:
        start = f.tell()
        require(start <= size, "Oversized partial Apple download")
        for block in download.iter_range(offset + start, size - start):
            before = f.tell()
            require(f.write(block) == len(block), "Short Apple volume write")
            if f.tell() // (512 * MIB) != before // (512 * MIB) or f.tell() == size:
                print(f"{target.name}: {f.tell():,} / {size:,}", flush=True)


def envelope(archive, info, key, cache):
    size, sha = ENVELOPES[key]
    require(info.file_size == info.compress_size == size and info.compress_type == zipfile.ZIP_STORED,
            f"Unexpected AEA layout for {key}")
    path = cache / info.filename
    if not path.exists():
        partial = path.with_suffix(".aea.part")
        if os.path.lexists(partial):
            regular(partial)
        with archive.open(info) as src:
            if isinstance(archive.fp, components.AppleRanges):
                # ZIP has consumed the local header and any ZIP64 extra fields.
                range_copy(archive.fp.tell(), size, partial)
            else:
                with partial.open("wb") as f:
                    for buf in iter(lambda: src.read(8 * MIB), b""):
                        f.write(buf)
        path = partial
    h, crc = hashlib.sha384(), 0
    with regular(path).open("rb") as f:
        for buf in iter(lambda: f.read(8 * MIB), b""):
            crc = zlib.crc32(buf, crc)
            h.update(buf)
    require(h.hexdigest() == sha and crc == info.CRC, f"Bad AEA member, check {path}")
    if path.name != info.filename:
        final = cache / info.filename
        os.link(path, final)
        path.unlink()
        path = final
    return path


def prepare(cache, ipsw, work):
    cache.mkdir(parents=True, exist_ok=True)
    manifest_file = cache / components.MANIFEST
    if not ipsw and manifest_file.is_file() and all((cache / n).is_file() for n, _, _ in VOLUMES.values()):
        manifest = restore.identity(regular(manifest_file).read_bytes(), "26B131")
        for key, spec in VOLUMES.items():
            check(cache / spec[0], spec, manifest[key]["Digest"])
        return
    decoder = None
    with components.archive_source(ipsw, 80 * MIB) as archive:
        raw, manifest = components.read_manifest(archive)
        for key, spec in VOLUMES.items():
            dest = cache / spec[0]
            entry = manifest[key]
            if dest.exists():
                check(dest, spec, entry["Digest"])
                continue
            info = archive.getinfo(entry["Info"]["Path"])
            require(Path(info.filename).name == info.filename, "Expected a top-level Apple image")
            with tempfile.TemporaryDirectory(dir=cache) as temp:
                folder = Path(temp)
                if key in ENVELOPES:
                    keep = (cache / info.filename).exists()
                    path = envelope(archive, info, key, cache)
                    decoder = decoder or volume_tools.decoder(cache, work)
                    subprocess.run([decoder, "fw", "aea", path, "-o", folder],
                                   env=dict(os.environ, GOMAXPROCS="3"), check=True)
                    result = folder / path.stem
                else:
                    require(info.file_size == spec[1], "Unexpected AppOS size")
                    result = folder / spec[0]
                    result.write_bytes(restore.component(archive, manifest, key))
                check(result, spec, entry["Digest"])
                os.link(result, dest)
                if key in ENVELOPES and not keep:
                    path.unlink()
        if not manifest_file.exists():
            with manifest_file.open("xb") as f:
                f.write(raw)
