"""Read the signed slices and the runtime's existing signature records."""
import hashlib
import re
import struct


def check_metal_transition(before, after, old, new):
    """Compare all 24-byte records and allow only the specified Metal replacement."""
    entries = {before[i:i+24] for i in range(0, len(before), 24)}
    previous = {digest + bytes((2, 0, 0, 0)) for digest in old}
    target = {digest + bytes((2, 0, 0, 0)) for digest in new}
    if (len(old) != 2 or len(new) != 2 or not previous <= entries or
            len(after) != len(before) or after != b"".join(sorted((entries - previous) | target))):
        raise ValueError("Unexpected signature record changes outside the Metal pair")


def signed_slices(binary, *, bundle=None):
    """Yield (CPU type, subtype, CDHash) in file order for Pectin's Mach-O inputs."""
    view = memoryview(binary)
    if view[:4] == b"\xca\xfe\xba\xbe":
        count, = struct.unpack_from(">I", view, 4)
        if not 1 <= count <= 16:
            raise ValueError("Unexpected Mach-O slice count")
        for i in range(count):
            cpu, subtype, offset, size, _ = struct.unpack_from(">5I", view, 8 + 20*i)
            if offset < 8 + 20*count or offset + size > len(view):
                raise ValueError("Invalid Mach-O slice")
            arch, sub, digest = _slice(view[offset:offset+size], bundle)
            if (arch, sub) != (cpu, subtype):
                raise ValueError("Mach-O architecture mismatch")
            yield arch, sub, digest
    else:
        yield _slice(view, bundle)


def _slice(data, bundle):
    magic, cpu, subtype, _, count, size = struct.unpack_from("<6I", data)
    if magic != 0xFEEDFACF or 32 + size > len(data):
        raise ValueError("Expected a 64-bit Mach-O image")
    pos = 32
    for _ in range(count):
        cmd, length = struct.unpack_from("<II", data, pos)
        if length < 8 or pos + length > 32 + size:
            raise ValueError("Invalid Mach-O load command")
        if cmd == 0x1D and length >= 16:  # LC_CODE_SIGNATURE
            start, span = struct.unpack_from("<II", data, pos + 8)
            if start < 32 + size or start + span > len(data):
                raise ValueError("Invalid Mach-O signature range")
            break
        pos += length
    else:
        raise ValueError("Missing Mach-O signature")
    sig = data[start:start+span]
    magic, length, entries = struct.unpack_from(">III", sig)
    if magic != 0xFADE0CC0 or not 12 + 8*entries <= length <= span:
        raise ValueError("Invalid embedded signature")
    slots = {}
    for i in range(entries):
        key, offset = struct.unpack_from(">II", sig, 12 + i*8)
        if key in slots or not 12 + 8*entries <= offset <= length - 8:
            raise ValueError("Invalid signature slot")
        _, size = struct.unpack_from(">II", sig, offset)
        if size < 8 or offset + size > length:
            raise ValueError("Invalid signature blob")
        slots[key] = sig[offset:offset+size]
    directory = slots.get(0, b"")
    if len(directory) < 40 or directory[:4] != b"\xfa\xde\x0c\x02":
        raise ValueError("Missing CodeDirectory")
    if bundle is not None:
        check_metal_pages(directory, data[:start], slots.get(2), *bundle)
    return cpu, subtype, hashlib.sha256(directory).digest()[:20]


def check_metal_pages(directory, code, requirements, info, resources):
    """Check the 26B131 Metal layout, per XNU osfmk/kern/cs_blobs.h.

    The Pi still runs native strict codesign verification before installation.
    """
    offset, ident, special, count, limit, size, kind, _, shift = struct.unpack_from(">5I4B", directory, 16)
    if (not requirements or (size, kind, special, shift) != (32, 2, 3, 14)
            or limit != len(code) or count != (limit + 16383) // 16384
            or offset + count * size != len(directory) or not 44 <= ident < offset - special * size
            or bytes(directory[ident:offset-special*size]).split(b"\0", 1)[0] != b"io.github.cosmo.pectin.driver.Metal"):
        raise ValueError("Unexpected Metal CodeDirectory layout")
    for i, data in enumerate((info, requirements, resources), 1):
        start = offset - i * size
        if hashlib.sha256(data).digest() != directory[start:start+size]:
            raise ValueError(f"Metal special slot {i} differs from CodeDirectory")
    for i in range(count):
        start = offset + i * size
        page = code[i << shift:(i + 1) << shift]
        if hashlib.sha256(page).digest() != directory[start:start+size]:
            raise ValueError(f"Metal code page {i} differs from CodeDirectory")


def signature_table(image):
    """Find the packed, sorted signature table used by tests/runtime.py."""
    for match in re.finditer(re.escape(struct.pack("<III", 1, 8, 2)), image):
        start = match.start() + 32
        if start > len(image):
            continue
        count, = struct.unpack_from("<I", image, start - 4)
        end = start + count * 24
        if count < 2 or end > len(image):
            continue
        records = [image[i:i+24] for i in range(start, end, 24)]
        if records == sorted(set(records)) and len({r[:20] for r in records}) > 1:
            return image[start:end]
    raise ValueError("Missing signature records")


def signature_records(image):
    table = signature_table(image)
    return {table[i:i+20] for i in range(0, len(table), 24)}
