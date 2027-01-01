"""The kernel changes of kernel/patch.py, on a synthetic image. No kernelcache."""
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "kernel"))
import patch


FIRST = 0xFFFFFE000A49EFB0   # filt_wlupdate
ORIGINAL = (0x3942CE88, 0x7100151F, 0x54000721, 0xF8498288, 0xF100011F, 0x1A9F07E8, 0x14000036)
WRITTEN = (0x3942DA8A, 0x2A0A0108, 0x35FFFCA8, 0x14000039)   # replaces ORIGINAL[1:5]
IDLE_EXIT, NO_SERVICER = 0xFFFFFE000A49EF50, 0xFFFFFE000A49F0A4


def signed(value, bits):
    return value - (1 << bits) if value >> (bits - 1) else value


def target(address, word):
    """Address that a B or a 32-bit CBNZ at `address` goes to. Decoded here, apart from the patch."""
    if word & 0x7F000000 == 0x35000000:    # CBNZ Wt: imm19 in bits 5..23
        offset = signed((word >> 5) & 0x7FFFF, 19)
    elif word >> 26 == 0x5:                # B: imm26
        offset = signed(word & 0x3FFFFFF, 26)
    else:
        raise ValueError(f"Neither cbnz nor b: {word:#x}")
    return address + 4 * offset


def image(replaced=None):
    """A zero image with the seven words of filt_wlupdate, some replaced by offset."""
    buf = bytearray(patch.va_to_fo(FIRST) + 7 * 4)
    struct.pack_into("<7I", buf, patch.va_to_fo(FIRST),
                     *((replaced or {}).get(offset, word) for offset, word in enumerate(ORIGINAL)))
    return buf


def words(buf):
    return struct.unpack_from("<7I", buf, patch.va_to_fo(FIRST))


class WorkloopGuess(unittest.TestCase):
    def test_words_and_targets(self):
        buf = image()
        patch.apply_workloop_guess(buf)
        # A failure names the word. The first is kept, the last two are no longer reached.
        self.assertEqual(words(buf), ORIGINAL[:1] + WRITTEN + ORIGINAL[5:])
        at = patch.va_to_fo(FIRST)
        struct.pack_into("<4I", buf, at + 4, *ORIGINAL[1:5])   # put the four words back
        self.assertTrue(buf == image())                         # then nothing else changed
        cbnz, jump = WRITTEN[2:]
        self.assertEqual(target(FIRST + 12, cbnz), IDLE_EXIT)
        self.assertEqual(target(FIRST + 16, jump), NO_SERVICER)

    def test_wrong_original_word_changes_nothing(self):
        for offset in range(7):
            for value in (ORIGINAL[offset] ^ 4, 0xD503201F):
                buf = image({offset: value})
                before = bytes(buf)
                with self.subTest(offset=offset, value=value), self.assertRaises(AssertionError) as refused:
                    patch.apply_workloop_guess(buf)
                self.assertIn("filt_wlupdate", str(refused.exception))
                self.assertEqual(buf == before, True)


if __name__ == "__main__":
    unittest.main()
