"""Positioned operations on private installer files, including Windows Python."""
import os
import sys
from threading import Lock


def release_pages(stream, start, length):
    """Let Linux reclaim completed 256 MiB ranges of installer files early."""
    if sys.platform != "linux" or not hasattr(os, "posix_fadvise"):
        return
    window = 256 << 20
    first, last = start // window, (start + length) // window
    if first < last:
        try:
            os.posix_fadvise(stream.fileno(), first * window, (last - first) * window,
                            os.POSIX_FADV_DONTNEED)
        except OSError:
            # Hints can be unsupported on shared filesystems. Never skip a read or check.
            pass


def allocate(stream, size):
    """Extend an empty private file without writing zeros across the entire image."""
    sparse(stream)
    stream.seek(size - 1)
    stream.write(b"\0")
    stream.seek(0)


def sparse(stream):
    """Allow holes in private NTFS images. POSIX files already support sparse writes."""
    if sys.platform != "win32":
        return
    import ctypes
    import msvcrt
    from ctypes import wintypes

    # winioctl.h: CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 49, METHOD_BUFFERED, FILE_SPECIAL_ACCESS).
    set_sparse = 0x900C4
    ioctl = ctypes.WinDLL("kernel32", use_last_error=True).DeviceIoControl
    ioctl.argtypes = (wintypes.HANDLE, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD,
                      ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p)
    ioctl.restype = wintypes.BOOL
    handle = msvcrt.get_osfhandle(stream.fileno())
    if not ioctl(handle, set_sparse, None, 0, None, 0, ctypes.byref(wintypes.DWORD()), None):
        raise ctypes.WinError(ctypes.get_last_error())


def _positioned(operation, fd, value, offset):
    # The writer owns the descriptor. Restore its position even on a short or failed I/O.
    with _lock:
        saved = os.lseek(fd, 0, os.SEEK_CUR)
        try:
            os.lseek(fd, offset, os.SEEK_SET)
            return operation(fd, value)
        finally:
            os.lseek(fd, saved, os.SEEK_SET)


_lock = Lock()
fsync = os.fsync


def pread(fd, size, offset):
    if hasattr(os, "pread"):
        return os.pread(fd, size, offset)
    return _positioned(os.read, fd, size, offset)


def pwrite(fd, data, offset):
    if hasattr(os, "pwrite"):
        return os.pwrite(fd, data, offset)
    return _positioned(os.write, fd, data, offset)
