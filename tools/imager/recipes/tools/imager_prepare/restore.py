"""Host LZFSE decoder and the boot-only subset of Pectin's restore workflow."""
import ctypes
import hashlib
import json
from pathlib import Path

from tools.prepare import restore as prepare
from tools.prepare.restore import CACHES, CRYPTEX, SYSTEM, payload


def identity(manifest, build):
    profile = json.loads((Path(__file__).resolve().parents[1] / "installer/profile.json").read_bytes())
    if build != profile["apple_build"] or hashlib.sha256(manifest).hexdigest() != profile["build_manifest_sha256"]:
        raise ValueError("Unsupported Apple build manifest")
    return prepare.identity(manifest, build)


def decompress(blob, size, sha, *, lzfse=None):
    if lzfse is None:
        return prepare.decompress(blob, size, sha)
    decode = lzfse.lzfse_decode_buffer
    decode.restype = ctypes.c_size_t
    decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
    output = ctypes.create_string_buffer(size + 1)
    if decode(output, len(output), blob, len(blob), None) != size:
        raise ValueError("Unexpected LZFSE data length")
    result = output[:size]
    if hashlib.sha256(result).hexdigest() != sha:
        raise ValueError("Unexpected unpacked Apple image")
    return result


def component(archive, manifest, key):
    entry = manifest[key]
    data = archive.read(entry["Info"]["Path"])
    if hashlib.sha384(data).digest() != entry["Digest"]:
        raise ValueError(f"Incorrect IPSW component: {key}")
    return data


def read_components(archive, manifest, directory, *, lzfse=None):
    apple = directory / "inputs/apple"
    apple.mkdir(parents=True, exist_ok=True)

    def read(key):
        return component(archive, manifest, key)

    for key in CACHES:
        (apple / Path(manifest[key]["Info"]["Path"]).name).write_bytes(read(key))
    (apple / "vma2_raw.img").write_bytes(decompress(payload(read("KernelCache"), b"krnl"), 81674240,
        "b9dd1cdf46a499b43fbd2a304ee0da2a2311bfbde5f7bc7bd1cf1e3b9c4b8142", lzfse=lzfse))
    if "MacKernelCache" in manifest:
        # Mac17,7 supplies the USB serial drivers on newer 26B131 trees.
        from kernel.usb_serial import MAC_SHA256
        (apple / "mac_raw.img").write_bytes(decompress(payload(read("MacKernelCache"), b"krnl"),
                                                       123961344, MAC_SHA256, lzfse=lzfse))
    (apple / "DeviceTree.vma2macosap.bin").write_bytes(decompress(payload(read("DeviceTree"), b"dtre"), 61212,
        "c37e061292b2f9c21f5f30c735f0fa5702dd3dd8cd1606b3189e4dce50946903", lzfse=lzfse))
