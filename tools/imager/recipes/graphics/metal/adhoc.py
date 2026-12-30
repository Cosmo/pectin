"""Ad-hoc SHA-256 seals for the two PectinMetal slices produced by ld64.lld.

The wire layout follows Apple's XNU osfmk/kern/cs_blobs.h, the SDK's
mach-o/loader.h and the 26B131 PectinMetal reference bundle. No identities,
entitlements, detached signatures or arbitrary signing options.
"""
import hashlib
import plistlib
import struct

PAGE = 16384
IDENTIFIER = b"io.github.cosmo.pectin.driver.Metal\0"
REQUIREMENTS = struct.pack(">3I", 0xfade0c01, 12, 0)
EMPTY_CMS = struct.pack(">2I", 0xfade0b01, 8)
HEADER = struct.Struct(">9I4B4I4Q")


def sha(data):
    return hashlib.sha256(data).digest()


def seal(code, text_size, info, resources):
    """Return the embedded signature, excluding the linker's unused capacity."""
    pages = (len(code) + PAGE - 1) // PAGE
    offset = HEADER.size + len(IDENTIFIER) + 3 * 32
    # CodeDirectory v0x20400, CS_ADHOC, no executable flags for MH_BUNDLE.
    header = HEADER.pack(0xfade0c02, offset + pages * 32, 0x20400, 2, offset,
                         HEADER.size, 3, pages, len(code), 32, 2, 0, 14,
                         0, 0, 0, 0, 0, 0, text_size, 0)
    slots = sha(resources) + sha(REQUIREMENTS) + sha(info)
    hashes = b"".join(sha(code[p:p+PAGE]) for p in range(0, len(code), PAGE))
    directory = header + IDENTIFIER + slots + hashes
    req = 36 + len(directory)
    cms = req + len(REQUIREMENTS)
    index = struct.pack(">9I", 0xfade0cc0, cms + len(EMPTY_CMS), 3, 0, 36, 2, req, 65536, cms)
    return index + directory + REQUIREMENTS + EMPTY_CMS


def layout(part, subtype):
    magic, cpu, sub, kind, count, size = struct.unpack_from("<6I", part)
    if (magic, cpu, sub, kind) != (0xfeedfacf, 0x100000c, subtype, 8) or size + 32 > len(part):
        raise ValueError("Expected a PectinMetal Mach-O bundle")
    pos = 32
    text_size = signature = linkedit = None
    for _ in range(count):
        cmd, length = struct.unpack_from("<II", part, pos)
        if length < 8 or length % 8 or pos + length > 32 + size:
            raise ValueError("Invalid Mach-O command")
        if cmd == 0x19 and length >= 72:
            name, addr, vmsize, start, span = struct.unpack_from("<16s4Q", part, pos+8)
            if name.rstrip(b"\0") == b"__TEXT":
                if text_size is not None or start or addr or span != vmsize:
                    raise ValueError("Expected one zero-based __TEXT segment")
                text_size = span
            if name.rstrip(b"\0") == b"__LINKEDIT":
                if linkedit is not None or start + span != len(part):
                    raise ValueError("Invalid __LINKEDIT extent")
                linkedit = start
        if cmd == 0x1d:
            if signature is not None or length != 16:
                raise ValueError("Invalid LC_CODE_SIGNATURE command")
            signature = struct.unpack_from("<II", part, pos+8)
        pos += length
    if not text_size or not signature or not linkedit or pos != size + 32:
        raise ValueError("Incomplete PectinMetal load commands")
    start, capacity = signature
    if not 32 + size <= text_size <= linkedit <= start or start + capacity != len(part):
        raise ValueError("Expected a terminal signature in __LINKEDIT")
    return text_size, start, capacity


def sign_slices(raw, info, resources, *, reference=False):
    """Sign fresh linker output or check a reference without altering its bytes."""
    data = bytearray(raw)
    if struct.unpack_from(">II", data) != (0xcafebabe, 2):
        raise ValueError("Expected a two-slice universal binary")
    end = 48
    for index, subtype in enumerate((0, 0x80000002)):
        cpu, sub, start, size, align = struct.unpack_from(">5I", data, 8 + index * 20)
        if ((cpu, sub, align) != (0x100000c, subtype, 14) or start < end
                or start % PAGE or start + size > len(data)):
            raise ValueError("Invalid PectinMetal slice or alignment")
        end = start + size
        part = memoryview(data)[start:end]
        text_size, offset, capacity = layout(part, subtype)
        blob = seal(part[:offset], text_size, info, resources)
        if len(blob) > capacity:
            raise ValueError("Insufficient signature space from the Mach-O linker")
        if reference:
            if part[offset:offset+len(blob)] != blob:
                raise ValueError("Reference PectinMetal seal differs from the 16 KiB profile")
        else:
            part[offset:] = blob.ljust(capacity, b"\0")
    if end != len(data):
        raise ValueError("Unexpected data after the Metal slices")
    return bytes(data)


def resource_manifest(notices):
    """Recreate the resource rules observed on the 53baed0 non-Intel bundle.

    All hashes come from the new build. The legacy files entry uses SHA-1
    alongside the SHA-256 files2 entry required by the signed resource slot.
    """
    name = "Resources/THIRD_PARTY_NOTICES.txt"
    localized = {
        r"^Resources/.*\.lproj/": {"optional": True, "weight": 1000.0},
        r"^Resources/.*\.lproj/locversion.plist$": {"omit": True, "weight": 1100.0},
        r"^Resources/Base\.lproj/": {"weight": 1010.0},
    }
    nested = "^(Frameworks|SharedFrameworks|PlugIns|Plug-ins|XPCServices|Helpers|MacOS|Library/(Automator|Spotlight|LoginItems))/"
    rules = {
        **localized,
        r".*\.dSYM($|/)": {"weight": 11.0},
        r"^(.*/)?\.DS_Store$": {"omit": True, "weight": 2000.0},
        nested: {"nested": True, "weight": 10.0},
        "^.*": True,
        r"^Info\.plist$": {"omit": True, "weight": 20.0},
        "^PkgInfo$": {"omit": True, "weight": 20.0},
        "^Resources/": {"weight": 20.0},
        "^[^/]+$": {"nested": True, "weight": 10.0},
        r"^embedded\.provisionprofile$": {"weight": 20.0},
        r"^version\.plist$": {"weight": 20.0},
    }
    manifest = {
        "files": {name: hashlib.sha1(notices).digest()},
        "files2": {name: {"hash2": sha(notices)}},
        "rules": {**localized, "^Resources/": True, "^version.plist$": True},
        "rules2": rules,
    }
    # CFPropertyList writes integer-valued real weights without a fraction.
    return plistlib.dumps(manifest).replace(b".0</real>", b"</real>")


def sign_bundle(universal, bundle):
    contents = bundle / "Contents"
    info = (contents / "Info.plist").read_bytes()
    if plistlib.loads(info)["CFBundleIdentifier"].encode() + b"\0" != IDENTIFIER:
        raise ValueError("Unexpected bundle identifier")
    name = "Resources/THIRD_PARTY_NOTICES.txt"
    resources = resource_manifest((contents / name).read_bytes())
    signed = sign_slices(universal.read_bytes(), info, resources)
    directory = contents / "_CodeSignature"
    directory.mkdir()
    (directory / "CodeResources").write_bytes(resources)
    binary = contents / "MacOS/PectinMetal"
    with binary.open("xb") as stream:
        stream.write(signed)
    binary.chmod(0o755)
