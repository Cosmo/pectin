"""Qt state machine for an optional write. Only confirm() can start a writer."""
from dataclasses import dataclass
from pathlib import Path
import sys
import tempfile
from threading import Event, Thread
from time import monotonic

from PySide6.QtCore import QObject, Property, Signal, Slot, QUrl
from PySide6.QtGui import QDesktopServices

from .. import drives, settings
from . import media, ranges, sparse, targets, win_helper, windows, writer


@dataclass(frozen=True)
class Plan:
    disk: drives.Drive
    image: media.Image
    writer: writer.Writer | None
    selection: sparse.Plan | None = None


class FlashController(QObject):
    changed = Signal()
    _result = Signal(str, object)
    _progress = Signal(str, int)

    def __init__(self):
        super().__init__()
        self._result.connect(self._finish)
        self._progress.connect(self._set_progress)
        self._view = dict(stage="idle", busy=False, items=[], selected=0, version=writer.VERSION)
        self._plan = None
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

    def open(self, path, built=None, preferred=None):
        if self._view["busy"]:
            return False
        self._release()
        self._path, self._built, self._preferred = path, built, preferred
        self._plan = self._log = None
        self._view = dict(stage="idle", busy=False, file=path.name, folder=str(path.parent),
                          items=[], selected=0, log=False, version=writer.VERSION, message="", target="", digest="",
                          linux=sys.platform == "linux", windows=sys.platform == "win32",
                          sparse=False, phase="", percent=-1)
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
            detail = writer.statistics(self._capacity, percent, self._rate[2], now - self._rate[1])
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
        if stage == "writing" or (stage == "checking" and (self._cancel.is_set() or isinstance(result, Exception))):
            self._release()
        if stage == "checking" and self._cancel.is_set():
            self._set(stage="choose", busy=False, message="Cancelled. No drive was written.")
        elif isinstance(result, Exception):
            note = ("Writing may have started. Do not boot from this drive until it passes verification."
                    if stage == "writing" else "No drive was written.")
            self._set(stage="failed", busy=False, log=self._log is not None,
                      install=isinstance(result, writer.ImagerUnavailable) and sys.platform != "linux",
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
        elif stage == "checking":
            self._plan = result
            self._set(stage="confirm", busy=False, digest=result.image.raw_sha256,
                      transfer=result.selection.total if result.selection else result.disk.capacity,
                      unallocated=result.image.unallocated + result.disk.capacity - result.image.capacity,
                      target=str(result.disk), device=targets.destination(result.disk))
        elif stage == "writing":
            self._set(stage="done", busy=False, log=True, percent=100, detail="")

    @Slot()
    def refresh(self):
        if self._view["busy"]:
            return
        self._plan = None
        self._release()
        self._start("scanning", lambda: targets.eligible(drives.scan()))

    @Slot(int, bool)
    def check(self, index, use_sparse=False):
        if self._view["stage"] != "choose" or not 1 <= index <= len(self._disks):
            return
        disk = self._disks[index - 1]
        self._preferred = disk
        if use_sparse and sys.platform != "win32":
            self._set(message="Sparse Flash requires Windows.")
            return
        self._set(target=str(disk), selected=index, unallocated=0, sparse=use_sparse)

        def inspect():
            self._progress.emit("Checking the drive", -1)
            targets.guard(disk, self._path, self._built.capacity if self._built else None)
            engine = None
            if not use_sparse:
                self._progress.emit("Checking Raspberry Pi Imager", -1)
                engine = writer.prepare()
            label, last = "Checking image and SHA-256", -1

            def percent(value):
                nonlocal last
                if value != last:
                    last = value
                    self._progress.emit(label, value)

            work = None
            archive = self._path.suffix == ".xz"
            if archive or (not use_sparse and self._path.stat().st_size < disk.capacity):
                parent = settings.paths()["work-dir"]
                parent.mkdir(parents=True, exist_ok=True)
                self._scratch = tempfile.TemporaryDirectory(dir=parent, prefix="flash-")
                work = Path(self._scratch.name)
            if use_sparse and not archive:
                self._locked = windows.lock_source(self._path)
            image = media.check(self._path, disk.capacity, percent, self._cancel, self._built,
                                scratch=work, fit=not use_sparse)
            selection = None
            if use_sparse:
                if archive:
                    # Verify the staged bytes under the same read lock as the write.
                    self._locked = windows.lock_source(image.path)
                    label, last = "Checking unpacked image", -1
                    media.check(image.path, disk.capacity, percent, self._cancel, image)
                self._progress.emit("Reading BOOT and APFS allocation maps", -1)
                paths = settings.paths()
                runs = ranges.discover(self._locked, paths["cache"], paths["work-dir"], self._cancel)
                selection = sparse.plan(self._locked, disk.capacity, runs)
            self._progress.emit("Confirming the drive identity", -1)
            targets.refresh(disk, image.path, image.capacity)
            return Plan(disk, image, engine, selection)

        self._start("checking", inspect)

    @Slot()
    def cancel(self):
        if self._view["stage"] == "checking":
            self._cancel.set()
            self._set(phase="Cancelling image check")

    @Slot(str)
    def confirm(self, text):
        if text != "ERASE" or self._view["stage"] != "confirm" or not self._plan:
            return
        plan, self._plan = self._plan, None
        self._capacity, self._rate = self._view["transfer"], None

        def write():
            folder = settings.HOME / "logs"
            folder.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile("w", encoding="utf8", prefix="flash-", suffix=".log",
                                             dir=folder, delete=False) as log:
                self._log = Path(log.name)
                mode = "Sparse Flash" if plan.selection else f"Raspberry Pi Imager {writer.VERSION}"
                print(f"{mode} ({self._capacity:,} bytes per pass)\n{plan.disk}\n{self._path}\n"
                      f"Raw SHA-256 {plan.image.raw_sha256}",
                      file=log, flush=True)

                def progress(label, value):
                    self._progress.emit(label, value)
                    try:
                        print(label, value if value >= 0 else "", file=log, flush=True)
                    except OSError:
                        pass  # Keep draining Imager's progress pipe if logging fails.
                try:
                    if plan.selection:
                        receipt = win_helper.flash(self._locked, plan.image, plan.disk, plan.selection, progress)
                        print(f"Verified range digest {receipt}", file=log)
                    else:
                        writer.flash(plan.writer, plan.image, plan.disk, progress)
                except Exception as exc:
                    print(str(exc), file=log)
                    raise
        self._start("writing", write)

    @Slot()
    def dismiss(self):
        if not self._view["busy"]:
            self._plan = None
            self._release()
            self._set(stage="idle")

    @Slot()
    def showLog(self):
        if self._log and self._log.is_file():
            QDesktopServices.openUrl(QUrl.fromLocalFile(str(self._log)))
