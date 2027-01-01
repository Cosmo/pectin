"""Qt binding. The build plan and all filesystem decisions belong to the service."""
from pathlib import Path
import platform
from threading import Thread

from PySide6.QtCore import QObject, Property, QUrl, Signal, Slot
from PySide6.QtGui import QDesktopServices, QIcon
from PySide6.QtQml import QQmlApplicationEngine
from PySide6.QtQuickControls2 import QQuickStyle
from PySide6.QtWidgets import QApplication, QFileDialog

from .boot.editor import Editor
from .flash.controller import FlashController
from . import __version__, artwork, jobs, revisions, service, settings, source

UI = source.ROOT / "ui"


class Backend(QObject):
    log = Signal(str)
    status = Signal(str)
    completed = Signal(bool, str)
    _fetched = Signal(object)
    sourcePreview = Signal("QVariantMap", str)
    artworkReady = Signal("QVariantMap")
    bootResult = Signal("QVariantMap")

    def __init__(self, *, fetch_artwork=False):
        super().__init__()
        self.fetch_artwork = fetch_artwork
        self.bootResult.connect(self._finished)
        self._editor = Editor(self)
        self.flasher = FlashController()
        self.revision = self._candidate = None
        self.resolving = False
        self._fetched.connect(self._preview)
        self._built = None
        self.task = None
        self.running = False
        self.last_log = None
        self.completed.connect(self._finished)

    @Slot(result="QVariantMap")
    def info(self):
        pin = source.profile()
        return {"version": __version__, "build": pin["apple_build"], "repository": str(source.REPOSITORY),
                "host": service.HOST.replace("AMD64", "x64").replace("Darwin", "macOS"),
                "brew": platform.system() == "Darwin" and platform.machine() == "arm64"}

    @Slot()
    def loadArtwork(self):
        cached = dict(artwork.icons())
        self.artworkReady.emit(cached)
        if self.fetch_artwork and len(cached) < len(artwork.ICONS):
            self.fetch_artwork = False

            def fetch():
                result = dict(artwork.icons(download=True))
                self.artworkReady.emit(result)
            Thread(target=fetch, daemon=True).start()

    @Slot(str, str)
    def resolveSource(self, link, ref):
        if self.running or self.resolving or self.flasher.view["stage"] != "idle":
            return
        self.resolving = True
        self._candidate = None

        def worker():
            try:
                self._fetched.emit(revisions.resolve(link, ref))
            except Exception as exc:
                self._fetched.emit(exc)
        Thread(target=worker, daemon=False).start()

    @Slot(object)
    def _preview(self, result):
        self.resolving = False
        if isinstance(result, Exception):
            self.sourcePreview.emit({}, str(result))
            return
        self._candidate = result
        self.sourcePreview.emit({"label": result.label, "commit": result.commit,
                                 "url": result.permalink}, "")

    @Slot(str, result=bool)
    def selectSource(self, commit):
        if self.running or self.resolving or self.flasher.view["stage"] != "idle":
            return False
        if commit and (not self._candidate or self._candidate.commit != commit):
            return False
        self.revision = self._candidate if commit else None
        self._candidate = self.task = None
        return True

    @Slot(result="QVariantList")
    def folders(self):
        return [{"key": k, "label": settings.LABELS[k], "path": str(v)} for k, v in settings.paths().items()]

    @Slot("QVariantMap", result=str)
    def save(self, paths):
        if self.running:
            return "Wait for the current build to finish."
        try:
            settings.save(paths)
        except (OSError, ValueError) as exc:
            return str(exc)
        self.task = None
        return ""

    @Slot(str, result="QVariantMap")
    def suggest(self, action):
        path = service.suggest(action, revision=self.revision)
        return {"name": path.name, "folder": str(path.parent)}

    @Slot(str, str, result=str)
    def browse(self, kind, initial):
        if kind == "directory":
            return QFileDialog.getExistingDirectory(None, "Choose a folder", initial)
        if kind in ("package", "restore"):
            folder = settings.HOME / "recovery" if kind == "restore" else settings.paths()["output-dir"]
            pattern = "*.recovery.zip" if kind == "restore" else "*.boot.zip"
            return QFileDialog.getOpenFileName(None, "Pectin", str(folder), f"Pectin ({pattern})")[0]
        if kind == "manager":
            home = source.ROOT.parent / "manager" / "build" / "arm64"
            return QFileDialog.getOpenFileName(None, "Pectin Manager for Raspberry Pi", initial or str(home),
                                               "Pectin Manager ARM64 (*.zip)")[0]
        if kind == "key":
            return QFileDialog.getOpenFileName(None, "SSH public key", str(Path.home() / ".ssh"), "Public key (*.pub)")[0]
        if kind == "ipsw":
            return QFileDialog.getOpenFileName(None, "Choose macOS 26B131", initial, "Restore archive (*.ipsw)")[0]
        return ""

    @Property(QObject, constant=True)
    def editor(self):
        return self._editor

    @Slot(str, str, str, str, str, result=str)
    def bootEdit(self, key, identity, name, original, snapshot):
        if self.running or self.resolving or self.flasher.view["stage"] != "idle":
            return "Wait for the current task to finish."
        try:
            self._editor.start(key, identity, name, original, snapshot)
            return ""
        except (ValueError, OSError) as exc:
            return str(exc)

    @Slot(str, str, str, str, str, result=bool)
    def bootRequest(self, op, key, identity, value, approval):
        if self.running or self._editor.view or self.resolving or self.flasher.view["stage"] != "idle":
            return False
        self.running = True

        def worker():
            from .boot import client
            try:
                if op == "list":
                    items = [dict(key=d.key, identity=d.identity, label=f"{d.name}   {d.capacity/1e9:.2f} GB   ({d.key})")
                             for d in client.choices()]
                    folder = settings.paths()["output-dir"]
                    package = max(folder.glob("*.boot.zip"), default=None, key=lambda p: p.stat().st_mtime_ns)
                    self.bootResult.emit(dict(items=items, latest=str(package or "")))
                    return
                disk = client.selected(key, identity)
                self.bootResult.emit(client.desktop_request(disk, op, value, approval))
            except Exception as exc:
                self.bootResult.emit(dict(error=str(exc) or type(exc).__name__))

        Thread(target=worker, daemon=False).start()
        return True

    @Slot()
    def discardReview(self):
        if not self.running:
            self.task = None

    @Slot(str, str, str, bool, str, result=str)
    def personalise(self, name, password, repeat, ssh, key):
        from . import account
        if self.running or not self.task or self.task["action"] != "build-image":
            return "Review the image first."
        try:
            private = account.prepare(name, password, repeat, ssh, key, custom=self.revision is not None)
            if private:
                self.task["private"] = private
            return ""
        except (ValueError, OSError) as exc:
            self.task = None
            return str(exc)

    @Slot(str, str, str, str, result="QVariantMap")
    @Slot(str, str, str, str, str, result="QVariantMap")
    def review(self, action, folder, name, ipsw, manager=""):
        if self.running:
            return {"error": "A task is already running."}
        self.task = None
        try:
            if action not in service.SUFFIX:
                raise ValueError("Choose a build type.")
            if not name or Path(name).name != name or any(c in name for c in "/\\:\r\n"):
                raise ValueError("Enter a file name without a path.")
            if action == "build-image" and not name.endswith(".img.xz"):
                name = name.removesuffix(".img") + ".img.xz"
            if action == "build-boot" and not name.endswith(".boot.zip"):
                name += ".boot.zip"
            path = Path(folder) / name
            self.task = service.plan(action, output=path, ipsw=ipsw, revision=self.revision,
                                     **({"manager": manager} if manager else {}))
            return {"file": path.name, "folder": str(path.parent),
                    "manager": "Pectin Manager · Latest from GitHub" if manager == "latest" else Path(manager).name,
                    "source": self.revision.label if self.revision else "",
                    "commit": self.revision.commit if self.revision else "",
                    "ipsw": self.task["ipsw"] or "Automatic", "image": action == "build-image",
                    "boot": action == "build-boot", "replace": bool(self.task.get("previous"))}
        except (ValueError, OSError) as exc:
            return {"error": str(exc)}

    @Slot(bool, result=bool)
    def openFlash(self, existing):
        if self.running or self.resolving or self.flasher.view["stage"] != "idle":
            return False
        if existing:
            filename = QFileDialog.getOpenFileName(None, "Open a Pectin image",
                                                   str(settings.paths()["output-dir"]),
                                                   "Pectin disk image (*.img *.img.xz)")[0]
            return bool(filename) and self.flasher.open(Path(filename))
        if self._built:
            return self.flasher.open(self._built.path, self._built)
        return False

    @Slot(str, result=str)
    def run(self, tool):
        if self.running or self.resolving or self.flasher.view["stage"] != "idle":
            return "A task is already running."
        try:
            if tool == "cache":
                self.task = service.plan(tool, operation="list", group="all", verbose=False, apply=False)
            elif tool in ("setup", "download"):
                self.task = service.plan(tool)
            elif tool or not self.task or self.task["action"] not in service.SUFFIX:
                raise ValueError("Review the build before continuing.")
        except (OSError, ValueError) as exc:
            return str(exc)
        self._built = None
        self.running = True
        self.last_log = None
        Thread(target=self._work, args=(self.task,), daemon=False).start()
        return ""

    def _work(self, task):
        def emit(line):
            if line.startswith("Log  ") and self.last_log is None:
                self.last_log = Path(line[5:])
            phase = jobs.phase(line)
            if phase:
                self.status.emit(phase)
            self.log.emit(line)
        try:
            self._built = jobs.run(task, emit=emit)
            self.completed.emit(True, task.get("output", ""))
        except Exception as exc:
            self.completed.emit(False, str(exc))

    @Slot()
    def _finished(self):
        if self.task:
            self.task.pop("private", None)
        self.running = False

    @Slot(str)
    def reveal(self, kind):
        if kind == "recovery":
            path = settings.HOME / "recovery"
        elif kind == "output" and self.task and self.task.get("output"):
            path = Path(self.task["output"]).parent
        elif kind == "download":
            path = settings.paths()["download-dir"]
        else:
            path = self.last_log or settings.HOME / "logs"
        if path.exists():
            QDesktopServices.openUrl(QUrl.fromLocalFile(str(path)))


def load(backend):
    engine = QQmlApplicationEngine()
    engine.setInitialProperties({"backend": backend, "flasher": backend.flasher})
    engine.load(QUrl.fromLocalFile(str(UI / "Main.qml")))
    if not engine.rootObjects():
        raise ValueError("Could not load the Pectin Imager interface. Check the pinned Qt installation.")
    return engine


def start():
    app = QApplication(["pectin-imager"])
    app.setApplicationName("Pectin Imager")
    app.setApplicationVersion(__version__)
    app.setWindowIcon(QIcon(str(UI / "assets/pectin.svg")))
    QQuickStyle.setStyle("Basic")
    backend = Backend(fetch_artwork=True)
    engine = load(backend)
    result = app.exec()
    del engine
    raise SystemExit(result)
