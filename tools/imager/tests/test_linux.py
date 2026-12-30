import ctypes
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from pectin_imager.source import ROOT


@unittest.skipUnless(sys.platform == "linux" and shutil.which("g++"), "Linux compiler required")
class LinuxSupportTests(unittest.TestCase):
    def test_overlapping_ranges(self):
        source = ROOT / "recipes/kernel/interfaces/linux_memmove.cpp"
        with tempfile.TemporaryDirectory() as tmp:
            obj = Path(tmp) / "support.o"
            lib = Path(tmp) / "support.so"
            subprocess.run(["g++", "-ffreestanding", "-fno-builtin", "-fPIC", "-O2",
                            "-Dmemmove=move_test", "-c", source, "-o", obj], check=True)
            wrapper = b"""
#include <stddef.h>
extern "C" void *move_test(void *, const void *, size_t) noexcept;
extern "C" void *run(void *d, const void *s, size_t n) { return move_test(d, s, n); }
"""
            subprocess.run(["g++", "-shared", "-fPIC", obj, "-x", "c++", "-", "-o", lib],
                           check=True, input=wrapper)
            move = ctypes.CDLL(str(lib)).run
            move.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
            move.restype = ctypes.c_void_p
            for dest, src, n in ((2, 0, 6), (0, 2, 6), (0, 0, 8), (0, 1, 0), (0, 4, 4)):
                buf = ctypes.create_string_buffer(b"01234567")
                expected = bytearray(buf.raw)
                expected[dest:dest+n] = expected[src:src+n]
                addr = ctypes.addressof(buf)
                self.assertEqual(move(addr + dest, addr + src, n), addr + dest)
                self.assertEqual(buf.raw, expected)
