"""One indexed XZ stream for sparse media with large, already compressed payloads.

Format: https://tukaani.org/xz/xz-file-format.txt sections 2-5. LZMA2 uses
uncompressed chunks for high-entropy input. Use liblzma for actual coding.
"""
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import hashlib
import lzma
import struct
import zlib


def integer(n):
    result = bytearray()
    while n >= 128:
        result.append(128 | n & 127)
        n >>= 7
    result.append(n)
    return bytes(result)


def crc(payload):
    return struct.pack("<I", zlib.crc32(payload))


def align(data):
    return data + bytes(-len(data) % 4)


def encode(data):
    # Three small probes avoid searching for matches inside compressed extents.
    # This affects compression ratio only. Check all bytes in each case.
    length = len(data)
    sample = b"".join(data[i:i+4096] for i in (0, length // 2, length - 4096))
    if length >= 65536 and len(zlib.compress(sample, 1)) >= len(sample) * 0.85:
        # Each 64 KiB LZMA2 chunk starts with a dictionary reset and big-endian size minus one.
        body = bytearray()
        for start in range(0, length, 65536):
            chunk = data[start:start+65536]
            body.extend(struct.pack(">BH", 1, len(chunk) - 1))
            body.extend(chunk)
        body.append(0)
    else:
        body = lzma.compress(data, format=lzma.FORMAT_RAW, filters=[
            {"id": lzma.FILTER_LZMA2, "preset": 0, "dict_size": 1 << 18}])
    # Both sizes present, one LZMA2 filter, 256 KiB dictionary (property 12).
    fields = align(b"\0\xc0" + integer(len(body)) + integer(length) + b"\x21\x01\x0c")
    fields = bytes([len(fields) // 4]) + fields[1:]
    header = fields + crc(fields)
    record = integer(len(header) + len(body) + 4) + integer(length)
    return header + align(body) + crc(data), record


def write(blocks, output, threads, chunk_size):
    """Bound the queue even with Python versions where Executor.map is eager."""
    flags = b"\0\1"  # CRC32
    output.write(b"\xfd7zXZ\0" + flags + crc(flags))
    raw = hashlib.sha256()
    zeros = bytes(chunk_size)
    empty = encode(zeros)
    pending = deque()
    records = bytearray()
    count = 0

    def flush():
        future = pending.popleft()
        block, record = empty if future is None else future.result()
        output.write(block)
        records.extend(record)

    with ThreadPoolExecutor(max_workers=threads) as pool:
        for data in blocks:
            if not data:
                continue
            raw.update(data)
            pending.append(None if data == zeros else pool.submit(encode, data))
            count += 1
            if len(pending) >= threads + 1:
                flush()
        while pending:
            flush()
    index = align(b"\0" + integer(count) + records)
    output.write(index + crc(index))
    footer = struct.pack("<I", len(index) // 4) + flags
    output.write(crc(footer) + footer + b"YZ")
    return raw.hexdigest()
