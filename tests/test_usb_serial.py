"""Release-independent checks for moving Apple's USB serial drivers."""
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "kernel"))
import usb_serial as serial

BASE = 0xFFFFFE0007004000


def collection(pointers, size=0x4000):
    """One page of pointers at BASE, with its start entry behind it."""
    image = bytearray(size + 0x40)
    order = sorted(pointers)
    for offset, after in zip(order, [*order[1:], None]):
        struct.pack_into("<Q", image, offset, pointers[offset] | (after - offset >> 2 if after else 0) << 51)
    struct.pack_into("<I", image, size + 4, 8)  # starts_offset
    struct.pack_into("<2I", image, size + 8, 1, 8)
    struct.pack_into("<IHHQIHH", image, size + 16, 24, size, 8, 0, 0, 1, order[0])
    result = serial.Collection.__new__(serial.Collection)
    result.image, result.base, result.fixups = image, BASE, size
    result.mapped = [(BASE, 0, size)]
    return result


class PointerTests(unittest.TestCase):
    def test_neighbors_keep_their_pointers(self):
        kernel = collection({0x10: 1, 0x104: 2, 0x200: 3})
        inside, everything = serial.Segment(BASE + 0x100, 0x80), serial.Segment(BASE, 0x4000)
        kernel.replace_pointers(inside, {BASE + 0x108: 7, BASE + 0x140: 8})
        self.assertEqual([(a - BASE, v & serial.TARGET_MASK) for a, v in kernel.pointers(everything)],
                         [(0x10, 1), (0x108, 7), (0x140, 8), (0x200, 3)])

    def test_first_and_last_pointer(self):
        kernel = collection({0x10: 1})
        everything = serial.Segment(BASE, 0x4000)
        kernel.replace_pointers(everything, {})
        self.assertEqual(kernel.pointers(everything), [])
        kernel.replace_pointers(everything, {BASE + 0x20: 5})
        self.assertEqual(kernel.pointers(everything), [(BASE + 0x20, 5)])


class CodeTests(unittest.TestCase):
    segments = {"__TEXT_EXEC": serial.Segment(0x10000, 0x100), "__DATA": serial.Segment(0x30040, 0x80)}

    def test_address_pair(self):
        # adrp x8, 0x30000; add x8, x8, #0x48
        code = serial.relocate_code([0x90000108, 0x91012108], 0x10000, self.segments,
                                    {"__TEXT_EXEC": 0x4000, "__DATA": 0x5FD0})
        # From page 0x14000: adrp x8, 0x36000; add x8, x8, #0x18
        self.assertEqual(code, [0xD0000108, 0x91006108])

    def test_reject_branch_out_of_the_code(self):
        with self.assertRaises(ValueError):
            serial.relocate_code([0x14000100], 0x10000, self.segments, {"__TEXT_EXEC": 0, "__DATA": 0})


class AddressTests(unittest.TestCase):
    def test_kmod_info(self):
        contents = bytearray(200)
        struct.pack_into("<Q", contents, serial.KMOD_INFO_ADDRESS, BASE)
        moved = serial.own_address(bytes(contents), "__DATA", BASE, {"__TEXT": 0x1000})
        self.assertEqual(struct.unpack_from("<Q", moved, serial.KMOD_INFO_ADDRESS)[0], BASE + 0x1000)
        struct.pack_into("<Q", contents, 8, BASE)
        with self.assertRaises(ValueError):
            serial.own_address(bytes(contents), "__DATA", BASE, {"__TEXT": 0x1000})
        with self.assertRaises(ValueError):
            serial.own_address(bytes(contents), "__DATA_CONST", BASE, {"__TEXT": 0x1000})


if __name__ == "__main__":
    unittest.main()
