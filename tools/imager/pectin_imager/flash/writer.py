"""Run the native Raspberry Pi Imager 2.1.0 CLI with its normal privilege helper."""
from collections import deque
from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import urllib.request

from .. import service, settings
from . import targets

VERSION = "2.1.0"
WINDOWS = {
    "rpi-imager.exe": "9a397918e46331bc5752f96a94bc35f5c64873d87873ee954676406521208db9",
    "rpi-imager-writer.exe": "a8fd236c1322d1cb89e1f6798eb44ece33bab1d164220941d20ebd89fd770680",
}
APPIMAGE = "imager-cli_2.1.0_amd64.AppImage"
APPIMAGE_SHA = "c7433d8bddbe91fa0a87dd22a89a1fda8bc70cbc63735eaa87239a78d9acbad2"
RELEASE = "https://github.com/raspberrypi/rpi-imager/releases/download/v2.1.0/"
MAC_REQUIREMENT = ('anchor apple generic and identifier "com.raspberrypi.rpi-imager" '
                   'and certificate leaf[subject.OU] = "8RDZTRXE62"')
PROGRESS = re.compile(r"^(Writing|Verifying):\s*\[[^]]*]\s*(\d{1,3})\s*%")
ANSI = re.compile(r"\x1b\[[0-9;]*[a-zA-Z]")


class ImagerUnavailable(ValueError):
    """The user needs the supported Raspberry Pi Imager installation."""


@dataclass(frozen=True)
class Writer:
    executable: Path
    switches: tuple = ("--cli",)

    def command(self, *args):
        return [str(self.executable), *self.switches, *args]


def check_binary(path, expected):
    if path.is_symlink() or not path.is_file():
        raise ImagerUnavailable(f"Missing Raspberry Pi Imager {VERSION} component at {path}.")
    with path.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != expected:
            raise ImagerUnavailable(f"Unrecognized {path.name}. Install the official Raspberry Pi Imager {VERSION}.")


def linux_appimage(download):
    path = settings.HOME / "imager" / APPIMAGE
    if download and not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
            staged = Path(tmp) / APPIMAGE
            with urllib.request.urlopen(RELEASE + APPIMAGE, timeout=45) as response, staged.open("xb") as output:
                while block := response.read(1 << 20):
                    if output.tell() + len(block) > 128 << 20:
                        raise ValueError("Unexpected Imager download size.")
                    output.write(block)
            check_binary(staged, APPIMAGE_SHA)
            staged.chmod(0o755)
            os.link(staged, path)
    check_binary(path, APPIMAGE_SHA)
    return Writer(path, ("--appimage-extract-and-run",))


def mac_app(bundle):
    if not bundle.is_dir():
        raise ImagerUnavailable(f"Install Raspberry Pi Imager {VERSION} in /Applications first.")
    verified = subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "-R", "=" + MAC_REQUIREMENT, bundle],
                              capture_output=True, timeout=45)
    if verified.returncode:
        raise ImagerUnavailable("The Raspberry Pi Imager app signature could not be verified.")
    return Writer(bundle / "Contents/MacOS/rpi-imager")


def locate(download=False):
    if sys.platform == "win32":
        folder = Path(os.environ["ProgramFiles"]) / "Raspberry Pi Ltd/Imager"
        for name, digest in WINDOWS.items():
            check_binary(folder / name, digest)
        return Writer(folder / "rpi-imager.exe")
    if sys.platform == "darwin":
        return mac_app(Path("/Applications/Raspberry Pi Imager.app"))
    if sys.platform == "linux":
        if os.uname().machine != "x86_64":
            raise ValueError("Use x86-64 Linux for flashing.")
        return linux_appimage(download)
    raise ValueError("Unsupported flashing host.")


def launch_args(writer, *args):
    environment = service.child_environment()
    for key in ("DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS",
                "XDG_RUNTIME_DIR", "XDG_SESSION_ID", "XDG_SESSION_TYPE"):
        if key in os.environ:
            environment[key] = os.environ[key]
    cmd = writer.command(*args)
    options = dict(env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                   stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    if sys.platform == "win32":
        # Neither Pectin nor this reader is elevated. Imager itself requests UAC.
        python = Path(sys.executable).with_name("python.exe")
        cmd = [python, "-I", "-B", "-u", "-X", "utf8", Path(__file__).with_name("win_console.py"), *cmd]
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        options.update(creationflags=subprocess.CREATE_NEW_CONSOLE, startupinfo=startup)
    return cmd, options


def probe(writer):
    cmd, options = launch_args(writer, "--version")
    result = subprocess.run(cmd, timeout=45, **options)
    if result.returncode or f"Raspberry Pi Imager v{VERSION}" not in result.stdout.splitlines():
        raise ImagerUnavailable(f"Raspberry Pi Imager {VERSION} is required. Check the installation.")


def prepare():
    writer = locate(download=True)
    probe(writer)
    if sys.platform == "linux" and os.geteuid() != 0 and not os.access("/usr/bin/pkexec", os.X_OK):
        raise ValueError("Raspberry Pi Imager requires polkit and a graphical authentication agent.")
    return writer


def statistics(capacity, percent, first, seconds):
    """Estimate each pass independently using CLI ticks, excluding authorization time."""
    done = capacity * percent // 100
    detail = f"{done / 1e9:.2f} / {capacity / 1e9:.2f} GB"
    if seconds >= 1 and first < percent < 100:
        rate = capacity * (percent - first) / (100 * seconds)
        minutes, sec = divmod(round((capacity - done) / rate), 60)
        detail += f"    ~{rate / 1e6:.1f} MB/s    {minutes}:{sec:02d} left"
    return detail


def observe(lines, notify):
    messages = deque(maxlen=5)
    verifying = success = False
    for raw in lines:
        line = ANSI.sub("", raw).strip()
        if not line:
            continue
        match = PROGRESS.match(line)
        if match:
            if match[1] == "Verifying":
                verifying = True
            notify(match[1], min(100, int(match[2])))
        elif line == "Write successful.":
            # A zero exit and completion message alone cannot show that the
            # write was followed by a verification pass.
            success = verifying
        elif "--enable-writing-system-drives" not in line:
            messages.append(line[:220])
    return success, " ".join(messages)


def flash(writer, image, selected, notify):
    """Only called for a single-use confirmed plan. Never retry destructive operations."""
    if image.path.suffix != ".img":
        raise ValueError("Prepare a checked raw image before flashing.")
    if image.capacity != selected.capacity or image.path.stat().st_size != selected.capacity:
        raise ValueError("Prepare both GPT headers for this drive before flashing.")
    if locate() != writer:
        raise ValueError("Imager changed. Start a new image check.")
    device = targets.refresh(selected, image.path, image.capacity)
    image.recheck()
    # Upstream compares --sha256 with its uncompressed write hash. Its default
    # enables device verification, system-disk filtering and automatic ejection.
    cmd, options = launch_args(writer, "--sha256", image.raw_sha256, str(image.path), device)
    notify("Waiting for Imager and disk access", -1)
    with subprocess.Popen(cmd, **options) as process:
        success, details = observe(process.stdout, notify)
        code = process.wait()
    if code or not success:
        raise ValueError(f"Imager did not confirm a verified write (exit {code}). "
                         + (details or "Check disk access and the drive before retrying."))
    notify("Verified", 100)
