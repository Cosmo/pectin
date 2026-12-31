"""One local, sealed Metal bundle per host. Never cache a kernel or run cached tools."""
from hashlib import sha256
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
from zipfile import BadZipFile, ZIP_STORED, ZipFile

from graphics.metal.adhoc import sign_slices
from tools.imager_prepare import sources
from tools.installer.core import payload, storage
from tools.installer.toolchain import metal_build

MEMBERS = (payload.INFO, payload.DRIVER, payload.NOTICES, payload.RESOURCES)
SCHEMA = "PectinMetal-v1"


def tool_identity():
    """Include the active compilers as well as the source-controlled package locks."""
    tools = ["clang", "clang++", "ld64.lld", "meson", "ninja"]
    tags = [SCHEMA, sys.platform, platform.machine(), sys.version, payload.BUILD]
    if sys.platform == "darwin":
        for flag in ("--show-sdk-path", "--show-sdk-build-version"):
            tags.append(subprocess.check_output(["/usr/bin/xcrun", "--sdk", "macosx", flag], text=True).strip())
        if platform.machine() == "arm64":
            tools.append("llvm-config")
        for name in ("clang", "clang++", "ar"):
            tools.append(subprocess.check_output(["/usr/bin/xcrun", "-f", name], text=True).strip())
    else:
        tools.append("llvm-ar")
    paths = set()
    for name in tools:
        found = shutil.which(name)
        if not found:
            raise ValueError(f"Missing Metal tool {name}")
        paths.add(Path(found).resolve())
    for path in sorted(paths):
        tags.extend((str(path), sources.digest(path)))
    return tags


def cache_key():
    # Hash the actual normalized sandbox, including uncommitted edits. Mesa,
    # SDK, LLVM and WebKit input pins are part of these source trees.
    digest = sha256(json.dumps(tool_identity()).encode())
    roots = (*metal_build.SOURCE_TREES, "LICENSE", "Makefile", "tools/prepare/sources.py", "tools/installer/native",
             "tools/installer/toolchain", "tools/installer/profile.json", "tools/imager_prepare",
             "third_party/windows", "third_party/linux", "third_party/macos")
    for name in roots:
        root = payload.PROJECT / name
        paths = sorted(root.rglob("*")) if root.is_dir() else [root]
        for path in paths:
            if path.is_file() and path.suffix != ".pyc":
                digest.update(path.relative_to(payload.PROJECT).as_posix().encode() + b"\0")
                digest.update(bytes.fromhex(sources.digest(path)))
    return digest.hexdigest()


def verify(runtime):
    binary = runtime / payload.DRIVER
    metal_build.verify_darwin_link(binary)
    if sys.platform == "darwin":
        subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "--all-architectures",
                        binary.parents[2]], check=True)
    else:
        sign_slices(binary.read_bytes(), (runtime / payload.INFO).read_bytes(),
                    (runtime / payload.RESOURCES).read_bytes(), reference=True)


class Slot:
    def __init__(self, folder):
        self.path = folder / f"metal-{sys.platform}-{platform.machine()}.zip"
        self.key = cache_key()

    def restore(self, runtime):
        if not os.path.lexists(self.path):
            return False
        current = storage.snapshot(self.path.parent, self.path)
        if not current or current.links != 1 or current.size > payload.LIMIT:
            raise ValueError(f"Unexpected Metal cache file at {self.path}")
        try:
            with ZipFile(self.path) as archive:
                record = json.loads(archive.comment)
                if (not isinstance(record, dict) or record.get("format") != SCHEMA
                        or archive.namelist() != list(MEMBERS)):
                    raise ValueError("Unrecognized Metal cache archive")
                if record.get("key") != self.key:
                    return False
                for name, item in zip(MEMBERS, archive.infolist(), strict=True):
                    if item.compress_type != ZIP_STORED or not 0 < item.file_size <= current.size:
                        raise ValueError("Unexpected cached member")
                    data = archive.read(item)
                    if record["sha256"][item.filename] != payload.sha(data):
                        raise ValueError(f"SHA-256 mismatch in {item.filename}")
                    path = runtime / name
                    path.parent.mkdir(parents=True, exist_ok=True)
                    with path.open("xb") as out:
                        out.write(data)
        except (BadZipFile, KeyError, TypeError, ValueError) as exc:
            raise ValueError(f"Invalid Metal cache at {self.path}. Inspect it or use --no-build-cache.") from exc
        (runtime / payload.DRIVER).chmod(0o755)
        verify(runtime)
        print(f"Verified cached PectinMetal {self.key[:12]}", flush=True)
        return True

    def publish(self, files):
        # The worker holds the workspace lock. Publish only after checking
        # the new kernel, both signed slices, notices and all signature records.
        hashes = {name: payload.sha(files[name]) for name in MEMBERS}
        with tempfile.TemporaryDirectory(dir=self.path.parent) as tmp:
            staged = Path(tmp) / self.path.name
            with ZipFile(staged, "x", compression=ZIP_STORED) as archive:
                for name in MEMBERS:
                    archive.writestr(name, files[name])
                archive.comment = json.dumps(dict(format=SCHEMA, key=self.key, sha256=hashes)).encode()
            if staged.stat().st_size > payload.LIMIT:
                raise ValueError("Metal cache exceeds the bundle limit")
            staged.replace(self.path)
        print(f"Cached PectinMetal {self.key[:12]} in {self.path}", flush=True)
