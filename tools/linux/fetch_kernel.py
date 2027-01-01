"""Fetch Arm's bare-metal GCC and the radio firmware pinned by Pectin's sources.py."""

import shutil
import subprocess
import tempfile
from pathlib import Path

from projects import PECTIN, WORK

# isort: split
import sources
from image import DEVICE_TREES

ARM = (
    (
        "https://armkeil.blob.core.windows.net/developer/files/downloads/gnu/15.2.rel1/binrel/"
        "arm-gnu-toolchain-15.2.rel1-x86_64-aarch64-none-elf.tar.xz"
    ),
    "66f7ce7c1bf662f589a4caf440812375f3cd8000a033ccf0971127a0726d6921",
)
# Same revisions and digests as sources.runtime(), which also fetches macOS-only inputs.
RADIO = {
    "brcmfmac43455-sdio.bin": (
        sources.RADIO + "cypress/cyfmac43455-sdio-standard.bin",
        "d608f866582519c0a28d86db43040f4f1b98dd1d153e72e9752586546b4a36c3",
    ),
    "brcmfmac43455-sdio.txt": (
        sources.RADIO + "brcm/brcmfmac43455-sdio.txt",
        "ca709be81a78bdb6932936374f39943acbd7af07fae6151011127599a3ce9e3d",
    ),
    "brcmfmac43455-sdio.clm_blob": (
        sources.RADIO + "cypress/cyfmac43455-sdio.clm_blob",
        "9823842cae9fb9a5dd1e5fb31f595516ec7deee341354bef30bb3026eee29cc1",
    ),
    "BCM4345C0.hcd": (
        sources.RAW
        + "RPi-Distro/bluez-firmware/6851250bf9d51ff50e3c5b2cf2111e2419d4335b/broadcom/BCM4345C0.hcd",
        "51c45e77ddad91a19e96dc8fb75295b2087c279940df2634b23baf71b6dea42c",
    ),
}


def fetch_gcc():
    toolchain = WORK / "toolchain"
    toolchain.mkdir(parents=True, exist_ok=True)
    archive = sources.fetch(toolchain / "arm.tar.xz", *ARM)
    if not (toolchain / "gcc/bin/aarch64-none-elf-gcc").is_file():
        with tempfile.TemporaryDirectory(dir=toolchain) as tmp:
            subprocess.run(["tar", "-xf", archive, "-C", tmp, "--strip-components=1"], check=True)
            Path(tmp).rename(toolchain / "gcc")
            Path(tmp).mkdir()


def main():
    fetch_gcc()
    firmware = WORK / "inputs/firmware"
    for name, (url, digest) in RADIO.items():
        sources.fetch(firmware / name, url, digest)
    for name in DEVICE_TREES:
        (firmware / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(WORK / "firmware" / name, firmware / name)
    shutil.copyfile(PECTIN / "tools/prepare/26B131.json", WORK / "inputs/reference.json")


if __name__ == "__main__":
    main()
