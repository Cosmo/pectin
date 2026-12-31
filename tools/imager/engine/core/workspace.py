"""Keep downloads, installed tools, build scratch and published files separate."""
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import sys
import tempfile

from tools.installer.core import components, payload
from tools.installer.core.artifact import checksum, publish
from tools.installer.core.temporary import build_directory

GIB = 1 << 30
SOURCE = (payload.PROJECT / "kernel/build.py").is_file()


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


@contextmanager
def compiler(args, work):
    """Keep the host environment active for the whole compilation job."""
    if not SOURCE:
        raise ValueError("Source builds require a full Pectin checkout")
    check_space((work, 6 * GIB))
    tools = args.toolchain.resolve()
    if not tools.exists():
        setup(tools, args.packages)
    if sys.platform == "win32":
        from tools.installer.toolchain import windows_build as backend
    elif sys.platform == "linux":
        from tools.installer.toolchain import linux_build as backend
    elif sys.platform == "darwin":
        from tools.installer.toolchain import macos_build as backend
    else:
        raise ValueError("Unsupported source build host")
    args.cache = args.cache.resolve()
    args.cache.mkdir(parents=True, exist_ok=True)
    with backend.host(tools) as environment:
        yield environment


def build_runtime(args, work, archive, *, stub=None):
    from tools.installer.toolchain import source_build

    if archive and not (args.cache / components.BOOT_CACHE).exists():
        components.fetch(args.cache / components.BOOT_CACHE, archive)
    with compiler(args, work) as (prefix, library, build_metal):
        if stub is not None:
            with publish(stub, ".bin") as staged, build_directory(dir=work, prefix="tf-") as folder:
                source_build.firmware(args.cache, Path(folder).resolve(), staged, prefix)
        with build_directory(dir=work, prefix="pectin-") as folder:
            path = Path(folder).resolve()
            if any(c.isspace() or c == "," for c in str(path)):
                raise ValueError("Choose --work-dir without spaces or commas")
            return source_build.assemble(args.cache, path, library, build_metal,
                                         compiled=getattr(args, "compiled", None))


def image_inputs(args, work):
    base = args.output.name.removesuffix(".xz").removesuffix(".img")
    stub = args.output.with_name(base + ".tf-a.bin")
    available(args.output, (".img.xz", ".img"))
    available(stub, ".bin")
    files, _ = build_runtime(args, work, args.ipsw, stub=stub)
    return files, stub


def build_update(args, work, archive):
    from tools.installer.core import update

    files, slices = build_runtime(args, work, archive)
    with publish(args.output, ".tar.gz") as staged:
        update.write_archive(staged, update.package(files, slices))
    del files
    update.verify(args.output)
