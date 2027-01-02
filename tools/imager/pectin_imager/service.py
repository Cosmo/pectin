"""Single task runner and validation layer for both frontends."""
from collections import deque
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

from . import __version__, drives, output as artifacts, settings, source

TITLES = {"build-boot": "Build a BOOT update", "build-image": "Build a disk image",
          "build-update": "Build a Pi update",
          "download": "Download macOS", "setup": "Set up build tools", "cache": "Manage the cache"}
SUFFIX = {"build-boot": ".boot.zip", "build-image": ".img.xz", "build-update": ".update.tar.gz"}
HOST = f"{platform.system()} {platform.machine()}"


def targets(path):
    return [path, path.with_name(path.name + ".sha256")]


def suggest(action, directory=None, revision=None):
    label = "-custom-" + revision.commit[:12] if revision else ""
    folder = directory or settings.paths()["output-dir"]
    stem = f"Pectin-26B131{label}"
    if action == "build-image":
        return folder / (stem + SUFFIX[action])
    for n in range(10000):
        path = folder / (stem + (f"-{n}" if n else "") + SUFFIX[action])
        if not any(os.path.lexists(p) for p in targets(path)):
            return path
    raise ValueError("Choose a different output folder.")


def plan(action, *, output=None, ipsw=None, threads=None, folders=None, revision=None,
         no_build_cache=False, **extra):
    if action not in TITLES:
        raise ValueError("Unknown build task")
    paths = settings.paths()
    for key, value in (folders or {}).items():
        if value is not None:
            paths[key] = Path(value).expanduser().resolve()
    for key, path in paths.items():
        if path.resolve().is_relative_to(settings.HOME / "sources"):
            raise ValueError("The source cache is reserved for Git.")
        if path.exists() and not path.is_dir():
            raise ValueError(f"Choose a directory for {settings.LABELS[key]}.")
    result = {k.replace("-", "_"): str(p) for k, p in paths.items()}
    result.update(action=action, **extra)
    if result.get("manager"):
        if action != "build-image":
            raise ValueError("Pectin Manager requires an image build.")
        from engine.filesystem import manager
        if str(result["manager"]) == "latest":
            result["manager"] = "latest"
        else:
            result["manager"], _ = manager.read(result["manager"])
    if revision is not None:
        if action not in SUFFIX:
            raise ValueError("A custom revision is only available for image and update builds.")
        revision.pin(source.profile()["source"])
        result["revision"] = revision
    if action in SUFFIX:
        if revision is None and not no_build_cache:
            result["compiled"] = str(settings.HOME / "compiled")
        if action == "build-image":
            result["size"] = drives.MIN_BYTES
            count = int(threads) if threads is not None else min(os.cpu_count() or 1, 4)
            if not 1 <= count <= 8:
                raise ValueError("Choose between 1 and 8 XZ workers.")
            result["threads"] = count
        if ipsw:
            path = Path(ipsw).expanduser().resolve()
            if not path.is_file() or path.suffix.lower() != ".ipsw":
                raise ValueError("Select a local .ipsw file or leave it blank for automatic downloads.")
            ipsw = str(path)
        result["ipsw"] = ipsw or None
        file = Path(output).expanduser().absolute() if output else suggest(action, paths["output-dir"], revision)
        if action == "build-image":
            if not file.name.endswith(".img.xz") or file.name == ".img.xz":
                raise ValueError("Choose a file ending in .img.xz.")
            result["previous"] = artifacts.previous(file)
        elif not file.name.endswith(".boot.zip" if action == "build-boot" else ".tar.gz") or any(
                os.path.lexists(p) for p in targets(file)):
            raise ValueError(f"Choose a new {SUFFIX[action]} file for the update.")
        if file.resolve().is_relative_to(settings.HOME / "sources"):
            raise ValueError("Keep output files outside the source cache.")
        result["output"] = str(file)
    if action in (*SUFFIX, "setup"):
        for name in ("toolchain", "work-dir"):
            if any(c.isspace() or c == "," for c in str(paths[name])):
                raise ValueError(f"Choose a {name} path without spaces or commas in Storage settings.")
    return result


