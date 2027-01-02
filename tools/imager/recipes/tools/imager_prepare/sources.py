"""Select verified downloads from the current checkout's Pectin Prepare recipe."""
from functools import cache
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from tools.prepare import sources as prepare


LZFSE = "https://codeload.github.com/lzfse/lzfse/tar.gz/refs/tags/lzfse-1.0"
LZFSE_SHA = "cf85f373f09e9177c0b21dbfbb427efaedc02d035d2aade65eb58a3cbf9ad267"


def digest(path, label=None):
    if hasattr(hashlib, "file_digest") or label:
        return prepare.digest(path, label)
    # Apple's command-line Python 3.9 bootstraps the private Python first.
    result = hashlib.sha256()
    with path.open("rb") as stream:
        while chunk := stream.read(1 << 20):
            result.update(chunk)
    return result.hexdigest()


def curl_command():
    # Use the same system trust store for registry tokens and archives. On
    # Windows, select Schannel curl explicitly even when Git/MSYS is on PATH.
    curl = str(Path(os.environ["SystemRoot"]) / "System32/curl.exe") if sys.platform == "win32" else "/usr/bin/curl"
    return [curl, "-q", "-fS", "--proto", "=https", "--retry", "2", "--connect-timeout", "20"]


def fetch(out, url, expected, *, headers=()):
    if sys.platform != "win32" and not headers and hasattr(hashlib, "file_digest"):
        return prepare.fetch(out, url, expected)
    if out.is_file() and digest(out) == expected:
        return out
    print("Fetching", out.name, flush=True)
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        part = Path(tmp) / out.name
        options = ["--header", "@-"] if headers else []
        data = "".join(header + "\n" for header in headers).encode() if headers else None
        subprocess.run([*curl_command(), "-L", *options, "-o", part, url], input=data, check=True)
        if digest(part) != expected:
            raise ValueError(f"Checksum mismatch for {out.name}")
        part.replace(out)
    return out


@cache
def runtime_downloads():
    """Collect Prepare's non-Intel downloads once per disposable build worker."""
    downloads = {}

    def record(path, url, expected):
        relative = path.relative_to(root)
        name = relative.as_posix()
        if (not relative.parts or ".." in relative.parts or name in downloads
                or not url.startswith("https://") or not re.fullmatch("[0-9a-f]{64}", expected)):
            raise ValueError(f"Invalid or duplicate Pectin Prepare download: {name}")
        downloads[name] = (url, expected)
        return path

    # Prepare has no list-only mode. Give it a private module namespace so its
    # fetch calls never replace the real downloader used for hash verification.
    recipe = importlib.util.module_from_spec(prepare.__spec__)
    prepare.__spec__.loader.exec_module(recipe)
    recipe.fetch = record
    with tempfile.TemporaryDirectory(prefix="prepare-") as tmp:
        # runtime() removes an optional Rosetta package and installs Python deps
        # unless already provisioned. Imager supplies its own host toolchain.
        root = Path(tmp)
        (root / "pydeps").mkdir()
        (root / "pydeps/.ready").touch()
        recipe.runtime(root, intel=False)
    return downloads


def boot_trees():
    from kernel.image import DEVICE_TREES

    downloads = runtime_downloads()
    names = ["firmware/" + name for name in DEVICE_TREES]
    missing = [name for name in names if name not in downloads]
    if missing:
        raise ValueError("Missing BOOT inputs in tools/prepare/sources.py: " + ", ".join(missing))
    return {name: downloads[name] for name in names}


def firmware(inputs):
    for name, pin in boot_trees().items():
        fetch(inputs / name, *pin)


def radio(fw):
    return tuple(fetch(fw / Path(name).name, *pin)
                 for name, pin in runtime_downloads().items()
                 if Path(name).parent == Path("firmware") and not name.endswith((".dtb", ".dtbo")))


def archive(prefix, suffix):
    names = [name for name in runtime_downloads()
             if "/" not in name and name.startswith(prefix) and name.endswith(suffix)]
    if len(names) != 1:
        raise ValueError(f"Expected one {prefix}*{suffix} archive in tools/prepare/sources.py")
    return names[0]


def graphics(inputs):
    downloads = runtime_downloads()
    mesa = archive("mesa-", ".tar.xz")
    for name, pin in downloads.items():
        if name.startswith("webkit/"):
            fetch(inputs / name, *pin)
    url, sha = downloads[mesa]
    return fetch(inputs / mesa, url, sha), sha


def tf_a(inputs):
    name = archive("tf-a-", ".tar.gz")
    fetch(inputs / name, *runtime_downloads()[name])
