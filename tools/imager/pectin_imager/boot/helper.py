"""Privileged BOOT worker. All files on the host are saved by the calling user."""
import json
from pathlib import Path
import sys
import struct

if __name__ == "__main__":
    base = Path(__file__).resolve().parents[2]
    sys.path.extend([str(base), str(base / "recipes"), str(base.parents[1])])

from engine.core.boot_package import ARCHIVE_LIMIT, require, sha
from pectin_imager import drives

MAX = ARCHIVE_LIMIT


class Frames:
    """Length-delimited bytes on pkexec's standard pipes, never pickle."""
    def __init__(self, reader, writer):
        self.reader = reader
        self.writer = writer

    def send_bytes(self, data):
        self.writer.write(struct.pack("<I", len(data)))
        self.writer.write(data)
        self.writer.flush()

    def recv_bytes(self, limit):
        header = self.reader.read(4)
        require(len(header) == 4, "Administrator access cancelled or unavailable")
        size, = struct.unpack("<I", header)
        require(size <= limit, "Oversized BOOT message")
        data = self.reader.read(size)
        require(len(data) == size, "Interrupted BOOT message")
        return data


def serve(pipe, digest):
    from pectin_imager.boot import media, transaction

    def send(**data):
        pipe.send_bytes(json.dumps(data).encode())

    root_id = ""

    def save(data):
        send(backup=sha(data), root=root_id)
        pipe.send_bytes(data)
        require(pipe.recv_bytes(64) == sha(data).encode(), "Computer backup was not verified")

    try:
        pipe.send_bytes(b"ready")
        raw = pipe.recv_bytes(8192)
        require(sha(raw) == digest, "Changed BOOT request")
        args = json.loads(raw)
        blob = pipe.recv_bytes(MAX) if args["size"] else b""
        require(len(blob) == args["size"] and sha(blob) == args["digest"], "Changed BOOT input")
        disk = drives.Drive(*args["disk"])
        op = args["operation"]
        with media.opened(disk) as (image, part, root, refresh, current):
            root_id = str(part[4])
            if op in ("mount", "unmount"):
                require(sys.platform == "win32", "Use UDisks to mount BOOT on Linux")
                point = media.mount_windows(refresh(), root, op == "unmount")
                result = dict(point=point, message="BOOT  " + point if point else "Removed BOOT drive letter")
            else:
                metal, version = media.read_system(image, part, Path(args["cache"]))
                result = transaction.run(root, str(part[4]), metal, op, blob, args["approval"], refresh, save, disk.identity)
                result["version"] = version
                if op == "inspect":
                    result["point"] = media.windows_letter(current, root) if sys.platform == "win32" else str(root)
        send(result=result)
    except Exception as exc:
        send(error=str(exc)[:1000] or type(exc).__name__, root=root_id)
        return 1
    return 0


def main():
    if sys.platform == "win32":
        import _winapi as win
        from multiprocessing import connection
        from pectin_imager.flash.win_helper import inherited
        pid, channel, digest = sys.argv[1:]
        with connection.PipeConnection(inherited(pid, channel, win.FILE_TYPE_PIPE)) as pipe:
            return serve(pipe, digest)
    return serve(Frames(sys.stdin.buffer, sys.stdout.buffer), sys.argv[1])


if __name__ == "__main__":
    sys.exit(main())
