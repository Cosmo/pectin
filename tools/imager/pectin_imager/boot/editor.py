"""Synchronise one user-owned editor buffer with one verified BOOT file."""
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
from threading import Thread

from PySide6.QtCore import QObject, Property, QTimer, QUrl, Signal, Slot
from PySide6.QtGui import QDesktopServices

from . import client
from engine.core.boot_package import CONFIG, CMDLINE, require
from pectin_imager import settings


def launch(path):
    if sys.platform == "win32":
        import ctypes
        require(not ctypes.windll.shell32.IsUserAnAdmin(), "Run Pectin Imager as a standard user to edit BOOT.")
        return subprocess.Popen([str(Path(os.environ["SystemRoot"]) / "System32/notepad.exe"), str(path)])
    require(sys.platform == "linux" and os.geteuid() != 0, "Open Imager as your desktop user.")
    require(QDesktopServices.openUrl(QUrl.fromLocalFile(str(path))), "Choose a default editor for .txt files.")


def contents(path):
    st = path.lstat()
    require(stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and not path.is_symlink()
            and st.st_size <= 65536, "Expected a plain text file up to 64 KiB.")
    with path.open("rb") as f:
        require(os.path.samestat(st, os.fstat(f.fileno())), "The temporary file changed.")
        data = f.read(65537)
    require(len(data) == st.st_size, "The editor is still writing.")
    return data


class Editor(QObject):
    changed = Signal()
    synced = Signal("QVariantMap")
    _finished = Signal("QVariantMap")

    def __init__(self, parent):
        super().__init__(parent)
        self._state = {}
        self._folder = self._process = None
        self._timer = QTimer(self)
        self._timer.setInterval(350)
        self._timer.timeout.connect(self._poll)
        self._finished.connect(self._receipt)

    @Property("QVariantMap", notify=changed)
    def view(self):
        return self._state

    def _set(self, **fields):
        self._state.update(fields)
        self.changed.emit()

    def start(self, key, identity, name, original, snapshot):
        require(not self._folder and name in (CONFIG, CMDLINE) and identity and snapshot,
                "Refresh BOOT before editing.")
        self._key, self._identity, self._snapshot = key, identity, snapshot
        self._original = self._attempt = original.encode("utf8")
        self._candidate = None
        settings.HOME.mkdir(parents=True, exist_ok=True)
        self._folder = tempfile.TemporaryDirectory(prefix="boot-edit-", dir=settings.HOME)
        try:
            self._path = Path(self._folder.name) / name
            self._path.write_bytes(self._original)
            self._process = launch(self._path)
        except Exception:
            self._cleanup()
            raise
        self._set(name=name, saving=False, pending=False, error="", message="", backup="")
        self._timer.start()

    def _read(self):
        try:
            data = contents(self._path)
            # Keep the original byte order mark policy even if Notepad adds one.
            if not self._original.startswith(b"\xef\xbb\xbf"):
                data = data.removeprefix(b"\xef\xbb\xbf")
            return data
        except (ValueError, OSError) as exc:
            self._candidate = None
            if self._state.get("error") != str(exc):
                self._set(error=str(exc), pending=False)
            return None

    @Slot()
    def _poll(self):
        # Modern Notepad and Linux editors may reuse a process or atomically replace
        # the file. Observe stable contents, never process exit or an old file handle.
        if not self._folder or self._state["saving"]:
            return
        data = self._read()
        if data is None:
            return
        if data == self._attempt:
            self._candidate = None
            if data == self._original and self._state["error"]:
                self._set(error="", pending=False)
            elif self._state["pending"]:
                self._set(pending=False)
            return
        if data == self._original:
            self._candidate = None
            self._attempt = data
            self._set(error="", pending=False, message="No changes")
            return
        if self._candidate != data:
            self._candidate = data
            self._set(pending=True, error="", message="")
            return
        self._candidate = None
        self._attempt = data
        self._set(saving=True, pending=False, error="")
        name, key, identity, snapshot = self._path.name, self._key, self._identity, self._snapshot

        def write():
            try:
                disk = client.selected(key, identity)
                result = client.perform(disk, "edit:" + name, data, snapshot)
            except Exception as exc:
                result = dict(error=str(exc) or type(exc).__name__)
            self._finished.emit(result)

        Thread(target=write, daemon=False).start()

    @Slot("QVariantMap")
    def _receipt(self, reply):
        if "error" in reply:
            self._set(saving=False, error=reply["error"])
        else:
            self._snapshot = reply["snapshot"]
            self._original = self._attempt
            self.synced.emit(reply)
            self._set(saving=False, message="Saved and verified", backup=reply.get("backup", ""))
        self._poll()

    @Slot()
    def retry(self):
        if self._folder and not self._state["saving"] and self._state["error"]:
            self._attempt = self._original
            self._set(error="")
            self._poll()

    def _cleanup(self):
        self._timer.stop()
        if self._process:
            self._process.poll()
        self._folder.cleanup()
        self._folder = self._process = None
        self._candidate = self._original = self._attempt = None
        self._state = {}
        self.changed.emit()

    @Slot(bool, result=bool)
    def finish(self, discard):
        if not self._folder:
            return True
        if self._state["saving"]:
            return False
        if not (discard and self._state["error"]):
            self._poll()
            if self._state["saving"] or self._state["pending"] or self._state["error"]:
                return False
        try:
            self._cleanup()
            return True
        except OSError as exc:
            self._set(error=str(exc))
            return False
