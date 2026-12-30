"""One ephemeral job. Run with -IB in the assembled build directory."""
import argparse
from contextlib import nullcontext
import json
import os
from pathlib import Path
import sys

tree = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(tree), str(tree / "tools/imager_prepare"), str(tree / "tools/prepare")]

from tools.installer.core import components, download, storage, workspace


def media(args):
    if args.ipsw:
        return args.ipsw
    if (args.cache / "boot.zip").is_file():
        if args.action == "build-update":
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
        if args.action == "setup":
            return workspace.setup(args.toolchain, args.packages)
        if args.action == "build-update":
            workspace.available(args.output, ".tar.gz")
            ipsw = media(args)
            if ipsw:
                with components.archive_source(ipsw, 0) as archive:
                    if not (args.cache / "boot.zip").exists():
                        components.fetch(args.cache / "boot.zip", archive)
            return workspace.compile_payload(args.action, args, args.output, work)
        if args.action != "build-image":
            raise ValueError("Unexpected action")
        from tools.installer.filesystem import builder
        builder.preflight(args.cache, work, args.output, args.size)
        ipsw = media(args)
        with (components.archive_source(ipsw, 0) if ipsw else nullcontext()) as archive:
            args.ipsw = archive
            runtime, tfa = workspace.image_inputs(args, work)
            digest = builder.build(runtime, args.cache, args.size, args.output, archive, fast=True, tfa=tfa,
                                   threads=args.threads, work_dir=work)
            # This digest was checked against the uncompressed stream on read-back.
            (tree / "verified-image.sha256").write_text(digest, encoding="ascii")


if __name__ == "__main__":
    run(json.loads(sys.stdin.buffer.read()))
