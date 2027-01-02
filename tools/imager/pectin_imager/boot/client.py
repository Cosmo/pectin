"""User-side selection, checksum verification and durable host recovery copies."""
from contextlib import contextmanager
from datetime import datetime
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from uuid import UUID

from engine.core.boot_package import BUILD, CMDLINE, CONFIG, require, sha
from engine.filesystem import volume_tools
from recipes.tools.imager_prepare import layout
from pectin_imager import drives, settings
from pectin_imager.flash import targets
from . import helper


def partition(drive):
    device = targets.destination(drive)
    return device + ("p2" if device[-1].isdigit() else "2")


def choices():
    return targets.eligible(drives.scan())


def selected(key, identity=""):
    rows = [d for d in choices() if d.key == key and (not identity or d.identity == identity)]
    require(len(rows) == 1, "Reconnect the external drive and refresh")
    return rows[0]


def pending(root):
    return settings.HOME / "recovery" / (str(UUID(root)) + ".pending")


def save(data, root=None):
    folder = settings.HOME / "recovery"
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    digest = sha(data)
    label = datetime.now().strftime("%Y%m%d-%H%M%S") + "-" + str(UUID(root))[:8] + "-" if root else ""
    path = folder / (label + digest + ".recovery.zip")
    if not path.exists():
        with tempfile.NamedTemporaryFile(dir=folder, delete=False) as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(f.name, path)
    require(not path.is_symlink() and sha(path.read_bytes()) == digest, "Recovery copy failed verification")
    if root:
        # A receipt clears this marker. Losing the process or drive leaves it for the next inspection.
        with tempfile.NamedTemporaryFile(dir=folder, delete=False) as f:
            f.write(path.name.encode("ascii"))
            f.flush()
            os.fsync(f.fileno())
        os.replace(f.name, pending(root))
    if sys.platform != "win32":
        fd = os.open(folder, os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
    return path


def load(path, backup):
    path = Path(path)
    require(not path.is_symlink() and path.is_file() and path.stat().st_size <= helper.MAX, "Invalid BOOT input")
    data = path.read_bytes()
    if backup:
        require(path.name.endswith(sha(data) + ".recovery.zip"), "Backup checksum mismatch")
    else:
        sidecar = path.with_name(path.name + ".sha256")
        require(path.name.endswith(".boot.zip") and sidecar.is_file() and sidecar.stat().st_size < 1024
                and sidecar.read_text(encoding="utf8").splitlines() == [sha(data) + "  " + path.name],
                "Choose a verified .boot.zip with its .sha256 file")
    return data


@contextmanager
def channel(digest):
    if sys.platform == "win32":
        import _winapi as win
        from multiprocessing import connection
        from pectin_imager.flash import win_helper
        parent, child = connection.Pipe()
        with parent, child:
            proc = win_helper.launch([str(os.getpid()), str(child.fileno()), digest], script=helper.__file__)
            try:
                require(parent in connection.wait([proc, parent], 60), "Administrator helper did not start")
                child.close()
                yield parent
                require(win.WaitForSingleObject(proc, 30000) == win.WAIT_OBJECT_0 and not win.GetExitCodeProcess(proc),
                        "Administrator helper failed")
            finally:
                win.CloseHandle(proc)
    else:
        require(sys.platform == "linux", "Attached updates require Windows or Linux")
        cmd = [sys.executable, "-IBS", str(Path(helper.__file__).resolve()), digest]
        if os.geteuid() != 0:
            cmd = ["/usr/bin/pkexec", *cmd]
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            yield helper.Frames(proc.stdout, proc.stdin)
            require(proc.wait(timeout=30) == 0, "BOOT helper failed")


def linux_boot(drive):
    device = targets.destination(drive)
    part = partition(drive)
    tree = json.loads(drives.read("lsblk", "-Jbo", "NAME,PATH,PARTTYPE,SIZE,FSTYPE,LABEL,MOUNTPOINTS", device))
    disk, = tree["blockdevices"]
    rows = disk.get("children", [])
    require([str(r["parttype"]).upper() for r in rows] == [layout.STORE, layout.EFI, layout.APFS, layout.ISC]
            and rows[1]["path"] == part and rows[1]["size"] == layout.BOOT and rows[1]["fstype"] == "vfat"
            and rows[1]["label"] == "BOOT", "Expected a Pectin BOOT partition")
    points = [p for p in rows[1].get("mountpoints", ()) or () if p]
    require(len(points) <= 1, "BOOT has multiple mount points")
    return points[0] if points else ""


def linux_mount(drive, unmount):
    point = linux_boot(drive)
    require(bool(point) == unmount, "BOOT mount changed. Refresh and try again.")
    targets.current(drive)
    cmd = ["/usr/bin/udisksctl", "unmount" if unmount else "mount", "-b", partition(drive)]
    return {"message": subprocess.check_output(cmd, text=True).strip()}


def desktop_request(drive, op, value, approval):
    """Refresh BOOT state after selection or a mount operation, without a second Windows UAC."""
    if sys.platform == "linux" and op in ("inspect", "mount", "unmount"):
        if op != "inspect":
            perform(drive, op)
            drive = targets.current(drive)
        point = linux_boot(drive)
        if not point:
            return dict(point="", message="")
        try:
            return perform(drive)
        except Exception as exc:
            return dict(point=point, error=str(exc))
    if op in ("package", "restore"):
        return perform(drive, op, load(value, op == "restore"), approval)
    require(op in ("inspect", "mount", "unmount"), "Unsupported BOOT request")
    return perform(drive, op)


def perform(drive, op="inspect", data=b"", approval=""):
    if sys.platform == "linux" and op in ("mount", "unmount"):
        return linux_mount(drive, op == "unmount")
    cache = settings.paths()["cache"]
    if op not in ("mount", "unmount"):
        require(volume_tools.cached(cache), "Build an image or run setup to prepare the APFS reader")
    if sys.platform == "linux":
        part = partition(drive)
        if not any(m for m in drive.mounts if m):
            raise ValueError(f"Mount BOOT first ({part})")
    targets.guard(drive, settings.HOME / "recovery")
    raw = json.dumps(dict(disk=[drive.key, drive.name, drive.capacity, drive.identity], operation=op,
                          cache=str(cache), approval=approval, size=len(data), digest=sha(data))).encode()
    backup = None
    try:
        with channel(sha(raw)) as pipe:
            require(pipe.recv_bytes(16) == b"ready", "Could not start the BOOT helper")
            pipe.send_bytes(raw)
            if data:
                pipe.send_bytes(data)
            while True:
                reply = json.loads(pipe.recv_bytes(1 << 20))
                if "error" in reply:
                    marker = pending(reply["root"]) if reply.get("root") else None
                    if marker and marker.is_file() and not backup:
                        raise ValueError(reply["error"] + ". Check the last recovery copy in " + str(marker.parent))
                    raise ValueError(reply["error"])
                if "backup" not in reply:
                    result = reply["result"]
                    if backup:
                        result["backup"] = str(backup)
                    if result.get("root"):
                        marker = pending(result["root"])
                        if backup or (op == "restore" and (approval or result["message"] == "No changes")):
                            marker.unlink(missing_ok=True)
                        elif op == "inspect" and marker.is_file():
                            result.pop("snapshot", None)
                            result["message"] = "Previous operation interrupted. Review the backup before continuing."
                            result["backup"] = str(marker.parent)
                    return result
                require(approval and not backup, "Unexpected backup request")
                snapshot = pipe.recv_bytes(helper.MAX)
                require(sha(snapshot) == reply["backup"], "Incomplete recovery data")
                backup = save(snapshot, reply["root"])
                pipe.send_bytes(reply["backup"].encode())
    except Exception as error:
        if backup:
            raise ValueError(f"{error}\nBackup: {backup}") from error
        if isinstance(error, EOFError):
            raise OSError("Lost contact with the BOOT helper") from error
        raise


def arguments(parser):
    parser.add_argument("disk", help="External drive ID from drives")
    choice = parser.add_mutually_exclusive_group()
    for key in ("package", "restore", "config", "cmdline"):
        choice.add_argument("--" + key, type=Path)
    choice.add_argument("--mount", action="store_true")
    choice.add_argument("--unmount", action="store_true")
    choice.add_argument("--show", choices=[CONFIG, CMDLINE])
    parser.add_argument("--confirm", help="Repeat a reviewed change with its confirmation code")


def command(args):
    disk = selected(args.disk)
    op, data = "inspect", b""
    if args.package or args.restore:
        op = "restore" if args.restore else "package"
        data = load(args.package or args.restore, bool(args.restore))
    elif args.config or args.cmdline:
        op = CONFIG if args.config else CMDLINE
        path = args.config or args.cmdline
        require(path.is_file() and path.stat().st_size <= 65536, "Expected a small text file")
        data = path.read_bytes()
    elif args.mount or args.unmount:
        op = "mount" if args.mount else "unmount"
    if not args.show:
        print(disk, flush=True)
    result = perform(disk, op, data, args.confirm or "")
    if args.show:
        sys.stdout.buffer.write(result[args.show.split(".")[0]].encode())
        return
    if "root" in result:
        print("macOS", result["version"], BUILD, "  PARTUUID", result["root"])
        print("Kernel", result["kernel"], "\nMetal ", result["metal"])
    for key, label in (("target", "Target kernel"), ("targetMetal", "Target Metal"), ("backup", "Backup"),
                       ("folder", "BOOT folder"), ("script", "Installer SHA-256"),
                       ("launcher", "BOOT/update.sh SHA-256")):
        if key in result:
            print(label, result[key])
    print(result["message"])
    if result.get("launch") and "token" not in result:
        code = result["script"][:24].upper()
        print("Pectin Manager → Software Update    " + " ".join(code[i:i+4] for i in range(0, 24, 4)))
        print("Or mount BOOT on the Pi and run in Terminal using the actual mount path")
        if result["launch"].endswith(" install"):
            print("bash /Volumes/BOOT/update.sh check")
        print(result["launch"])
    if "token" in result:
        print("Repeat with --confirm", result["token"])
