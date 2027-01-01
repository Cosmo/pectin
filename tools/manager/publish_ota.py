"""Build a private two-file Pectin feed. No upload or access to a mounted drive."""
import argparse
import base64
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

repo = Path(__file__).resolve().parents[2]
imager = repo / "tools/imager"
sys.path[:0] = [str(imager), str(imager / "recipes"), str(repo)]
from engine.core import boot_package as pkg, payload
from engine.core.boot_package import require, sha
from kernel.image import DEVICE_TREES
from pectin_imager.boot import paired


def baseline(path):
    raw = path.read_bytes()
    if pkg.paired_backup(raw):
        with zipfile.ZipFile(path) as archive:
            if pkg.TARGET in archive.namelist():
                meta, saved = pkg.unpack(raw, paired.MEMBERS)
                require(meta["format"] == paired.FORMAT and meta["files"] == pkg.hashes(saved),
                        "Invalid Imager recovery archive")
                return saved[pkg.KERNEL], saved[pkg.METAL]
    _, kernel, driver = pkg.read(raw)
    require(driver, "Use a paired BOOT package as the baseline")
    return kernel, driver


def prepare(previous, update, resources, version):
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9._-]{0,47}", version), "Invalid version")
    old, current = baseline(previous)
    meta, kernel, driver = pkg.read(update.read_bytes())
    require(driver and old != kernel and set(meta["firmware"]) == {pkg.STUB, *DEVICE_TREES},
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
    return json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode(), (kernel, driver)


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
