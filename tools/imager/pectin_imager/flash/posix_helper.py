"""Native sparse writer for Linux and macOS. Pass an open source descriptor, never a root output path."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import time

if __name__ == "__main__":
    sys.path.append(str(Path(__file__).resolve().parents[2]))

from pectin_imager import drives
from pectin_imager.flash import sparse, targets


def lock_source(path, *, writable=False):
    import fcntl

    stream = path.open("r+b" if writable else "rb", buffering=0)
    try:
        fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return stream
    except BaseException:
        stream.close()
        raise


def _command(address, digest):
    cmd = [sys.executable, "-IBS", str(Path(__file__).resolve()), address, digest]
    if sys.platform == "linux":
        return ["/usr/bin/pkexec", *cmd]
    if sys.platform != "darwin":
        raise ValueError("Unsupported flash platform.")
    script = """on run argv
set cmd to ""
repeat with arg in argv
set cmd to cmd & " " & quoted form of arg
end repeat
do shell script cmd with administrator privileges
end run"""
    return ["/usr/bin/osascript", "-e", script, *cmd]


def _is_root(peer):
    if sys.platform == "linux":
        return struct.unpack("3i", peer.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))[1] == 0
    uid, gid = ctypes.c_uint(), ctypes.c_uint()
    return ctypes.CDLL(None).getpeereid(peer.fileno(), ctypes.byref(uid), ctypes.byref(gid)) == 0 and uid.value == 0


def flash(source, image, disk, selection, notify):
    targets.refresh(disk, image.path, image.capacity)
    image.recheck()
    request = json.dumps([disk.key, disk.name, disk.capacity, disk.identity, selection.runs]).encode()
    if len(request) > 1 << 20:
        raise ValueError("Too many sparse ranges.")
    with tempfile.TemporaryDirectory(dir="/tmp") as folder, socket.socket(socket.AF_UNIX) as server:
        address = str(Path(folder) / "writer")
        server.bind(address)
        server.listen(1)
        server.settimeout(0.25)
        notify("Waiting for disk access", -1)
        with subprocess.Popen(_command(address, hashlib.sha256(request).hexdigest()),
                              stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL) as proc:
            deadline = time.monotonic() + 180
            while proc.poll() is None and time.monotonic() < deadline:
                try:
                    peer, _ = server.accept()
                    break
                except socket.timeout:
                    continue
            else:
                if proc.poll() is None:
                    proc.terminate()
                raise OSError("Disk access was not granted.")
            with peer, image.path.open("rb") as checked:
                if not _is_root(peer) or not os.path.samestat(os.fstat(checked.fileno()), os.fstat(source.fileno())):
                    raise ValueError("Writer identity or source changed.")
                image.recheck()
                socket.send_fds(peer, [b"I"], [checked.fileno()])
                peer.sendall(request + b"\n")
                receipt = None
                with peer.makefile("rb") as events:
                    for line in events:
                        label, value = json.loads(line)
                        if label == "error":
                            raise OSError(value)
                        if label == "receipt":
                            receipt = value
                        else:
                            notify(label, value)
            if proc.wait() or not isinstance(receipt, str) or not re.fullmatch("[0-9a-f]{64}", receipt):
                raise ValueError("No verified write receipt.")
            image.recheck()
            notify("Verified", 100)
            return receipt


def _number(fd, command, fmt):
    import fcntl

    return struct.unpack(fmt, fcntl.ioctl(fd, command, bytes(struct.calcsize(fmt))))[0]


def _open_disk(disk):
    current = targets.current(disk)
    device = targets.destination(current)
    flags = os.O_RDWR | os.O_EXCL | os.O_NOFOLLOW
    if sys.platform == "linux":
        if current.mounts:
            raise ValueError("Unmount all partitions on the selected drive first.")
        flags |= os.O_DIRECT
    elif sys.platform == "darwin":
        subprocess.run(["/usr/sbin/diskutil", "unmountDisk", device], check=True, timeout=60)
        if targets.current(disk).mounts:
            raise ValueError("The drive is still mounted.")
        device = "/dev/r" + disk.key
    else:
        raise ValueError("Unsupported host.")
    return os.fdopen(os.open(device, flags), "r+b", buffering=0)


def _write(source, disk, selection, notify):
    import fcntl

    original = os.fstat(source.fileno())
    if not stat.S_ISREG(original.st_mode) or original.st_size != disk.capacity:
        raise ValueError("Invalid source.")
    with _open_disk(disk) as target:
        fd = target.fileno()
        mode = os.fstat(fd).st_mode
        if sys.platform == "linux":
            # linux/fs.h: BLKSSZGET, BLKGETSIZE64 and BLKGETDISKSEQ.
            sector = _number(fd, 0x1268, "I")
            size = _number(fd, 0x80081272, "Q")
            sequence = _number(fd, 0x80081280, "Q")
            valid = stat.S_ISBLK(mode) and sequence == int((Path("/sys/class/block") / disk.key / "diskseq").read_text())
        else:
            # XNU bsd/sys/disk.h: DKIOCGETBLOCKSIZE, DKIOCGETBLOCKCOUNT.
            sector = _number(fd, 0x40046418, "I")
            size = _number(fd, 0x40086419, "Q") * sector
            valid = stat.S_ISCHR(mode)
            fcntl.fcntl(fd, fcntl.F_NOCACHE, 1)
        if not valid or sector != 512 or size != disk.capacity or targets.current(disk).mounts:
            raise ValueError("The selected disk changed.")

        def check():
            now = os.fstat(source.fileno())
            if (now.st_size, now.st_mtime_ns, now.st_ctime_ns) != (
                    original.st_size, original.st_mtime_ns, original.st_ctime_ns):
                raise ValueError("The image changed.")
            if sys.platform == "linux" and _number(fd, 0x80081280, "Q") != sequence:
                raise ValueError("The media changed.")

        return sparse.transfer(source, target, selection, notify, check)


def main(address, digest):
    if os.geteuid() != 0:
        return 1
    os.environ["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin"
    with socket.socket(socket.AF_UNIX) as client:
        client.connect(address)

        def send(label, value):
            client.sendall(json.dumps([label, value]).encode() + b"\n")

        try:
            marker, fds, _, _ = socket.recv_fds(client, 1, 1)
            if marker != b"I" or len(fds) != 1:
                raise ValueError("Missing image descriptor.")
            with os.fdopen(fds[0], "rb", buffering=0) as source, client.makefile("rb") as channel:
                request = channel.readline((1 << 20) + 1).removesuffix(b"\n")
                if hashlib.sha256(request).hexdigest() != digest:
                    raise ValueError("The confirmed flash plan changed.")
                key, name, capacity, identity, runs = json.loads(request)
                disk = drives.Drive(key, name, drives.size(capacity), identity)
                selection = sparse.plan(source, disk.capacity, tuple(map(tuple, runs)))
                receipt = _write(source, disk, selection, send)
                send("receipt", receipt)
        except Exception as exc:
            send("error", str(exc)[:1000])
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
