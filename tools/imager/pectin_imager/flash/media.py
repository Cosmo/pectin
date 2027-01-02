"""Open a flash source once. Only the build creates checksum receipts."""
from dataclasses import dataclass
import lzma
import os
from pathlib import Path
import re
import stat

from engine.filesystem import file_io
from recipes.tools.imager_prepare import layout

CHUNK = 4 << 20


@dataclass(frozen=True)
class Source:
    path: Path
    capacity: int | None
    stamp: tuple

    def recheck(self):
        if stamp(self.path) != self.stamp:
            raise ValueError("The image changed. Select it again.")


@dataclass(frozen=True)
class Image(Source):
    """Checksums captured by the builder, never calculated by the flash wizard."""
    raw_sha256: str
    file_sha256: str


def stamp(path):
    st = path.lstat()
    if not stat.S_ISREG(st.st_mode):
        raise ValueError("Choose a regular file, without a symbolic link.")
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns


def _require_image_path(path):
    if not path.name.endswith((".img.xz", ".img")) or not path.is_absolute():
        raise ValueError("Choose a Pectin .img or .img.xz file.")


def expected_hash(path):
    _require_image_path(path)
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
    return Image(path, capacity, stamp(path), digest, expected_hash(path))


def select(path, built=None):
    """Bind consent to the selected file without opening or decoding it."""
    _require_image_path(path)
    if built is not None:
        if built.path != path:
            raise ValueError("The selected image differs from the build receipt.")
        built.recheck()
        return built
    before = stamp(path)
    return Source(path, before[2] if path.suffix == ".img" else None, before)


def _unpack(stream, cancelled):
    decoder = lzma.LZMADecompressor(format=lzma.FORMAT_XZ, memlimit=128 << 20)
    while not decoder.eof:
        if cancelled.is_set():
            raise InterruptedError("Preparation cancelled.")
        block = stream.read(CHUNK) if decoder.needs_input else b""
        if decoder.needs_input and not block:
            raise ValueError("Incomplete XZ image.")
        yield decoder.decompress(block, max_length=CHUNK)
    if decoder.unused_data or stream.read(1):
        raise ValueError("Unexpected trailing data after the XZ stream.")


def stage(source, capacity, work, progress, cancelled):
    """Reuse a matching raw file or produce a disposable copy in one sequential pass."""
    source.recheck()
    size = source.capacity
    if size is not None and size > capacity:
        raise ValueError(f"The image requires {size:,} bytes. Choose a larger drive.")
    archive = source.path.suffix == ".xz"
    if not archive and size == capacity:
        return source

    staged = work / "Pectin.img"
    length = 0
    header = bytearray()
    zeros = bytes(CHUNK)
    with source.path.open("rb") as stream, staged.open("xb") as target:
        if not os.path.samestat(os.fstat(stream.fileno()), source.path.lstat()):
            raise ValueError("The selected image was replaced.")
        file_io.sparse(target)
        blocks = (_unpack(stream, cancelled) if archive else
                  file_io.logical_blocks(stream, size, CHUNK))
        for chunk in blocks:
            if cancelled.is_set():
                raise InterruptedError("Preparation cancelled.")
            length += len(chunk)
            if len(header) < 2 * layout.MIB:
                header.extend(chunk[:2 * layout.MIB - len(header)])
                if len(header) == 2 * layout.MIB:
                    actual, _, _ = layout.geometry(bytes(header))
                    if actual > capacity:
                        raise ValueError(f"The image requires {actual:,} bytes. Choose a larger drive.")
                    if size is not None and size != actual:
                        raise ValueError("The image size differs from its GPT.")
                    size = actual
            if size and length > size:
                raise ValueError("Unexpected trailing image data.")
            if chunk == zeros:
                target.seek(CHUNK, os.SEEK_CUR)
            elif target.write(chunk) != len(chunk):
                raise OSError("Short write while preparing the image.")
            if size:
                progress(min(99, length * 100 // size))

    source.recheck()
    saved = stamp(staged)
    if not size or length != size or saved[2] != size:
        raise ValueError("Incomplete disk image.")
    # The fitter and sparse planner inspect both GPTs on the locked file.
    progress(100)
    return Source(staged, size, saved)
