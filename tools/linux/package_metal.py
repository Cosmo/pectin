"""Package the two Mach-O slices and sign our locally built plug-in ad hoc."""

from pathlib import Path
from tempfile import TemporaryDirectory

from check_metal import check
from link_metal import BINARY, T, X, recipe, run

DEST = X / "output/Library/GPUBundles"
NAME = "PectinMetal.bundle"


def package(directory):
    bundle = directory / NAME
    contents = bundle / "Contents"
    exe = contents / "MacOS" / recipe.NAME
    exe.parent.mkdir(parents=True)
    (contents / "Info.plist").write_text(recipe.INFO_PLIST)
    notices = bundle / recipe.RESOURCE
    notices.parent.mkdir()
    notices.write_bytes(recipe.runtime_notices())
    arm64e = T / "device.arm64e"
    run(X / "prepare-slice", BINARY, arm64e)
    run("llvm-lipo", "-create", BINARY, arm64e, "-output", exe)
    exe.chmod(0o755)
    run(X / "rcodesign", "--config-file", "/dev/null", "sign", bundle)
    # The build tree is private. The packaged plug-in must be readable by other users.
    for path in [bundle, *bundle.rglob("*")]:
        path.chmod(0o755 if path.is_dir() or path == exe else 0o644)
    return bundle


if __name__ == "__main__":
    DEST.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=DEST) as stage:
        # Keep the last working build until a new package passes the Linux checks.
        temp = Path(stage)
        bundle = package(temp)
        hashes = check(bundle)
        report = temp / "CDHASHES.txt"
        report.write_text("".join(f"{arch:6} {value}\n" for arch, value in hashes.items()))
        target = DEST / NAME
        if target.exists():
            print("Checking previous build before replacing it", flush=True)
            check(target)
            target.rename(temp / "previous")
        try:
            bundle.rename(target)
        except OSError:
            if (temp / "previous").exists():
                (temp / "previous").rename(target)
            raise
        report.replace(DEST / report.name)
        print(f"Built {target}")
