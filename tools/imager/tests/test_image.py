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

    def test_64gb_installation_geometry_on_a_larger_nvme(self):
        """Model two disjoint ranges in memory. No device, writer or image file."""
        size, capacity = 64_000_000_000, 250_059_350_016
        root = uuid4()
        front, old_backup, parts = layout.partition_map(size, root)
        primary, backup = layout.map_for_drive(bytes(front).ljust(2 * layout.MIB, b"\0"), capacity)
        self.assertEqual(len(backup), 33 * 512)
        self.assertEqual(primary[1024:], front[1024:])
        self.assertEqual(backup[:-512], old_backup[:-512])
        self.assertEqual(primary[1296:1312], root.bytes_le)
        self.assertEqual(primary[568:584], front[568:584])
        self.assertEqual(struct.unpack_from("<I", primary, 458)[0], capacity // 512 - 1)
        end = size - len(old_backup)
        tail = capacity - len(backup)
        self.assertLessEqual(parts[-1][3], end)
        self.assertEqual(end + len(backup), size)
        self.assertEqual(tail - end, 186_059_350_016)
        last = capacity // 512 - 1
        for block, here, other, entries in ((primary[512:1024], 1, last, 2),
                                            (backup[-512:], last, 1, tail // 512)):
            self.assertEqual(struct.unpack_from("<QQQQ", block, 24), (here, other, 34, last - 33))
            self.assertEqual(struct.unpack_from("<Q", block, 72)[0], entries)
            self.assertEqual(struct.unpack_from("<I", block, 88)[0], crc32(front[1024:]))
            header = bytearray(block[:92])
            header[16:20] = bytes(4)
            self.assertEqual(struct.unpack_from("<I", block, 16)[0], crc32(header))

    def test_boot_uuid_binding(self):
        root = uuid4()
        template = "quiet root=PARTUUID={root_uuid}\n"
        self.assertEqual(layout.boot_command(template, root), f"quiet root=PARTUUID={str(root).upper()}\n")
        for bad in ("root=/dev/disk1", template + template, "root=x " + template):
            with self.assertRaises(ValueError):
                layout.boot_command(bad, root)
