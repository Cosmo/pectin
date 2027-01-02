"""Positioned operations on private installer files, including Windows Python."""
import os
import shutil
import stat
import struct
import sys
from itertools import chain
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


def _control(stream, code, request=None, capacity=0):
    import ctypes
    import msvcrt
    from ctypes import wintypes

    ioctl = ctypes.WinDLL("kernel32", use_last_error=True).DeviceIoControl
    ioctl.argtypes = (wintypes.HANDLE, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD,
                      ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p)
    ioctl.restype = wintypes.BOOL
    output = ctypes.create_string_buffer(capacity) if capacity else None
    returned = wintypes.DWORD()
    handle = msvcrt.get_osfhandle(stream.fileno())
    ok = ioctl(handle, code, request, len(request or b""), output, capacity, ctypes.byref(returned), None)
    if not ok:
        error = ctypes.get_last_error()
        if error != 234 or not returned.value:  # ERROR_MORE_DATA with a partial page
            raise ctypes.WinError(error)
    return (output.raw[:returned.value] if output else b""), not ok


def sparse(stream):
    """Allow holes in private NTFS images. POSIX files already support sparse writes."""
    if sys.platform == "win32":
        _control(stream, 0x900C4)  # FSCTL_SET_SPARSE


def _allocated(stream, start, end):
    """Query NTFS on this handle. Windows may round the requested range outwards."""
    while start < end:
        # winioctl.h: FSCTL_QUERY_ALLOCATED_RANGES, FILE_ALLOCATED_RANGE_BUFFER[].
        page, more = _control(stream, 0x940CF, struct.pack("<qq", start, end - start), 64 << 10)
        if len(page) % 16 or (more and not page):
            raise OSError("Invalid Windows allocation map.")
        for offset, length in struct.iter_unpack("<qq", page):
            stop = offset + length
            if offset < 0 or length <= 0 or stop <= start:
                raise OSError("Invalid Windows allocation range.")
            if offset >= end:
                return
            yield max(start, offset), min(end, stop)
            start = stop
            if start >= end:
                return
        if not more:
            return


def logical_blocks(stream, length, chunk):
    """Yield logical bytes, substituting zeros only for holes reported by NTFS."""
    pos = stream.tell()
    end = pos + length
    info = os.fstat(stream.fileno())
    if length < 0 or chunk <= 0 or end > info.st_size:
        raise ValueError(f"Invalid file region at byte {pos} in {stream.name}")
    if sys.platform == "win32" and info.st_file_attributes & stat.FILE_ATTRIBUTE_SPARSE_FILE:
        ranges = _allocated(stream, pos, end)
    else:
        ranges = ((pos, end),)
    zeros = bytes(chunk)
    try:
        for begin, stop in chain(ranges, ((end, end),)):
            while pos < begin:
                count = min(chunk, begin - pos)
                pos += count
                stream.seek(pos)
                yield zeros[:count]
            while pos < stop:
                count = min(chunk, stop - pos)
                data = stream.read(count)
                if len(data) != count:
                    raise OSError("Short image read")
                pos += count
                yield data
    except OSError as exc:
        location = f"byte {pos:,} in {stream.name}"
        if not isinstance(stream.name, int):
            location += f" ({shutil.disk_usage(stream.name).free:,} bytes free)"
        raise OSError(f"Image read failed at {location}: {exc}") from exc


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
