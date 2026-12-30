"""Keep downloads, installed tools, build scratch and published files separate."""
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import sys
import tempfile

from tools.installer.core import update
from tools.installer.core.artifact import checksum
from tools.installer.core.temporary import build_directory

GIB = 1 << 30
SOURCE = (update.PROJECT / "kernel/build.py").is_file()


def check_space(*requests):
    """Add concurrent reservations if the output, cache and scratch share a volume."""
    volumes = {}
    for path, count in requests:
        if not count:
            continue
        path = path.resolve()
        while not path.exists():
            if path == path.parent:
                raise FileNotFoundError(f"Unavailable build volume: {path}")
            path = path.parent
        device = path.stat().st_dev
        prior = volumes.get(device, (path, 0))[1]
        volumes[device] = (path, prior + count)
    for path, needed in volumes.values():
        free = shutil.disk_usage(path).free
        if free < needed:
            raise ValueError(f"Need {needed / GIB:.1f} GiB on {path}, only {free / GIB:.1f} GiB free")


def available(path, suffix):
    if not path.name.endswith(suffix) or any(os.path.lexists(p) for p in (path, checksum(path))):
        raise ValueError(f"Choose a new {suffix} output and checksum path: {path}")


@contextmanager
def scratch(parent):
    """Redirect subprocess scratch too. Never remove a caller-supplied directory."""
    parent = parent.resolve()
    parent.mkdir(parents=True, exist_ok=True)
    with build_directory(dir=parent, prefix="job-") as job:
        temp = ("TMP", "TEMP", "TMPDIR")
        git = ("GIT_CEILING_DIRECTORIES", "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE")
        before = {k: os.environ.get(k) for k in (*temp, *git)}
        old = tempfile.tempdir
        try:
            tempfile.tempdir = job
            os.environ.update(dict.fromkeys(temp, job))
            # git apply skips paths outside the checkout prefix when the
            # extracted upstream source lives below this repository.
            for key in git:
                os.environ.pop(key, None)
            os.environ["GIT_CEILING_DIRECTORIES"] = job
            yield Path(job)
        finally:
            tempfile.tempdir = old
            for key, value in before.items():
                if value is None:
                    os.environ.pop(key, None)
                else:
                    os.environ[key] = value


def setup(folder, cache):
    if not SOURCE:
        raise ValueError("Source builds require a full Pectin checkout")
    folder, cache = folder.resolve(), cache.resolve()
    if folder == cache or cache.is_relative_to(folder) or folder.is_relative_to(cache):
        raise ValueError("Use separate toolchain and download directories")
    if sys.platform == "win32":
        from tools.installer.toolchain import windows_tools
        if not folder.exists():
            check_space((folder, 3 * GIB), (cache, GIB))
            windows_tools.bootstrap(folder, cache)
        windows_tools.activate(folder)
    elif sys.platform == "linux":
        from tools.installer.toolchain import linux_build
        linux_build.setup(folder, cache)
    elif sys.platform == "darwin":
        from tools.installer.toolchain import macos_tools
        macos_tools.bootstrap(folder, cache)
    else:
        raise ValueError("Unsupported source build host")
    print(f"Toolchain: {folder}", flush=True)


def compile_payload(action, args, output, work):
    if not SOURCE:
        raise ValueError("Source builds require a full Pectin checkout")
    available(output, ".bin" if action == "build-tfa" else ".tar.gz")
    tools = args.toolchain.resolve()
    if not tools.exists():
        setup(tools, args.packages)
    if sys.platform == "win32":
        from tools.installer.toolchain import windows_build as compiler
    elif sys.platform == "linux":
        from tools.installer.toolchain import linux_build as compiler
    elif sys.platform == "darwin":
        from tools.installer.toolchain import macos_build as compiler
    else:
        raise ValueError("Unsupported source build host")
    check_space((work, (1 if action == "build-tfa" else 6) * GIB))
    compiler.build(action, tools, args.cache.resolve(), output, work, compiled=getattr(args, "compiled", None))


def image_inputs(args, work):
    base = args.output.name.removesuffix(".xz").removesuffix(".img")
    package = args.output.with_name(base + ".update.tar.gz")
    stub = args.output.with_name(base + ".tf-a.bin")
    available(args.output, (".img.xz", ".img"))
    available(package, ".tar.gz")
    available(stub, ".bin")
    if args.ipsw and not (args.cache / "boot.zip").exists():
        from tools.installer.core import components
        components.fetch(args.cache / "boot.zip", args.ipsw)
    compile_payload("build-tfa", args, stub, work)
    compile_payload("build-update", args, package, work)
    return package, stub
