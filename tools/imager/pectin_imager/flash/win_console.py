"""Bridge Imager's CONOUT$ progress to a pipe in a private, hidden console.

The Windows Imager 2.1 attaches to its parent's console and reopens both
output streams. Run this unprivileged reader with CREATE_NEW_CONSOLE.
"""
import ctypes as ct
from ctypes import wintypes as wt
import subprocess
import sys


class Buffer(ct.Structure):
    _fields_ = [("size", wt._COORD), ("cursor", wt._COORD), ("attr", wt.WORD),
                ("window", wt.SMALL_RECT), ("maxsize", wt._COORD)]


def main():
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    create = kernel.CreateFileW
    create.argtypes = (wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE)
    create.restype = wt.HANDLE
    info = kernel.GetConsoleScreenBufferInfo
    info.argtypes = (wt.HANDLE, ct.POINTER(Buffer))
    read = kernel.ReadConsoleOutputCharacterW
    read.argtypes = (wt.HANDLE, wt.LPWSTR, wt.DWORD, wt._COORD, ct.POINTER(wt.DWORD))
    handle = create("CONOUT$", 0xc0000000, 3, None, 3, 0, None)
    screen = Buffer()
    if not info(handle, ct.byref(screen)):
        raise ct.WinError(ct.get_last_error())
    mode = wt.DWORD()
    if kernel.GetConsoleMode(wt.HANDLE(handle), ct.byref(mode)):
        kernel.SetConsoleMode(wt.HANDLE(handle), mode.value | 4)
    first, previous = 0, ""
    with subprocess.Popen(sys.argv[1:], stdin=subprocess.DEVNULL,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as writer:
        while True:
            try:
                writer.wait(timeout=0.15)
            except subprocess.TimeoutExpired:
                pass
            if info(handle, ct.byref(screen)):
                width, top = screen.size.X, screen.cursor.Y
                start = max(0, min(first, top), top - 60)
                length = width * (top - start + 1)
                text = ct.create_unicode_buffer(length + 1)
                count = wt.DWORD()
                if read(handle, text, length, wt._COORD(0, start), ct.byref(count)):
                    for i in range(0, count.value, width):
                        line = text[i:i+width].rstrip()
                        if line and line != previous:
                            print(line, flush=True)
                            previous = line
                    first = top
            if writer.returncode is not None:
                return writer.returncode


if __name__ == "__main__":
    raise SystemExit(main())
