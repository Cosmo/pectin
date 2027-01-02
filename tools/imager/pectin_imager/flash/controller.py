"""Qt state machine for an optional write. Only confirm() can start a writer."""
from dataclasses import dataclass
import os
from pathlib import Path
import sys
import tempfile
from threading import Event, Thread
from time import monotonic

from PySide6.QtCore import QObject, Property, Signal, Slot, QUrl
from PySide6.QtGui import QDesktopServices

from .. import drives, settings
from . import media, ranges, resize, sparse, targets, win_helper, windows, posix_helper


@dataclass(frozen=True)
class Plan:
    disk: drives.Drive
    image: media.Source
    selection: sparse.Plan


class FlashController(QObject):
    changed = Signal()
    _result = Signal(str, object)
    _progress = Signal(str, int)

    def __init__(self):
        super().__init__()
        self._result.connect(self._finish)
        self._progress.connect(self._set_progress)
        self._view = dict(stage="idle", busy=False, items=[], selected=0)
        self._pending = None
        self._log = None
        self._disks = []
        self._cancel = Event()
        self._scratch = None
        self._locked = None
        self._rate = None

    @Property("QVariantMap", notify=changed)
    def view(self):
        return self._view

    def _set(self, **changes):
        self._view.update(changes)
        self.changed.emit()

    def open(self, path, built=None):
        if self._view["busy"]:
            return False
        self._release()
        self._path, self._built, self._preferred = path, built, None
        self._pending = self._log = None
        self._view = dict(stage="idle", busy=False, file=path.name, folder=str(path.parent),
                          items=[], selected=0, log=False, message="", target="", phase="", percent=-1)
        self.refresh()
        return True

    def _start(self, stage, fn):
        self._cancel.clear()
        self._set(stage=stage, busy=True, message="", phase="", percent=-1, detail="")

        def work():
            try:
                self._result.emit(stage, fn())
            except Exception as exc:
                self._result.emit(stage, exc)
        Thread(target=work, daemon=False).start()

    @Slot(str, int)
    def _set_progress(self, label, percent):
        detail = ""
        if label in ("Writing", "Verifying") and percent >= 0:
            now = monotonic()
            if self._rate is None or self._rate[0] != label:
                self._rate = label, now, percent
            detail = sparse.statistics(self._capacity, percent, self._rate[2], now - self._rate[1])
        self._set(phase=label, percent=percent, detail=detail)

    def _release(self):
        if self._locked:
            self._locked.close()
            self._locked = None
        if self._scratch:
            try:
                self._scratch.cleanup()
            except OSError as exc:
                # A locked temporary file must not prevent reporting the writer result.
                self._set(cleanup=f"Could not remove {self._scratch.name}: {exc}")
            self._scratch = None

    @Slot(str, object)
    def _finish(self, stage, result):
        if stage != self._view["stage"]:
            return
        if stage == "writing" or (stage == "preparing" and (self._cancel.is_set() or isinstance(result, Exception))):
            self._release()
        if stage == "preparing" and self._cancel.is_set():
            self._set(stage="choose", busy=False, message="Cancelled. No drive was written.")
        elif isinstance(result, Exception):
            note = ("Writing may have started. Do not boot from this drive until it passes verification."
                    if stage == "writing" else "No drive was written.")
            self._set(stage="failed", busy=False, log=self._log is not None,
                      message=f"{result}\n{note}")
        elif stage == "scanning":
            self._disks = result
            index = result.index(self._preferred) + 1 if self._preferred in result else 0
            message = ""
            if self._preferred and not index:
                message = "The original drive is missing or changed. Reconnect it or select another drive."
            elif not result:
                message = "No writable, identifiable external drive found. Connect a drive and refresh."
            self._set(stage="choose", busy=False, selected=index,
                      items=[str(d) for d in result], message=message)
        elif stage == "preparing":
            self._write(result)
        elif stage == "writing":
            self._set(stage="done", busy=False, log=True, percent=100, detail="")

    @Slot()
    def refresh(self):
        if self._view["busy"]:
            return
        self._pending = None
        self._release()
        self._start("scanning", lambda: targets.eligible(drives.scan()))

    @Slot(int)
    def select(self, index):
        if self._view["stage"] != "choose" or not 1 <= index <= len(self._disks):
            return
        disk = self._disks[index - 1]
        self._preferred = disk
        try:
            source = media.select(self._path, self._built)
            device = targets.guard(disk, source.path, source.capacity)
        except (ValueError, OSError) as exc:
            self._set(stage="failed", message=f"{exc}\nNo drive was written.")
            return
        self._pending = disk, source
        self._set(stage="confirm", target=str(disk), device=device, selected=index)

    @Slot(str)
    def confirm(self, text):
        if text != "ERASE" or self._view["stage"] != "confirm" or not self._pending:
            return
        disk, source = self._pending
        self._pending = None

        def inspect():
            self._progress.emit("Preparing image", -1)
            targets.refresh(disk, source.path, source.capacity)
            paths = settings.paths()
            parent = paths["work-dir"]
            parent.mkdir(parents=True, exist_ok=True)
            self._scratch = tempfile.TemporaryDirectory(dir=parent, prefix="flash-")
            work = Path(self._scratch.name)
            label = "Unpacking image" if source.path.suffix == ".xz" else "Copying image"
            last = -1

            def percent(value):
                nonlocal last
                if value != last:
                    last = value
                    self._progress.emit(label, value)

            lock = windows.lock_source if sys.platform == "win32" else posix_helper.lock_source
            with ranges.filesystem(paths["cache"], work) as tool:
                image = media.stage(source, disk.capacity, work, percent, self._cancel)
                private = image.path != source.path
                if private and image.path != work / "Pectin.img":
                    raise ValueError("Expected a temporary image.")
                self._locked = lock(image.path, writable=private)
                image.recheck()
                if not os.path.samestat(os.fstat(self._locked.fileno()), image.path.lstat()):
                    raise ValueError("The source file changed.")
                if private and image.capacity != disk.capacity:
                    self._progress.emit("Fitting APFS to the drive", -1)
                    resize.fit(tool, self._locked, disk.capacity, self._cancel, work)
                    image = media.Source(image.path, disk.capacity, media.stamp(image.path))
                self._progress.emit("Mapping allocated blocks", -1)
                runs = ranges.discover(self._locked, tool, self._cancel)
                selection = sparse.plan(self._locked, disk.capacity, runs)
            image.recheck()
            return Plan(disk, image, selection)

        self._start("preparing", inspect)

    @Slot()
    def cancel(self):
        if self._view["stage"] == "preparing":
            self._cancel.set()
            self._set(phase="Cancelling preparation")

    def _write(self, plan):
        self._capacity, self._rate = plan.selection.total, None

        def write():
            folder = settings.HOME / "logs"
            folder.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile("w", encoding="utf8", prefix="flash-", suffix=".log",
                                             dir=folder, delete=False) as log:
                self._log = Path(log.name)
                print(f"Sparse Flash ({self._capacity:,} bytes per pass)\n{plan.disk}\n{self._path}",
                      file=log, flush=True)

                def progress(label, value):
                    self._progress.emit(label, value)
                    try:
                        print(label, value if value >= 0 else "", file=log, flush=True)
                    except OSError:
                        pass  # Continue reading writer progress if logging fails.
                try:
                    helper = win_helper if sys.platform == "win32" else posix_helper
                    receipt = helper.flash(self._locked, plan.image, plan.disk, plan.selection, progress)
                    print(f"Verified range digest {receipt}", file=log)
                except Exception as exc:
                    print(str(exc), file=log)
                    raise
        self._start("writing", write)

    @Slot()
    def dismiss(self):
        if not self._view["busy"]:
            self._pending = None
            self._release()
            self._set(stage="idle")

    @Slot()
    def showLog(self):
        if self._log and self._log.is_file():
            QDesktopServices.openUrl(QUrl.fromLocalFile(str(self._log)))