def child_environment():
    keys = ("PATH", "PATHEXT", "SYSTEMROOT", "WINDIR", "COMSPEC", "PROGRAMDATA", "PROGRAMFILES",
            "PROGRAMFILES(X86)", "LOCALAPPDATA", "APPDATA", "USERPROFILE", "HOME", "USER", "USERNAME",
            "TMPDIR", "TMP", "TEMP", "LANG", "LC_ALL", "HOMEDRIVE", "HOMEPATH", "NUMBER_OF_PROCESSORS",
            "PROCESSOR_ARCHITECTURE", "OS", "SSL_CERT_FILE", "SSL_CERT_DIR", "HTTPS_PROXY", "NO_PROXY")
    env = {k: v for k, v in os.environ.items() if k.upper() in keys}
    env.update(PYTHONDONTWRITEBYTECODE="1", PYTHONUTF8="1", PYTHONUNBUFFERED="1")
    return env


def failure_summary(lines):
    """Show the diagnostic that caused a nested subprocess to stop."""
    if not lines:
        return "Build stopped"
    last = lines[-1]
    wrapper = "subprocess.CalledProcessError:"
    if last.startswith(wrapper):
        for line in reversed(lines):
            if line.startswith(wrapper):
                continue
            if (line.startswith(("AssertionError:", "ValueError:", "RuntimeError:", "ERROR:", "error:"))
                    or ": error:" in line or ": fatal error:" in line):
                return line[:270]
    return last[:270]


def execute(options, emit=print):
    """Run builds out of process. A child's compiler environment never survives a job."""
    action = options["action"]
    options = dict(options)
    revision = options.pop("revision", None)
    image = None
    if revision and not shutil.which("git"):
        raise ValueError("Install Git and make it available on PATH.")
    directory = settings.HOME / "logs"
    directory.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=directory, prefix=action + "-", suffix=".log", delete=False,
                                     mode="w", encoding="utf8") as log:
        emit("Log  " + log.name)

        def report(message):
            print(message, file=log, flush=True)
            emit(message)

        report(f"Pectin Imager {__version__}  /  {HOST}")
        if revision:
            report(f"Custom source  {revision.permalink}")
            report(f"Selected ref  {revision.selector}")
            report(f"Git tree  {revision.tree}")
            report(f"Export SHA-256  {revision.digest}")
        else:
            report(f"Local source  {source.REPOSITORY}")
        if HOST == "Darwin arm64" and action in (*SUFFIX, "setup"):
            report("Setup may install missing Homebrew formulas in /opt/homebrew.")
        report("Preparing macOS 26B131 build files")
        scratch = Path(options["work_dir"])
        with source.sandbox(scratch, settings.HOME / "sources", revision) as tree, \
                artifacts.destination(options) as worker_options:
            if action == "build-image" and options.get("manager"):
                worker_options["baselines"] = str(settings.HOME / "baselines")
            worker = tree / "tools/installer/worker.py"
            flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
            with subprocess.Popen([sys.executable, "-IBu", "-X", "utf8", worker], cwd=tree,
                                  env=child_environment(), creationflags=flags, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  encoding="utf8", errors="replace") as proc:
                proc.stdin.write(json.dumps(worker_options))
                proc.stdin.close()
                tail = deque(maxlen=48)
                for line in proc.stdout:
                    if line.strip():
                        tail.append(line.strip()[:512])
                        report(line.rstrip())
                if proc.wait():
                    raise ValueError(f"{failure_summary(tail)}\nSee {log.name}")
            if action == "build-image":
                from .flash.media import built_image
                digest = (tree / "verified-image.sha256").read_text(encoding="ascii")
                built_image(Path(worker_options["output"]), options["size"], digest)
        if action == "build-image":
            image = built_image(Path(options["output"]), options["size"], digest)
        if action in SUFFIX:
            output = Path(options["output"])
            _, sidecar = targets(output)
            checksum = sidecar.read_text(encoding="utf8").strip()
            if not output.is_file() or not checksum.endswith("  " + output.name):
                raise ValueError(f"Expected a completed artifact at {output}")
            report(f"Created  {output}")
            if action == "build-image":
                report("To write this image, choose Flash and verify in Pectin Imager.")
            elif action == "build-boot":
                report("Verified kernel, Metal and BOOT firmware. No device was modified.")
            else:
                report("This update requires the exact 53baed0 baseline. No device was modified.")
        report(TITLES[action] + " completed.")
    return image
