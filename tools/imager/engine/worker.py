"""One ephemeral job. Run with -IB in the assembled build directory."""
import argparse
from contextlib import nullcontext
import json
import os
from pathlib import Path
import sys

tree = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(tree), str(tree / "tools/prepare"), str(tree / "kernel")]

from tools.installer.core import components, download, storage, workspace


def media(args):
    if args.ipsw:
        return args.ipsw
    if (args.cache / components.BOOT_CACHE).is_file():
        if args.action in ("build-update", "build-boot"):
            return None
        from tools.installer.filesystem.volume_inputs import VOLUMES
        if all((args.cache / n).is_file() for n in [components.MANIFEST, *(v[0] for v in VOLUMES.values())]):
            return None
    path = download.location(args.download_dir)
    return path if os.path.lexists(path) else None


def run(options):
    args = argparse.Namespace(**options)
    for name in ("cache", "packages", "compiled", "work_dir", "toolchain", "download_dir", "output", "ipsw"):
        if getattr(args, name, None):
            setattr(args, name, Path(getattr(args, name)))
    if args.action == "download":
        return download.run(args)
    if args.action == "cache":
        return storage.cache(args)
    with storage.using(args), workspace.scratch(args.work_dir) as work:
        if args.action in ("setup", "build-boot"):
            from tools.installer.filesystem import volume_tools
            volume_tools.filesystem(args.cache, work)
        if args.action == "setup":
            return workspace.setup(args.toolchain, args.packages)
        if args.action == "build-boot":
            from tools.installer.core import boot_package
            workspace.available(args.output, ".boot.zip")
            ipsw = media(args)
            stub = work / "tf-a.bin"
            with (components.archive_source(ipsw, 0) if ipsw else nullcontext()) as archive:
                files, _ = workspace.build_runtime(args, work, archive, stub=stub)
                return boot_package.build(files, args.cache, stub, args.output)
        if args.action == "build-update":
            from tools.installer.core import update
            workspace.available(args.output, ".tar.gz")
            update.preflight()
            ipsw = media(args)
            with (components.archive_source(ipsw, 0) if ipsw else nullcontext()) as archive:
                return workspace.build_update(args, work, archive)
        if args.action != "build-image":
            raise ValueError("Unexpected action")
        from tools.installer.filesystem import builder
        applications = None
        if getattr(args, "manager", None):
            from tools.installer.filesystem import manager
            if args.manager == "latest":
                approved, applications = manager.latest(work)
            else:
                approved, applications = manager.read(args.manager["path"], args.manager["sha256"])
            print("Pectin Manager ARM64 SHA-256 " + approved["sha256"], flush=True)
        builder.preflight(args.cache, work, args.output, args.size)
        ipsw = media(args)
        with (components.archive_source(ipsw, 0) if ipsw else nullcontext()) as archive:
            args.ipsw = archive
            runtime, tfa = workspace.image_inputs(args, work)
            digest = builder.build(runtime, args.cache, args.size, args.output, archive, fast=True, tfa=tfa,
                                   threads=args.threads, work_dir=work, private=getattr(args, "private", None),
                                   applications=applications)
            if applications:
                from tools.installer.core import boot_package, payload
                # A fresh device-tree seed makes even two builds of one commit distinct.
                # Preserve the exact input bytes for the next signed OTA transition.
                original = Path(args.baselines) / (payload.sha(runtime[payload.KERNEL]) + ".boot.zip")
                boot_package.build(runtime, args.cache, tfa, original)
                print(f"Private OTA baseline  {original}", flush=True)
            # This digest was checked against the uncompressed stream on read-back.
            (tree / "verified-image.sha256").write_text(digest, encoding="ascii")


if __name__ == "__main__":
    run(json.loads(sys.stdin.buffer.read()))
