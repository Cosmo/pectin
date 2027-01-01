"""The kernel changes of kernel/patch.py, on a synthetic image. No kernelcache."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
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


class MemoryColors(unittest.TestCase):
    SITES = {0xFFFFFE000A03D9C0: (0xB94311B3, 0x0A100270), 0xFFFFFE000A045BC4: (0xB9431129, 0x0A0A0129),
             0xFFFFFE000A8464A0: (0xB90ED149,), 0xFFFFFE000A8464B0: (0x531E7529,)}
    FREE = patch.SHIM_VA + patch.SHIM_REGION - 0x100
    # Runs the inserted code for every page of a board and prints the colors, once per routine.
    PROGRAM = """
#include <stdio.h>
#include <stdlib.h>
unsigned released(unsigned page, unsigned shift), removed(unsigned page, unsigned shift);
int main(int c, char **v) {
    for (unsigned page = 0, shift = atoi(v[1]); page < 8u << shift; page++)
        if (released(page, shift) != removed(page, shift)) return 1;
        else putchar(released(page, shift));
}
"""

    def image(self):
        buf = bytearray(patch.va_to_fo(max(self.SITES)) + 4)
        for address, found in self.SITES.items():
            struct.pack_into(f"<{len(found)}I", buf, patch.va_to_fo(address), *found)
        return buf

    def test_colors_of_every_page(self):
        routines = patch.ASM_MEMORY_COLORS[patch.ASM_MEMORY_COLORS.index(".global pectin_color_of_released"):]
        entry = """.text
.globl _released
_released: str x19, [sp, #-16]!
    mov w16, w0
    mov w19, w1
    b pectin_color_of_released
va_released: mov w0, w16
    ldr x19, [sp], #16
    ret
.globl _removed
_removed: mov w10, w0
    mov w9, w1
    b pectin_color_of_removed
va_removed: mov w0, w9
    ret
"""
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "colors.s").write_text(entry + routines)
            (Path(folder) / "main.c").write_text(self.PROGRAM)
            subprocess.run(["clang", "-arch", "arm64", "-O1", "-o", "colors", "main.c", "colors.s"], cwd=folder, check=True)
            for gigabytes, shift in ((2, 14), (8, 16), (16, 17)):
                with self.subTest(gigabytes=gigabytes):
                    colors = subprocess.run([f"{folder}/colors", str(shift)], check=True, capture_output=True).stdout
                    pages = 8 << shift
                    self.assertEqual(len(colors), pages)
                    self.assertEqual({colors.count(c) for c in range(64)}, {pages // 64})
                    # a color has pages of one eighth and one L3 color
                    self.assertEqual(len({(c, page >> shift, page & 7) for page, c in enumerate(colors)}), 64)
                    first = [colors.index(c) for c in range(64)]
                    self.assertEqual([page & 7 for page in first], [c & 7 for c in range(64)])
                    eighths = [page >> shift for page in first]
                    for c in range(0, 64, 4):      # four neighbors, then another eighth
                        self.assertEqual(first[c:c + 4], list(range(first[c], first[c] + 4)))
                        self.assertNotEqual(eighths[c], eighths[(c + 4) % 64])
                    self.assertEqual(len({(e, page & 7) for e, page in zip(eighths, first)}), 64)

    def test_sites_lead_to_the_routines(self):
        buf = self.image()
        patch.apply_memory_colors(buf, self.FREE)
        for address in (0xFFFFFE000A03D9C0, 0xFFFFFE000A045BC4):
            load, jump = struct.unpack_from("<2I", buf, patch.va_to_fo(address))
            self.assertEqual((load >> 10 & 0xFFF) * 4, patch.VA_VM_COLORS & 0xFFF)
            self.assertTrue(self.FREE < target(address + 4, jump) < self.FREE + 0x100)
        store = 0xFFFFFE000A8464A0
        self.assertEqual(target(store, struct.unpack_from("<I", buf, patch.va_to_fo(store))[0]), self.FREE)

    def test_wrong_original_word_is_refused(self):
        for address, found in self.SITES.items():
            for i in range(len(found)):
                buf = self.image()
                struct.pack_into("<I", buf, patch.va_to_fo(address) + 4 * i, 0xD503201F)
                with self.subTest(address=hex(address), word=i), self.assertRaises(AssertionError):
                    patch.apply_memory_colors(buf, self.FREE)


if __name__ == "__main__":
    unittest.main()
