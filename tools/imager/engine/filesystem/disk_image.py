"""Stream a fresh four-partition Pectin installation to a verified output file."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import gzip
import hashlib
import lzma
import os
import shutil
import struct
import subprocess

from tools.imager_prepare import layout
import progress
from tools.installer.core.artifact import publish, regular
from tools.installer.filesystem import file_io

CHUNK = 4 << 20
START = 2 * layout.MIB
END = 33 * layout.SECTOR


def region(stream, count, label, *, partition_file=False):
    """Check volume signatures while copying. APFS roles are verified during preparation."""
    def sequential(remaining):
        while remaining:
            data = stream.read(min(remaining, CHUNK))
            if not data:
                raise ValueError(f"Short image input for {label}")
            remaining -= len(data)
            yield data

    chunks = file_io.logical_blocks(stream, count, CHUNK) if partition_file else sequential(count)
    for index, block in enumerate(chunks):
        if index == 0:
            if label == "BOOT":
                if block[82:90] != b"FAT32   " or block[510:512] != b"\x55\xaa":
                    raise ValueError("Expected a FAT32 BOOT image")
            elif block[32:36] != b"NXSB" or struct.unpack_from("<I", block, 36)[0] != 4096:
                raise ValueError(f"Expected an APFS container for {label}")
        yield block
        if partition_file:
            file_io.release_pages(stream, stream.tell() - len(block), len(block))


def blocks(source):
    """Read the volume files themselves, never absolute paths from another host's writes.json."""
    with ExitStack() as stack:
        if source.is_dir():
            names = ("start", "boot.cdr", "macos.raw", "isc.raw", "end")
            streams = [stack.enter_context(regular(source / name).open("rb")) for name in names]
        else:
            opening = gzip.open if source.name.endswith(".img.gz") else open
            stream = stack.enter_context(opening(regular(source), "rb"))
            streams = [stream] * 5
        start = streams[0].read(START)
        size, secondary, parts = layout.geometry(start)
        if source.is_dir():
            sizes = [START, *(end-begin for _, _, begin, end, _ in parts[1:]), END]
            for stream, length in zip(streams, sizes, strict=True):
                if stream.seek(0, 2) != length:
                    raise ValueError(f"Incorrect volume size for {stream.name}")
                stream.seek(0)
        elif not source.name.endswith(".img.gz") and source.stat().st_size != size:
            raise ValueError("Disk size does not match GPT")
        print(f"Target: {size:,} bytes, 512-byte sectors, root PARTUUID={parts[2][4]}", flush=True)
        yield start
        for stream, (_, name, begin, end, _) in zip(streams[1:4], parts[1:], strict=True):
            yield from region(stream, end - begin, name, partition_file=source.is_dir())
        padding = bytes(size - END - parts[-1][3])
        if not source.is_dir() and streams[-1].read(len(padding)) != padding:
            raise ValueError("Unexpected data before backup GPT")
        yield padding
        if streams[-1].read(END) != secondary or streams[-1].read(1):
            raise ValueError("Incorrect backup GPT or trailing image data")
        yield secondary


def xz_command(threads):
    env = {k: v for k, v in os.environ.items() if k not in ("XZ_DEFAULTS", "XZ_OPT")}
    return ["xz", "--format=xz", "--stdout", f"--threads={threads}"], env


def read_xz(cmd, env, source, *, consume=None):
    """Feed xz in large chunks, avoiding an 8 KiB WSL host read for every decoder request."""
    def feed(stream):
        with stream:
            shutil.copyfileobj(source, stream, length=CHUNK)

    with subprocess.Popen([*cmd, "--decompress"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env) as xz:
        with ThreadPoolExecutor(max_workers=1) as pool:
            pending = pool.submit(feed, xz.stdin)
            try:
                if consume is None:
                    actual = hashlib.file_digest(xz.stdout, "sha256")
                else:
                    actual = consume(xz.stdout)
                pending.result()
            except BaseException:
                xz.kill()
                raise
        if xz.wait():
            raise ValueError("XZ decompression failed")
    return actual.digest()


def parallel_xz(source, staged, preset, threads):
    """Use independent XZ blocks so both compression and read-back can run in parallel."""
    cmd, env = xz_command(threads)
    raw = hashlib.sha256()
    with progress.activity("Compressing Pectin image"), staged.open("xb") as output:
        with subprocess.Popen([*cmd, f"-{preset}"], stdin=subprocess.PIPE, stdout=output, env=env) as xz:
            with xz.stdin:
                for block in blocks(source):
                    raw.update(block)
                    xz.stdin.write(block)
            if xz.wait():
                raise ValueError("XZ compression failed")
    with progress.activity("Reading back compressed image"), staged.open("rb") as source_xz:
        if read_xz(cmd, env, source_xz) != raw.digest():
            raise ValueError("Uncompressed image SHA-256 mismatch")
    print(f"Image SHA-256: {raw.hexdigest()}", flush=True)
    return raw.hexdigest()


def read_back(path, expected):
    # LZMAFile requests 8 KiB slices. Buffer the underlying file too, especially
    # when crossing a shared filesystem boundary such as Linux to NTFS.
    with progress.activity("Reading back compressed image"), path.open("rb", buffering=CHUNK) as raw:
        with lzma.LZMAFile(raw, "rb", format=lzma.FORMAT_XZ) as check:
            if hashlib.file_digest(check, "sha256").hexdigest() != expected:
                raise ValueError("Uncompressed image SHA-256 mismatch")
    print(f"Image SHA-256: {expected}", flush=True)
    return expected


def raw_digest(path):
    """Read the staged file independently, including every zero in its logical SHA-256."""
    result = hashlib.sha256()
    with progress.activity("Verifying sparse image SHA-256"), path.open("rb") as stream:
        for block in file_io.logical_blocks(stream, os.fstat(stream.fileno()).st_size, CHUNK):
            result.update(block)
    return result.hexdigest()


def export(source, output, preset, *, threads=1, fast=False):
    if output.suffix == ".img":
        # Hash the entire logical stream, including holes. publish() independently
        # reads the staged file before linking it and its checksum into place.
        raw = hashlib.sha256()
        zeros = bytes(CHUNK)
        with publish(output, ".img", expected=raw, readback=raw_digest) as staged:
            with progress.activity("Writing sparse image"), staged.open("xb") as target:
                file_io.sparse(target)
                for block in blocks(source):
                    raw.update(block)
                    if block == zeros:
                        target.seek(CHUNK, os.SEEK_CUR)
                    else:
                        target.write(block)
                target.flush()
                os.fsync(target.fileno())
        return raw.hexdigest()
    with publish(output, ".img.xz") as staged:
        if fast:
            from tools.installer.filesystem import fast_xz
            with progress.activity("Writing indexed XZ blocks"), staged.open("xb") as target:
                digest = fast_xz.write(blocks(source), target, threads, CHUNK)
            return read_back(staged, digest)
        if threads > 1:
            return parallel_xz(source, staged, preset, threads)
        raw = hashlib.sha256()
        with progress.activity("Compressing Pectin image"), lzma.open(staged, "wb", preset=preset) as target:
            for block in blocks(source):
                raw.update(block)
                target.write(block)
        return read_back(staged, raw.hexdigest())
