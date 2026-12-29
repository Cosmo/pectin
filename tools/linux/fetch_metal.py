"""Stage pinned SDK, compiler inputs and Linux signing tool under work/cross."""

import os
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from tempfile import TemporaryDirectory

from projects import PECTIN, WORK

# isort: split
import sources

X = WORK / "cross"
CONDA = "https://conda.anaconda.org/conda-forge/"
ARCHIVES = {
    "llvm.conda": (
        CONDA + "osx-arm64/llvmdev-23.1.7-hdfa3884_0.conda",
        "c1f3ec53b112053cee77500fea39b4db09495cdcdebe0ed3f5a415f8f4429c16",
    ),
    "rt.conda": (
        CONDA + "noarch/compiler-rt23_osx-arm64-23.1.7-hf777676_1.conda",
        "7a584c49351a700b0472493f0063edeaefaff1975e3ca3e92287db4c26451083",
    ),
    "sdk.tar.xz": (
        "https://github.com/joseluisq/macosx-sdks/releases/download/15.5/MacOSX15.5.sdk.tar.xz",
        "c15cf0f3f17d714d1aa5a642da8e118db53d79429eb015771ba816aa7c6c1cbd",
    ),
    "rc.tar.gz": (
        (
            "https://github.com/indygreg/apple-platform-rs/releases/download/apple-codesign/0.29.0/"
            "apple-codesign-0.29.0-x86_64-unknown-linux-musl.tar.gz"
        ),
        "dbe85cedd8ee4217b64e9a0e4c2aef92ab8bcaaa41f20bde99781ff02e600002",
    ),
}


def main():
    if os.geteuid() == 0:
        raise SystemExit("Run without sudo.")
    X.mkdir(parents=True, exist_ok=True)
    webkit = (
        "https://raw.githubusercontent.com/WebKit/WebKit/956f84cfdc69442db08021f699979c0f62757b34/"
        "Source/ThirdParty/libwebrtc/Source/webrtc/webkit_sdk/WebKit/"
    )
    with ThreadPoolExecutor(max_workers=4) as pool:
        jobs = [
            pool.submit(sources.fetch, X / name, url, digest) for name, (url, digest) in ARCHIVES.items()
        ]
        for line in (PECTIN / "media/hevc/spi/HEADERS.sha").read_text().splitlines():
            sha, name = line.split()
            jobs.append(pool.submit(sources.fetch, X / "webkit" / name, webkit + name, sha))
        for job in jobs:
            job.result()
    (X / "llvm").mkdir(exist_ok=True)
    for name in ["llvm.conda", "rt.conda"]:
        with TemporaryDirectory(dir=X) as td:
            subprocess.run(["unzip", "-qq", X / name, "pkg-*", "-d", td], check=True)
            (package,) = Path(td).glob("pkg-*.tar.zst")
            subprocess.run(["tar", "--zstd", "-xf", package, "-C", X / "llvm"], check=True)
    subprocess.run(["tar", "-xJf", X / "sdk.tar.xz", "-C", X], check=True)
    subprocess.run(["tar", "-xzf", X / "rc.tar.gz", "-C", X, "--strip-components=1"], check=True)


if __name__ == "__main__":
    main()
