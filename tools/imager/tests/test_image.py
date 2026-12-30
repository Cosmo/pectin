import struct
import unittest
from uuid import uuid4
from zlib import crc32

from recipes.tools.imager_prepare import layout


class LayoutTests(unittest.TestCase):
    def test_gpt_copies_and_partition_alignment(self):
        for capacity in (62_000_000_000, 63_887_638_528, 250_059_350_016):
            with self.subTest(capacity=capacity):
                root = uuid4()
                front, end, parts = layout.partition_map(capacity, root)
                self.assertEqual(front[510:512], b"\x55\xaa")
                self.assertEqual(front[1024:], end[:-512])
                last = capacity // 512 - 1
                for block, here, other in ((front[512:1024], 1, last), (end[-512:], last, 1)):
                    self.assertEqual(block[:8], b"EFI PART")
                    self.assertEqual(struct.unpack_from("<QQ", block, 24), (here, other))
                    self.assertEqual(struct.unpack_from("<I", block, 88)[0], crc32(end[:-512]))
                    header = bytearray(block[:92])
                    header[16:20] = bytes(4)
                    self.assertEqual(struct.unpack_from("<I", block, 16)[0], crc32(header))
                self.assertEqual([p[0] for p in parts], [layout.STORE, layout.EFI, layout.APFS, layout.ISC])
                self.assertEqual(parts[2][-1], root)
                self.assertLessEqual(parts[-1][3], capacity - len(end))
                for left, right in zip(parts, parts[1:]):
                    self.assertEqual(left[3], right[2])
                    self.assertEqual(left[3] % layout.MIB, 0)
                    self.assertLess(left[2], left[3])

    def test_boot_uuid_binding(self):
        root = uuid4()
        template = "quiet root=PARTUUID={root_uuid}\n"
        self.assertEqual(layout.boot_command(template, root), f"quiet root=PARTUUID={str(root).upper()}\n")
        for bad in ("root=/dev/disk1", template + template, "root=x " + template):
            with self.assertRaises(ValueError):
                layout.boot_command(bad, root)
