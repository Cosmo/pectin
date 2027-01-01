"""One UAC request per confirmation. Exchange JSON bytes over a private Windows pipe."""
import ctypes
import hashlib
import json
from multiprocessing import connection
import os
from pathlib import Path
import re
import subprocess
import sys

if __name__ == "__main__":
    # The helper runs with -I -S. Only the local Imager and standard library are needed.
    sys.path.append(str(Path(__file__).resolve().parents[2]))

from pectin_imager import drives
from pectin_imager.flash import sparse, targets, windows

LIMIT = 1 << 20


def launch(args, *, script=__file__):
    from ctypes import wintypes as w

    class ExecuteInfo(ctypes.Structure):
        _fields_ = [
            ("cbSize", w.DWORD), ("fMask", w.ULONG), ("hwnd", w.HWND), ("verb", w.LPCWSTR),
            ("file", w.LPCWSTR), ("parameters", w.LPCWSTR), ("directory", w.LPCWSTR),
            ("show", ctypes.c_int), ("instance", w.HINSTANCE), ("idList", ctypes.c_void_p),
            ("className", w.LPCWSTR), ("key", w.HKEY), ("hotKey", w.DWORD),
            ("icon", w.HANDLE), ("process", w.HANDLE),
        ]

    execute = ctypes.WinDLL("shell32", use_last_error=True).ShellExecuteExW
    execute.argtypes = (ctypes.POINTER(ExecuteInfo),)
    execute.restype = w.BOOL
    info = ExecuteInfo(cbSize=ctypes.sizeof(ExecuteInfo), fMask=0x40 | 0x100,  # NOCLOSEPROCESS | NOASYNC
                       verb="runas", file=sys._base_executable, show=0,
                       parameters=subprocess.list2cmdline(["-IBS", str(Path(script).resolve()), *args]))
    if not execute(ctypes.byref(info)):
        raise ctypes.WinError(ctypes.get_last_error())
    if not info.process:
        raise OSError("Windows did not return a writer process.")
    return info.process


def flash(source, image, disk, selection, notify):
    """Keep the original read lock alive. Never reopen an image path as Administrator."""
    import _winapi as win
    import msvcrt

    targets.refresh(disk, image.path, image.capacity)
    image.recheck()
    if not os.path.samestat(os.fstat(source.fileno()), image.path.lstat()):
        raise ValueError("The locked image changed.")
    request = json.dumps([disk.key, disk.name, disk.capacity, disk.identity, selection.runs]).encode()
    if len(request) > LIMIT:
        raise ValueError("Too many sparse ranges for one flash operation.")
    notify("Waiting for Administrator access", -1)
    parent, child = connection.Pipe()
    with parent, child:
        process = launch([str(os.getpid()), str(child.fileno()), str(msvcrt.get_osfhandle(source.fileno())),
                          hashlib.sha256(request).hexdigest()])
        try:
            if parent not in connection.wait([process, parent], 45) or parent.recv_bytes(16) != b"ready":
                raise OSError("Windows could not start the sparse writer.")
            child.close()
            parent.send_bytes(request)
            while True:
                label, value = json.loads(parent.recv_bytes(8192))
                if label == "error":
                    raise OSError(value)
                if label == "receipt":
                    if (not re.fullmatch("[0-9a-f]{64}", value)
                            or win.WaitForSingleObject(process, 30000) != win.WAIT_OBJECT_0
                            or win.GetExitCodeProcess(process) != 0):
                        raise OSError("Sparse writer did not finish successfully.")
                    notify("Verified", 100)
                    return value
                notify(label, value)
        finally:
            win.CloseHandle(process)


def inherited(pid, handle, kind):
    """Duplicate a GUI-owned handle without inheriting any other process resources."""
    import _winapi as win
    from multiprocessing.reduction import duplicate

    parent = win.OpenProcess(win.PROCESS_DUP_HANDLE, False, int(pid))
    try:
        if kind == win.FILE_TYPE_DISK:
            # The parent may have fitted a private copy with a writable handle.
            # Pass only read access to the elevated process.
            result = win.DuplicateHandle(parent, int(handle), win.GetCurrentProcess(), win.GENERIC_READ, False, 0)
        else:
            result = duplicate(int(handle), source_process=parent)
    finally:
        win.CloseHandle(parent)
    if win.GetFileType(result) != kind:
        win.CloseHandle(result)
        raise ValueError("Unexpected Windows handle type.")
    return result


def main(pid, channel, image, digest):
    import _winapi as win

    with connection.PipeConnection(inherited(pid, channel, win.FILE_TYPE_PIPE)) as pipe:
        def send(label, value):
            pipe.send_bytes(json.dumps([label, value]).encode())

        try:
            with windows.stream(inherited(pid, image, win.FILE_TYPE_DISK)) as source:
                pipe.send_bytes(b"ready")
                request = pipe.recv_bytes(LIMIT)
                if hashlib.sha256(request).hexdigest() != digest:
                    raise ValueError("The confirmed flash plan changed.")
                key, name, capacity, identity, runs = json.loads(request)
                disk = drives.Drive(key, name, drives.size(capacity), identity)
                selection = sparse.plan(source, disk.capacity, tuple(map(tuple, runs)))
                send("Locking the drive", -1)
                receipt = windows.write_disk(source, disk, selection, send)
                send("receipt", receipt)
        except Exception as exc:
            send("error", str(exc)[:1000])
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
