"""Package a verified kernel and its original signed Metal bundle for an existing Pi."""
import gzip
import io
import json
from pathlib import Path
import re
import tarfile

from graphics.metal.notices import runtime_notices
from tools.installer.core import reference
from tools.installer.core.artifact import verify_file
from tools.installer.core.payload import (BUILD, DRIVER, FILES, KERNEL, LIMIT, NOTICES, PROJECT,
                                          check_pair, checksums, parse_checksums, sha)

ROOT = f"Pectin-Update-{BUILD}"


def preflight():
    # An update replaces only the executable and kernel. Detect a known
    # change to the sealed resources before downloading or compiling.
    previous = parse_checksums(reference.previous_manifest())
    if sha(runtime_notices()) != previous[NOTICES]:
        raise ValueError("This source changes Metal resources relative to 53baed0. "
                         "The two-file update cannot install them. Build a disk image instead.")


def package(files, slices):
    if reference.matches(files[KERNEL]) or sha(files[DRIVER]) == reference.METAL:
        raise ValueError("Expected a new 26B131 kernel and Metal driver")
    return package_files(files, reference.previous_manifest(), slices)


def read_archive(path):
    """Read selected regular members only. Never extract or run an input archive."""
    verify_file(path)
    files = {}
    root = None
    allowed = {*FILES, "SHA256SUMS", "PREVIOUS.sha256", "update.json", "LICENSE", "update.sh", "pectin-boot"}
    with tarfile.open(path, "r:gz") as archive:
        for index, member in enumerate(archive):
            if index >= 128 or member.offset_data + member.size > 256 << 20:
                raise ValueError("Oversized update archive")
            prefix, _, name = member.name.partition("/")
            if root is None:
                root = prefix
            if (not re.fullmatch(r"[a-zA-Z0-9._-]+", prefix) or prefix in (".", "..")
                    or prefix != root or ".." in name.split("/") or name.startswith("/") or "\\" in name):
                raise ValueError("Invalid archive layout")
            if (not member.isreg() or member.issparse() or member.size > LIMIT
                    or member.size <= 0 or name in files):
                raise ValueError(f"Invalid update member: {member.name}")
            if name in allowed:
                files[name] = archive.extractfile(member).read()
            else:
                raise ValueError(f"Unexpected update member: {name}")
    if root != ROOT or files.keys() != allowed:
        raise ValueError("Incomplete Pectin update package")
    return files


def package_files(files, previous, slices):
    new = checksums(files)
    old = parse_checksums(previous)
    if set(old) != set(FILES) or previous != "".join(f"{old[n]}  {n}\n" for n in FILES).encode():
        raise ValueError("Invalid previous version manifest")
    for name in FILES:
        if name not in (KERNEL, DRIVER) and old[name] != sha(files[name]):
            raise ValueError("Bundle resources changed. A two-file update is unsafe.")
    if old[KERNEL] == sha(files[KERNEL]):
        raise ValueError("The kernel is already at this version")
    metadata = {"format": 1, "build": BUILD, "cdhash": slices,
                "previous": sha(previous), "target": sha(new)}
    return {**{name: files[name] for name in FILES},
            "PREVIOUS.sha256": previous, "SHA256SUMS": new,
            "update.json": (json.dumps(metadata, indent=2, sort_keys=True) + "\n").encode(),
            "update.sh": Path(__file__).with_name("update.sh").read_bytes().replace(b"\r\n", b"\n"),
            "pectin-boot": (PROJECT / "tools/storage/boot/pectin-boot").read_bytes().replace(b"\r\n", b"\n"),
            "LICENSE": (PROJECT / "LICENSE").read_bytes().replace(b"\r\n", b"\n")}


def write_archive(path, files):
    with path.open("xb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", compresslevel=6, mtime=0) as stream:
        with tarfile.open(fileobj=stream, mode="w|") as archive:
            for name, data in sorted(files.items()):
                entry = tarfile.TarInfo(ROOT + "/" + name)
                entry.mode = 0o755 if name in ("update.sh", "pectin-boot", DRIVER) else 0o644
                entry.size = len(data)
                archive.addfile(entry, io.BytesIO(data))


def verify(path):
    files = read_archive(path)
    previous = reference.previous_manifest()
    if files["PREVIOUS.sha256"] != previous:
        raise ValueError("The archive does not match the reviewed 53baed0 baseline")
    slices = check_pair(files, notices_sha256=parse_checksums(previous)[NOTICES])
    expected = package_files(files, previous, slices)
    if files != expected:
        raise ValueError("Unexpected installer or update metadata")
    print(files["update.json"].decode().strip())
    return files
