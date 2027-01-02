"""Windows handle ownership and volume locks for Sparse Flash."""
from contextlib import ExitStack, contextmanager
import ctypes
import os
import re
import struct

from . import sparse, targets

# Windows SDK winioctl.h
DEVICE_NUMBER = 0x2D1080
CHECK_VERIFY = 0x2D4800
GET_LENGTH = 0x7405C
GET_GEOMETRY = 0x70000
IS_WRITABLE = 0x70024
UPDATE_PROPERTIES = 0x70140
LOCK_VOLUME = 0x90018
DISMOUNT_VOLUME = 0x90020


def stream(handle, *, writable=False):
    import _winapi
    import msvcrt

    try:
        fd = msvcrt.open_osfhandle(handle, os.O_BINARY | (os.O_RDWR if writable else os.O_RDONLY))
    except Exception:
        _winapi.CloseHandle(handle)
        raise
    return os.fdopen(fd, "r+b" if writable else "rb", buffering=0)


def lock_source(path, *, writable=False):
    """Deny other writers from validation through consent and UAC."""
    import _winapi as win

    access = win.GENERIC_READ | (win.GENERIC_WRITE if writable else 0)
    return stream(win.CreateFile(str(path), access, 1, 0, win.OPEN_EXISTING, 0, 0), writable=writable)


def open_target(path):
    import _winapi as win

    # FILE_FLAG_NO_BUFFERING keeps the verification pass out of the Windows file cache.
    return stream(win.CreateFile(path, win.GENERIC_READ | win.GENERIC_WRITE, 1, 0,
                                 win.OPEN_EXISTING, 0x20000000, 0), writable=True)


def control(handle, code, fmt=""):
    from ctypes import wintypes as w

    ioctl = ctypes.WinDLL("kernel32", use_last_error=True).DeviceIoControl
    ioctl.argtypes = (w.HANDLE, w.DWORD, ctypes.c_void_p, w.DWORD, ctypes.c_void_p, w.DWORD,
                      ctypes.POINTER(w.DWORD), ctypes.c_void_p)
    ioctl.restype = w.BOOL
    length = struct.calcsize(fmt)
    output = ctypes.create_string_buffer(length) if length else None
    returned = w.DWORD()
    if not ioctl(handle, code, None, 0, output, length, ctypes.byref(returned), None):
        raise ctypes.WinError(ctypes.get_last_error())
    if returned.value != length:
        raise OSError(f"Unexpected response for disk control {code:#x}.")
    if output is not None:
        return struct.unpack(fmt, output.raw)


def verify_handle(handle, disk):
    kind, number, partition = control(handle, DEVICE_NUMBER, "<III")
    if (kind != 7 or str(number) != disk.key or partition not in (0, 0xffffffff)
            or control(handle, GET_LENGTH, "<Q") != (disk.capacity,)
            or control(handle, GET_GEOMETRY, "<20xI") != (512,)):
        raise ValueError("The physical disk or sector size changed.")
    control(handle, IS_WRITABLE)
    return control(handle, CHECK_VERIFY, "<I")


def volume_name(mount):
    from ctypes import wintypes as w

    lookup = ctypes.WinDLL("kernel32", use_last_error=True).GetVolumeNameForVolumeMountPointW
    lookup.argtypes = (w.LPCWSTR, w.LPWSTR, w.DWORD)
    lookup.restype = w.BOOL
    result = ctypes.create_unicode_buffer(128)
    if not lookup(mount, result, len(result)):
        raise ctypes.WinError(ctypes.get_last_error())
    return result.value


def volume_paths(mounts):
    volumes = sorted({p[:-1] for p in mounts if re.fullmatch(
        r"\\\\\?\\Volume\{[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\}\\", p)})
    if mounts and not volumes:
        raise ValueError("Windows did not identify the volumes to lock.")
    for mount in mounts:
        if mount[:-1] not in volumes and volume_name(mount).casefold() not in {
                (p + "\\").casefold() for p in volumes}:
            raise ValueError("A mount point does not match the selected volumes.")
    return volumes


@contextmanager
def lock_volumes(disk):
    import _winapi as win

    with ExitStack() as locks:
        handles = []
        for path in volume_paths(disk.mounts):
            handle = win.CreateFile(path, win.GENERIC_READ | win.GENERIC_WRITE, 3, 0, win.OPEN_EXISTING, 0, 0)
            locks.callback(win.CloseHandle, handle)
            if control(handle, DEVICE_NUMBER, "<III")[:2] != (7, int(disk.key)):
                raise ValueError("A volume moved to another disk.")
            control(handle, LOCK_VOLUME)
            handles.append(handle)
        # Never dismount if another volume failed to lock. Closing releases the locks.
        for handle in handles:
            control(handle, DISMOUNT_VOLUME)
        yield


def write_disk(source, disk, selection, notify):
    """One held disk handle, no retries, no reopening by disk number during the transfer."""
    import msvcrt

    if selection.capacity != disk.capacity:
        raise ValueError("The flash plan does not fit the selected drive.")
    device = targets.destination(targets.current(disk))
    with open_target(device) as target:
        handle = msvcrt.get_osfhandle(target.fileno())
        counter = verify_handle(handle, disk)
        current = targets.current(disk)

        def check():
            if control(handle, CHECK_VERIFY, "<I") != counter:
                raise ValueError("The media in the reader changed.")

        with lock_volumes(current):
            check()
            receipt = sparse.transfer(source, target, selection, notify, check)
        control(handle, UPDATE_PROPERTIES)
        return receipt
