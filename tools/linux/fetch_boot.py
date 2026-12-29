"""Extract and check the same Apple inputs as Pectin's restore.read_components on Linux."""

from hashlib import sha256
from pathlib import Path

from projects import WORK

# isort: split
from lzfse_decoder import LzfseDecoder

from fetch_system import check_release, restore, stream

PAYLOADS = {
    "KernelCache": (
        "vma2_raw.img",
        b"krnl",
        81674240,
        "b9dd1cdf46a499b43fbd2a304ee0da2a2311bfbde5f7bc7bd1cf1e3b9c4b8142",
    ),
    "DeviceTree": (
        "DeviceTree.vma2macosap.bin",
        b"dtre",
        61212,
        "c37e061292b2f9c21f5f30c735f0fa5702dd3dd8cd1606b3189e4dce50946903",
    ),
}


def fetch():
    out = WORK / "inputs/apple"
    out.mkdir(parents=True, mode=0o700, exist_ok=True)
    decoder = LzfseDecoder()
    with stream.Ipsw() as ipsw:
        manifest = check_release(ipsw.archive.read("BuildManifest.plist"))
        for key in restore.CACHES:
            name = Path(manifest[key]["Info"]["Path"]).name
            (out / name).write_bytes(ipsw.part(key))
            print(name)
        for key, (name, kind, size, digest) in PAYLOADS.items():
            raw = decoder.decode(restore.payload(ipsw.part(key), kind), size)
            if sha256(raw).hexdigest() != digest:
                raise ValueError(f"Unexpected contents in {name}")
            (out / name).write_bytes(raw)
            print(name, digest)


if __name__ == "__main__":
    fetch()
