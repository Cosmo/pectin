"""Bind an Imager write to the exact bytes checked by a completed build or import."""
from dataclasses import dataclass
from contextlib import ExitStack
import hashlib
import lzma
import os
from pathlib import Path
import re
import stat

from engine.filesystem import file_io

from recipes.tools.imager_prepare import layout

CHUNK = 4 << 20


@dataclass(frozen=True)
class Image:
    path: Path
    capacity: int
    raw_sha256: str
    file_sha256: str
    stamp: tuple

    def recheck(self):
        if (stamp(self.path) != self.stamp or
                expected_hash(self.path) != self.file_sha256):
            raise ValueError("The image or checksum changed. Select it again.")


def stamp(path):
    st = path.lstat()
    if not stat.S_ISREG(st.st_mode):
        raise ValueError("Choose a regular file, without a symbolic link.")
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns


def expected_hash(path):
    if not path.name.endswith((".img.xz", ".img")) or not path.is_absolute():
        raise ValueError("Choose a Pectin .img or .img.xz file.")
    sidecar = path.with_name(path.name + ".sha256")
    if not sidecar.exists():
        raise ValueError(f"Keep {sidecar.name} next to its image.")
    if stamp(sidecar)[2] > 4096:
        raise ValueError("Invalid SHA-256 sidecar.")
    line = sidecar.read_text(encoding="utf-8").splitlines()
    if len(line) != 1 or not re.fullmatch(r"[0-9a-f]{64}  " + re.escape(path.name), line[0]):
        raise ValueError("The SHA-256 file must name this image.")
    return line[0][:64]


def built_image(path, capacity, digest):
    if not re.fullmatch(r"[0-9a-f]{64}", digest):
        raise ValueError("Missing uncompressed image checksum.")
    return Image(path, capacity, digest, expected_hash(path), stamp(path))


def check(path, capacity, progress, cancelled, built=None, *, scratch=None):
    """Validate both GPTs and the logical stream. Stage XZ only for a pending flash."""
    before = stamp(path)
    expected = expected_hash(path)
    archive = path.suffix == ".xz"
    if built is not None:
        if built.path != path or built.capacity != capacity:
            raise ValueError("Choose a drive with exactly the image capacity.")
        built.recheck()
    if not archive and before[2] != capacity:
        raise ValueError(f"The image requires {before[2]:,} bytes. Select a matching drive.")

    # The writer only reports integer input percentages. Feed it raw bytes so
    # percentages, speed and remaining time share the same unit as the drive.
    staged = scratch / "Pectin.img" if archive and scratch else None
    decode = archive and (not built or staged)
    decoder = lzma.LZMADecompressor(format=lzma.FORMAT_XZ, memlimit=128 << 20) if decode else None
    stored = hashlib.sha256()
    raw = hashlib.sha256() if archive else stored
    length = 0
    secondary = None
    trailer = bytearray()
    zeros = bytes(CHUNK)
    with ExitStack() as files:
        stream = files.enter_context(path.open("rb"))
        if not os.path.samestat(os.fstat(stream.fileno()), path.lstat()):
            raise ValueError("The selected image was replaced.")
        if staged:
            target = files.enter_context(staged.open("xb"))
            file_io.sparse(target)
        while block := stream.read(CHUNK):
            if cancelled.is_set():
                raise InterruptedError("Image check cancelled.")
            stored.update(block)
            if archive and not decoder:
                progress(min(99, stream.tell() * 100 // before[2]))
                continue
            while True:
                if cancelled.is_set():
                    raise InterruptedError("Image check cancelled.")
                if decoder:
                    if decoder.eof:
                        raise ValueError("Unexpected data after the XZ stream.")
                    chunk = decoder.decompress(block, max_length=CHUNK)
                    block = b""
                    raw.update(chunk)
                else:
                    chunk = block
                length += len(chunk)
                if length > capacity:
                    raise ValueError("The image is larger than the selected drive.")
                if staged:
                    if chunk == zeros:
                        target.seek(CHUNK, os.SEEK_CUR)
                    else:
                        target.write(chunk)
                trailer.extend(chunk)
                if secondary is None and length >= 2 * layout.MIB:
                    size, secondary, _ = layout.geometry(bytes(trailer[:2 * layout.MIB]))
                    if size != capacity:
                        raise ValueError(f"The image requires {size:,} bytes. Select a matching drive.")
                if secondary is not None:
                    del trailer[:-len(secondary)]
                progress(min(99, length * 100 // capacity))
                if not decoder or decoder.needs_input or decoder.eof:
                    break
        if staged:
            target.truncate()
    if stored.hexdigest() != expected:
        raise ValueError("Image SHA-256 mismatch. Nothing was written.")
    if (decoder and (not decoder.eof or decoder.unused_data)) or (
            (decoder or not archive) and (length != capacity or secondary is None or trailer != secondary)):
        raise ValueError("Incomplete image, trailing data or invalid backup GPT.")
    digest = built.raw_sha256 if built and archive and not decoder else raw.hexdigest()
    if built and digest != built.raw_sha256:
        raise ValueError("Image differs from the build receipt.")
    result = Image(path, capacity, digest, expected, before)
    result.recheck()
    if staged:
        if stamp(staged)[2] != capacity:
            raise ValueError("Incorrect staged image size.")
        staged.with_name(staged.name + ".sha256").write_bytes(f"{digest}  {staged.name}\n".encode())
        result = built_image(staged, capacity, digest)
    progress(100)
    return result
