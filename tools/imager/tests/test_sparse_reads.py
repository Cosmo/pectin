"""Exercise logical image checks on ordinary files and Windows sparse files."""
from hashlib import sha256
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

from engine.filesystem import file_io


class SparseReadTests(unittest.TestCase):
    def setUp(self):
        self.path = Path(self.enterContext(tempfile.TemporaryDirectory())) / "data.img"

    def test_unaligned_slice_and_short_last_block(self):
        raw = b"abc" + bytes(7 << 20) + b"tail"
        with self.path.open("wb") as f:
            file_io.sparse(f)
            f.write(raw[:3])
            f.seek(len(raw) - 4)
            f.write(raw[-4:])
        with self.path.open("rb") as f:
            f.seek(1)
            data = b"".join(file_io.logical_blocks(f, len(raw) - 2, 131071))
            self.assertEqual(sha256(data).digest(), sha256(raw[1:-1]).digest())
            self.assertEqual(f.tell(), len(raw) - 1)
            self.assertEqual(f.read(), b"l")
            with self.assertRaises(ValueError):
                list(file_io.logical_blocks(f, 1, 4096))

    def test_query_clips_rounded_pages_and_rejects_incomplete_results(self):
        replies = [(struct.pack("<qq", 0, 4096), True), (struct.pack("<qq", 8192, 4096), False)]
        with patch.object(file_io, "_control", side_effect=replies) as ioctl:
            self.assertEqual(list(file_io._allocated(None, 128, 9000)), [(128, 4096), (8192, 9000)])
            self.assertEqual(struct.unpack("<qq", ioctl.call_args.args[2]), (4096, 4904))
        for page in [(b"", True), (b"partial", False), (struct.pack("<qq", 0, 128), True)]:
            with patch.object(file_io, "_control", return_value=page), self.assertRaises(OSError):
                list(file_io._allocated(None, 128, 9000))

    def test_read_errors_are_never_converted_to_zeros(self):
        self.path.write_bytes(b"A" * 512)
        with self.path.open("rb") as f:
            f.seek(64)
            with patch.object(f, "read", side_effect=OSError(28, "No space left on device")), \
                    self.assertRaisesRegex(OSError, "byte 64.*bytes free.*No space"):
                list(file_io.logical_blocks(f, 448, 512))
            with patch.object(f, "read", return_value=b""), self.assertRaisesRegex(OSError, "Short image read"):
                list(file_io.logical_blocks(f, 448, 512))

    @unittest.skipUnless(sys.platform == "win32", "Windows NTFS")
    def test_large_hole_is_not_read_even_past_4gib(self):
        length = 250_059_350_016
        with self.path.open("wb") as f:
            file_io.allocate(f, length)
            f.write(b"GPT")
            f.seek(200_000_000_000)
            f.write(b"APFS")
            f.seek(length - 6)
            f.write(b"backup")
        with self.path.open("rb") as f, patch.object(f, "read", wraps=f.read) as read:
            position = 0
            markers = {0: b"GPT", 200_000_000_000: b"APFS", length - 6: b"backup"}
            for block in file_io.logical_blocks(f, length, 4 << 20):
                for offset in list(markers):
                    if position <= offset < position + len(block):
                        expected = markers.pop(offset)
                        start = offset - position
                        self.assertEqual(block[start:start + len(expected)], expected)
                position += len(block)
            self.assertFalse(markers)
            self.assertEqual(position, length)
            self.assertEqual(f.tell(), length)
            self.assertLess(sum(item.args[0] for item in read.call_args_list), 1 << 20)
            f.seek(200_000_000_000 - 7)
            self.assertEqual(b"".join(file_io.logical_blocks(f, 16, 16)), bytes(7) + b"APFS" + bytes(5))
