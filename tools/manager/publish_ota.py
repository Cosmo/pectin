"""Build a private signed Pectin feed. No upload or access to a mounted drive."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile
import zipfile

repo = Path(__file__).resolve().parents[2]
imager = repo / "tools/imager"
sys.path[:0] = [str(imager), str(imager / "recipes"), str(repo)]
from engine.core import boot_package as pkg, payload
from engine.core.boot_package import require, sha
from pectin_imager.boot import paired


def checked_artifact(path):
    require(path.is_file() and not path.is_symlink() and 0 < path.stat().st_size <= pkg.ARCHIVE_LIMIT,
            "Expected a regular Pectin archive")
    sidecar = path.with_name(path.name + ".sha256")
    require(sidecar.is_file() and not sidecar.is_symlink() and sidecar.stat().st_size < 1024,
            "Keep the adjacent .sha256 file with the archive")
    with path.open("rb") as handle:
        digest = hashlib.file_digest(handle, "sha256").hexdigest()
    require(sidecar.read_text(encoding="utf8").splitlines() == [f"{digest}  {path.name}"],
            "Archive SHA-256 mismatch")


def installer_pair(path):
    # Pectin Installer saves a checksummed runtime alongside a new image.
    # Never extract paths or run scripts from it.
    files = {}
    with tarfile.open(path, "r:gz") as archive:
        for index, item in enumerate(archive):
            require(index < 128 and item.offset_data + item.size <= 256 << 20, "Oversized runtime")
            root, _, name = item.name.partition("/")
            require(root == "Pectin-Update-" + payload.BUILD, "Wrong Pectin Installer build")
            if name in (payload.KERNEL, payload.DRIVER, "SHA256SUMS"):
                limit = 65536 if name == "SHA256SUMS" else pkg.LIMIT
                require(name not in files and item.isreg() and not item.issparse() and 0 < item.size <= limit,
                        "Unexpected baseline member")
                files[name] = archive.extractfile(item).read()
    require(len(files) == 3, "Missing kernel, Metal or checksums in runtime")
    hashes = payload.parse_checksums(files.pop("SHA256SUMS"))
    require(all(sha(data) == hashes[name] for name, data in files.items()), "Runtime pair checksum mismatch")
    return files[payload.KERNEL], files[payload.DRIVER]


def baseline(path):
    return source_profile(path)[:2]


def source_profile(path):
    if not path.name.endswith(".recovery.zip"):
        checked_artifact(path)
    if path.name.endswith(".tar.gz"):
        return *installer_pair(path), {}
    require(0 < path.stat().st_size <= pkg.ARCHIVE_LIMIT, "Unexpected baseline size")
    raw = path.read_bytes()
    if path.name.endswith(".recovery.zip"):
        require(path.name.endswith("-" + sha(raw) + ".recovery.zip"), "Imager recovery checksum mismatch")
    if pkg.paired_backup(raw):
        with zipfile.ZipFile(path) as archive:
            if pkg.TARGET in archive.namelist():
                meta, saved = paired.unpack_backup(raw)
                return saved[pkg.KERNEL], saved[pkg.METAL], meta
    meta, kernel, driver = pkg.read(raw)
    require(driver, "Use a paired BOOT package as the baseline")
    return kernel, driver, meta


def prepare(previous, update, resources, version):
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9._-]{0,47}", version), "Invalid version")
    old, current, profile = source_profile(previous)
    checked_artifact(update)
    meta, kernel, driver, firmware = pkg.read_full(update.read_bytes())
    require(driver and old != kernel and (firmware or set(meta["firmware"]) == pkg.BASE),
            "Expected a new paired kernel and matching firmware layout")
    with zipfile.ZipFile(resources) as archive:
        metal = {n: archive.read(n) for n in (payload.INFO, payload.NOTICES, payload.RESOURCES)}
    require(pkg.hashes({**metal, payload.DRIVER: driver}) == meta["metal"], "Unexpected Metal resources")
    # Check both signed slices against the kernel's allowlist before signing any transition.
    paired.validate(old, kernel, {**metal, payload.DRIVER: current}, driver)
    manifest = dict(format="Pectin-OTA-1", version=version, build=meta["build"],
                    previousKernel=sha(old), previousDriver=sha(current), kernel=sha(kernel), driver=sha(driver),
                    resources={n.removeprefix(payload.BUNDLE): sha(v) for n, v in metal.items()},
                    firmware=meta["firmware"], stamp=meta["tf_a_time"], nvram=meta["nvram"])
    if firmware:
        previous_fw = profile.get("firmware", {})
        require(pkg.BASE <= previous_fw.keys() <= firmware.keys()
                and all(re.fullmatch("[0-9a-f]{64}", h) for h in previous_fw.values()),
                "BOOT v3 needs a previous BOOT package or Imager pair backup with known firmware")
        require(profile.get("nvram", meta["nvram"]) == meta["nvram"], "NVRAM layout changed")
        manifest.update(format="Pectin-OTA-2", previousFirmware=previous_fw)
        # Recovery archives bind exact bytes. Build packages permit just the TF-A timestamp to vary.
        if profile["format"] in (pkg.V3, "Pectin-BOOT-2"):
            manifest["previousStamp"] = profile["tf_a_time"]
    return json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode(), (kernel, driver, *firmware.values())


def publish(args):
    key, output = args.key.resolve(strict=True), args.output.resolve()
    require(not key.is_relative_to(output) and not key.is_relative_to(repo), "Store the key outside the feed and checkout")
    message, blobs = prepare(args.previous, args.update, args.resources, args.version)
    def openssl(*params):
        return subprocess.check_output([args.openssl, *params])
    public = openssl("pkey", "-in", key, "-pubout", "-outform", "DER")
    require(public.startswith(bytes.fromhex("302a300506032b6570032100")) and len(public) == 44, "Expected Ed25519")
    pinned = base64.b64encode(public[-32:]).decode()
    source = Path(__file__).with_name("Sources") / "PectinCore/Updates.swift"
    require(f'let signingKey = "{pinned}"' in source.read_text(encoding="utf-8"), "Wrong publisher key")
    with tempfile.TemporaryDirectory() as work:
        path = Path(work) / "payload"
        path.write_bytes(message)
        signature = openssl("pkeyutl", "-sign", "-rawin", "-inkey", key, "-in", path)
        (path.parent / "signature").write_bytes(signature)
        openssl("pkeyutl", "-verify", "-rawin", "-inkey", key, "-in", path, "-sigfile", path.parent / "signature")
    envelope = json.dumps({"payload": base64.b64encode(message).decode(),
                           "signature": base64.b64encode(signature).decode()}).encode()
    output.mkdir(mode=0o700, parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as work:
        for blob in blobs:
            path = Path(work) / sha(blob)
            path.write_bytes(blob)
            require(sha(path.read_bytes()) == path.name, "Feed read-back failed")
            os.replace(path, output / path.name)
        manifest = Path(work) / "manifest.json"
        manifest.write_bytes(envelope)
        os.replace(manifest, output / manifest.name)
    print("Signed private feed", output, args.version, sha(blobs[0])[:12], sha(blobs[1])[:12])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("previous", "update", "resources", "output", "key"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--openssl", default="openssl")
    parser.add_argument("--version", required=True)
    publish(parser.parse_args())
