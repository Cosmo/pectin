"""Linux structural and integrity checks for this build. No Apple trust-policy validation."""

import hashlib
import plistlib
import re
import struct
import subprocess
import sys
from pathlib import Path

from link_metal import recipe


def require(test, message):
    if not test:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).digest()


def check_slice(raw, subtype, info, resources):
    # Mach-O layout from the SDK's mach-o/loader.h, and Apple's CS_CodeDirectory.
    header = struct.unpack_from("<8I", raw)
    require(
        header[:4] == (0xFEEDFACF, 0x100000C, subtype, 8) and header[6] & 1,
        "Wrong bundle architecture or file type",
    )
    at = 32
    signatures = []
    for _ in range(header[4]):
        cmd, size = struct.unpack_from("<II", raw, at)
        require(size >= 8 and size % 8 == 0 and at + size <= 32 + header[5], "Bad Mach-O command")
        if cmd == 0x1D:
            signatures.append(struct.unpack_from("<II", raw, at + 8))
        at += size
    require(at == 32 + header[5] and len(signatures) == 1, "Expected one signature")
    off, length = signatures[0]
    require(off + length == len(raw), "Bad signature extent")
    sig = raw[off:]
    magic, n, count = struct.unpack_from(">3I", sig)
    require(magic == 0xFADE0CC0 and n <= length and count == 3, "Unexpected signature container")
    blobs = {}
    for i in range(count):
        slot, pos = struct.unpack_from(">II", sig, 12 + i * 8)
        size = struct.unpack_from(">I", sig, pos + 4)[0]
        require(pos >= 12 + 8 * count and size >= 8 and pos + size <= n, "Bad signature blob")
        blobs[slot] = sig[pos : pos + size]
    require(
        set(blobs) == {0, 2, 65536} and blobs[65536] == struct.pack(">II", 0xFADE0B01, 8),
        "Expected an ad hoc signature with empty CMS wrapper",
    )
    cd = blobs[0]
    magic, _, _, flags, base, ident, special, total, limit, dsize, dtype, _, shift = struct.unpack_from(
        ">9I4B", cd
    )
    require(
        magic == 0xFADE0C02 and flags & 2 and dsize == 32 and dtype == 2 and shift == 12,
        "Expected ad hoc SHA-256 CodeDirectory with 4 KiB pages",
    )
    require(
        bytes(cd[ident : ident + len(recipe.IDENTIFIER) + 1]) == recipe.IDENTIFIER.encode() + b"\0",
        "CodeDirectory identifier mismatch",
    )
    require(
        limit == off
        and total == (limit + 4095) // 4096
        and base + total * 32 == len(cd)
        and special == 3,
        "CodeDirectory size or coverage mismatch",
    )
    for slot, data in enumerate([info, blobs[2], resources], 1):
        require(
            cd[base - 32 * slot : base - 32 * (slot - 1)] == sha(data), f"Special slot {slot} mismatch"
        )
    for i in range(total):
        require(
            cd[base + 32 * i : base + 32 * (i + 1)] == sha(raw[i * 4096 : min(limit, (i + 1) * 4096)]),
            f"Code page {i} mismatch",
        )
    return total, sha(cd)[:20].hex()


def check(bundle):
    contents = bundle / "Contents"
    exe = contents / "MacOS" / recipe.NAME
    info = (contents / "Info.plist").read_bytes()
    require(plistlib.loads(info) == plistlib.loads(recipe.INFO_PLIST), "Plug-in identity mismatch")
    resources = (contents / "_CodeSignature/CodeResources").read_bytes()
    notices = bundle / recipe.RESOURCE
    require(notices.read_bytes() == recipe.runtime_notices(), "Unexpected notices")
    require(
        plistlib.loads(resources)["files2"]
        == {"Resources/THIRD_PARTY_NOTICES.txt": {"hash2": sha(notices.read_bytes())}},
        "Resource digest mismatch",
    )
    require(
        {p for p in contents.rglob("*") if p.is_file()}
        == {exe, contents / "Info.plist", notices, contents / "_CodeSignature/CodeResources"},
        "Unexpected bundle files",
    )
    buf = memoryview(exe.read_bytes())
    require(struct.unpack_from(">II", buf) == (0xCAFEBABE, 2), "Expected universal Mach-O")
    hashes = {}
    last = 48
    for i, (arch, subtype, pointer) in enumerate([("arm64", 0, 2), ("arm64e", 0x80000002, 12)]):
        cpu, sub, off, length, align = struct.unpack_from(">5I", buf, 8 + i * 20)
        require(
            cpu == 0x100000C
            and sub == subtype
            and align == 14
            and off % 16384 == 0
            and last <= off
            and off + length <= len(buf),
            "Bad universal header",
        )
        last = off + length
        pages, cdhash = check_slice(buf[off:last], subtype, info, resources)

        def inspect(flag, arch=arch):
            return subprocess.check_output(
                ["llvm-objdump", "--macho", "--arch=" + arch, flag, exe], text=True
            )

        dylibs = [ln.split()[0] for ln in inspect("--dylibs-used").splitlines()[1:] if ln.strip()]
        require(
            len(dylibs) == 10
            and all(d.startswith(("/System/Library/Frameworks/", "/usr/lib/")) for d in dylibs),
            f"Unexpected library dependencies: {dylibs}",
        )
        exports = [
            ln.split()[-1] for ln in inspect("--exports-trie").splitlines() if ln.startswith("0x")
        ]
        require(exports == ["_OBJC_CLASS_$_" + recipe.PRINCIPAL], "Incorrect exports")
        formats = re.findall(r"pointer_format = (\d+)", inspect("--chained-fixups"))
        require(formats and set(formats) == {str(pointer)}, "Incorrect chained pointer format")
        hashes[arch] = cdhash
        print(f"{arch}: {pages} pages, 3 special slots, {len(dylibs)} system libraries, CDHash {cdhash}")
    print(f"{len(buf)} bytes, SHA-256 {sha(buf).hex()}")
    return hashes


if __name__ == "__main__":
    check(Path(sys.argv[1]))
