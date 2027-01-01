"""Add Apple's drivers for USB serial ports to the vma2 kernelcache.

Apple leaves them out of the kernel for virtual Macs, so a Flipper Zero, for example, would get no
/dev/cu.usbmodem*. A Mac's kernelcache of the same build has both, linked against the same USB and
serial families. Each one takes the place of a driver for hardware that no Raspberry Pi has.
"""
from bisect import bisect_right
import re
import struct
from typing import NamedTuple

from fileset import COMMAND, FILESET_ENTRY, LC_FILESET_ENTRY, LC_SEGMENT_64, SECTION, SECTION_SIZE, SEGMENT, load_commands

# A Mac kernelcache of 26B131. Any other Mac has the same drivers at other addresses.
MAC_SHA256 = "2d5bd65de9a4e6b6df5bea206b782fc81dd4f7506c7f201c7f4073a6c6ef429c"
DRIVERS = (  # driver, the one it replaces
    ("com.apple.driver.usb.serial", "com.apple.driver.AppleEmbeddedLightSensor"),
    ("com.apple.driver.usb.cdc.acm", "com.apple.driver.AppleConvergedIPCOLYBTControl"),
)
SEGMENTS = ("__TEXT", "__TEXT_EXEC", "__DATA_CONST", "__DATA")
LC_SYMTAB, LC_DYSYMTAB, LC_FUNCTION_STARTS, LC_CHAINED_FIXUPS = 0x2, 0xB, 0x26, 0x80000034
# LC_UUID, LC_BUILD_VERSION and LC_SOURCE_VERSION hold no addresses.
PLAIN_COMMANDS = {0x1B, 0x32, 0x2A}
CHAINED_PTR_64_KERNEL_CACHE = 8
NEXT_MASK = 0xFFF << 51  # distance to the next pointer of the page, in units of 4 bytes
TARGET_MASK = 0x3FFFFFFF
CACHE_LEVEL = 3 << 30
KMOD_INFO_ADDRESS = 156  # of the Mach-O header, a plain number instead of a pointer in the chain


class Segment(NamedTuple):
    address: int
    size: int

    def __contains__(self, address):
        return self.address <= address < self.address + self.size


class Collection:
    """A kernelcache whose file offsets follow its addresses, segment by segment."""

    def __init__(self, image):
        self.image = image
        self.mapped = []
        self.entries = {}
        fixups = []
        for pos, command, length in load_commands(image):
            if command == LC_SEGMENT_64:
                _, _, _, address, _, offset, size, *_ = SEGMENT.unpack_from(image, pos)
                self.mapped.append((address, offset, size))
            elif command == LC_FILESET_ENTRY:
                _, _, address, offset, name, _ = FILESET_ENTRY.unpack_from(image, pos)
                end = image.index(b"\0", pos + name, pos + length)
                self.entries[bytes(image[pos + name:end]).decode()] = (pos, length, name, offset)
            elif command == LC_CHAINED_FIXUPS:
                fixups.append(struct.unpack_from("<I", image, pos + 8)[0])
        self.mapped.sort()
        self.base = self.mapped[0][0]
        self.fixups, = fixups

    def offset(self, address, size=1):
        start, offset, length = self.mapped[bisect_right(self.mapped, (address, 1 << 64)) - 1]
        if not start <= address <= address + size <= start + length:
            raise ValueError(f"No file contents at {address:#x}")
        return offset + address - start

    def segments(self, bundle):
        found = {}
        for pos, command, _ in load_commands(self.image, self.entries[bundle][3]):
            if command == LC_SEGMENT_64:
                _, _, name, address, size, *_ = SEGMENT.unpack_from(self.image, pos)
                found[name.rstrip(b"\0").decode()] = Segment(address, size)
        return found

    def symbols(self, bundle):
        for pos, command, _ in load_commands(self.image, self.entries[bundle][3]):
            if command != LC_SYMTAB:
                continue
            table, count, strings, _ = struct.unpack_from("<4I", self.image, pos + 8)
            for i in range(count):
                name, kind, _, _, address = struct.unpack_from("<IBBHQ", self.image, table + 16 * i)
                if kind & 0xE0 == 0 and kind & 0xE == 0xE:  # defined in a section, no debug entry
                    yield bytes(self.image[strings + name:self.image.index(b"\0", strings + name)]).decode(), address

    def pages(self, segment):
        """Yield (position of its start entry, page address, size) of each page of pointers in a segment."""
        starts = self.fixups + struct.unpack_from("<I", self.image, self.fixups + 4)[0]
        for i in range(struct.unpack_from("<I", self.image, starts)[0]):
            info = struct.unpack_from("<I", self.image, starts + 4 + 4 * i)[0]
            if not info:
                continue
            _, size, kind, offset, _, count = struct.unpack_from("<IHHQIH", self.image, starts + info)
            if kind != CHAINED_PTR_64_KERNEL_CACHE:
                raise ValueError(f"Unexpected pointer format {kind}")
            for page in range(count):
                address = self.base + offset + page * size
                if address < segment.address + segment.size and address + size > segment.address:
                    yield starts + info + 22 + 2 * page, address, size

    def chain(self, entry, page):
        """Yield (address, value) of every pointer in a page."""
        step = struct.unpack_from("<H", self.image, entry)[0]
        if step == 0xFFFF:
            return
        address = page + step
        while True:
            value = struct.unpack_from("<Q", self.image, self.offset(address, 8))[0]
            yield address, value
            if not value & NEXT_MASK:
                return
            address += (value & NEXT_MASK) >> 51 << 2

    def pointers(self, segment):
        return [(address, value) for entry, page, _ in self.pages(segment)
                for address, value in self.chain(entry, page) if address in segment]

    def replace_pointers(self, segment, new):
        """Put `new` {address: value} in place of a segment's pointers, among those of its neighbors."""
        left = dict(new)
        for entry, page, size in self.pages(segment):
            chain = {a: v for a, v in self.chain(entry, page) if a not in segment}
            chain |= {a: left.pop(a) for a in list(left) if page <= a < page + size}
            order = sorted(chain)
            struct.pack_into("<H", self.image, entry, order[0] - page if order else 0xFFFF)
            for address, after in zip(order, [*order[1:], None]):
                step = (after - address) if after else 0
                if step % 4 or step >> 2 > 0xFFF:
                    raise ValueError(f"Pointers too far apart at {address:#x}")
                struct.pack_into("<Q", self.image, self.offset(address, 8),
                                 chain[address] & ~NEXT_MASK | step >> 2 << 51)
        if left:
            raise ValueError("Pointers outside the pages with pointers")


def place(source, room):
    """Move each segment to an address with the same offset in its 4 KiB page, if there is room."""
    moved = {}
    for name in SEGMENTS:
        old, space = source[name], room[name]
        address = space.address + (old.address - space.address) % 4096
        if address + old.size > space.address + space.size and name == "__DATA":
            address = space.address + (old.address - space.address) % 16
        if address + old.size > space.address + space.size:
            raise ValueError(f"No room for {name}: {old.size:#x} bytes")
        moved[name] = address - old.address
    return moved


def relocate_code(words, start, segments, moved):
    """Point ADRP at the new addresses. All other references stay inside the code."""
    code = segments["__TEXT_EXEC"]
    result = list(words)

    def signed(value, bits):
        return value - (value >> (bits - 1) << bits)

    for i, word in enumerate(words):
        pc = start + 4 * i
        inside = None
        if word & 0x7C000000 == 0x14000000:  # B, BL
            inside = pc + 4 * signed(word & 0x3FFFFFF, 26)
        elif word & 0x3B000000 == 0x18000000:  # LDR (literal)
            inside = pc + 4 * signed(word >> 5 & 0x7FFFF, 19)
        elif word & 0x9F000000 == 0x10000000:  # ADR
            inside = pc + signed((word >> 5 & 0x7FFFF) << 2 | word >> 29 & 3, 21)
        if inside is not None and inside not in code:
            raise ValueError(f"Reference out of the code at {pc:#x}")
        if word & 0x9F000000 != 0x90000000:
            continue
        page = (pc & ~0xFFF) + (signed((word >> 5 & 0x7FFFF) << 2 | word >> 29 & 3, 21) << 12)
        register, after = word & 31, words[i + 1]
        # ADD Xd, Xd, #imm12 right after ADRP Xd gives the whole address.
        added = after & 0xFFC003FF == 0x91000000 | register << 5 | register
        if added:
            names = [name for name, s in segments.items() if page + (after >> 10 & 0xFFF) in s]
        else:
            names = [name for name, s in segments.items() if page < s.address + s.size and page + 4096 > s.address]
        if len(names) != 1:
            raise ValueError(f"Ambiguous address at {pc:#x}: {names}")
        shift = moved[names[0]]
        if shift % 4096:
            if not added:
                raise ValueError(f"Expected ADRP and ADD at {pc:#x}")
            target = page + (after >> 10 & 0xFFF) + shift
            result[i + 1] = after & ~(0xFFF << 10) | (target & 0xFFF) << 10
            page = target & ~0xFFF
        else:
            page += shift
        distance = page - (pc + moved["__TEXT_EXEC"] & ~0xFFF) >> 12
        if not -(1 << 20) <= distance < 1 << 20:
            raise ValueError(f"Address out of range at {pc:#x}")
        result[i] = word & 0x9F00001F | (distance & 3) << 29 | (distance >> 2 & 0x7FFFF) << 5
    return result


def header(mac, bundle, moved, target, room):
    """The driver's Mach-O header with its new addresses and an empty symbol table."""
    start = mac.entries[bundle][3]
    size = 32 + struct.unpack_from("<I", mac.image, start + 20)[0]
    result = bytearray(mac.image[start:start + size])
    for pos, command, length in load_commands(result):
        if command == LC_SEGMENT_64:
            fields = list(SEGMENT.unpack_from(result, pos))
            name = fields[2].rstrip(b"\0").decode()
            if name == "__LINKEDIT":
                fields[3:7] = room["linkedit"]
            else:
                fields[3] += moved[name]
                fields[5] = target.offset(fields[3], fields[4])
            SEGMENT.pack_into(result, pos, *fields)
            for sec in range(pos + SEGMENT.size, pos + length, SECTION_SIZE):
                section = list(SECTION.unpack_from(result, sec))
                section[2] += moved[name]
                section[4] = target.offset(section[2], section[3])
                SECTION.pack_into(result, sec, *section)
        elif command == LC_SYMTAB:
            struct.pack_into("<4I", result, pos + 8, *room["symtab"])
        elif command in (LC_DYSYMTAB, LC_FUNCTION_STARTS):
            result[pos + 8:pos + length] = bytes(length - 8)
        elif command not in PLAIN_COMMANDS:
            raise ValueError(f"Unexpected load command {command:#x} in {bundle}")
    return result


def description(collection, bundle):
    """The extent of a driver's dictionary in the list of drivers, which XNU reads as text."""
    start, size = next((offset, size) for pos, command, _ in load_commands(collection.image) if command == LC_SEGMENT_64
                       for _, _, name, _, _, offset, size, *_ in [SEGMENT.unpack_from(collection.image, pos)]
                       if name.rstrip(b"\0") == b"__PRELINK_INFO")
    text = bytes(collection.image[start:start + size])
    found = [m for m in re.finditer(rb"\n\t\t<dict>\n.*?\n\t\t</dict>(?=\n)", text, re.S)
             if b"\n\t\t\t<key>CFBundleIdentifier</key>\n\t\t\t<string>" + bundle.encode() + b"</string>\n" in m[0]]
    if len(found) != 1:
        raise ValueError(f"Expected one description of {bundle}, found {len(found)}")
    return start, text, found[0].span()


def own_address(contents, segment, header, moved):
    """Correct the address of the header in kmod_info, the only address outside the chains of pointers."""
    found = [i for i in range(0, len(contents) - 7, 4)
             if 0xFFFFFE00 == struct.unpack_from("<I", contents, i + 4)[0]]
    if segment != "__DATA":
        if found:
            raise ValueError(f"Unexpected address in {segment}")
        return contents
    if found != [KMOD_INFO_ADDRESS] or struct.unpack_from("<Q", contents, found[0])[0] != header:
        raise ValueError("Unexpected addresses in __DATA")
    result = bytearray(contents)
    struct.pack_into("<Q", result, found[0], header + moved["__TEXT"])
    return bytes(result)


def describe(mac, target, bundle, replaced, moved):
    _, text, (first, last) = description(mac, bundle)
    entry = text[first:last]
    for key, segment in (("_PrelinkExecutableLoadAddr", "__TEXT"), ("_PrelinkExecutableSourceAddr", "__TEXT"),
                         ("_PrelinkKmodInfo", "__DATA")):
        pattern = rb"(<key>%s</key>\n\t\t\t<integer>)(-?\d+)(</integer>)" % key.encode()
        entry, count = re.subn(pattern, lambda m: m[1] + str(int(m[2]) + moved[segment]).encode() + m[3], entry)
        if count != 1:
            raise ValueError(f"Expected {key} in the description of {bundle}")
    start, text, (first, last) = description(target, replaced)
    size = len(text)
    text = (text[:first] + entry + text[last:]).rstrip(b"\0")
    if len(text) >= size:
        raise ValueError("No room for the description of the drivers")
    target.image[start:start + size] = text.ljust(size, b"\0")


def names_by_address(collection):
    found = {}
    for bundle in collection.entries:
        for name, address in collection.symbols(bundle):
            found.setdefault(address, []).append((bundle, name))
    return found


def add(image, mac_image, translate):
    """Replace two unused drivers of `image`. `translate` adapts instructions to the Cortex-A76."""
    mac, target = Collection(mac_image), Collection(image)
    names = names_by_address(mac)
    exports = {}
    for bundle in target.entries:
        for name, address in target.symbols(bundle):
            exports.setdefault((bundle, name), set()).add(address)
    for bundle, replaced in DRIVERS:
        source, room = mac.segments(bundle), target.segments(replaced)
        source.pop("__LINKEDIT"), room.pop("__LINKEDIT")
        if set(source) != set(SEGMENTS) or set(room) != set(SEGMENTS):
            raise ValueError(f"Unexpected segments in {bundle} or {replaced}")
        moved = place(source, room)
        for name, address in mac.symbols(bundle):
            for segment in SEGMENTS:
                if address in source[segment]:
                    exports.setdefault((bundle, name), set()).add(address + moved[segment])

        def new_address(address):
            for segment in SEGMENTS:
                if address in source[segment]:
                    return address + moved[segment]
            found = {a for key in names.get(address, ()) for a in exports.get(key, ())}
            if len(found) != 1:
                raise ValueError(f"{bundle} needs {names.get(address, hex(address))}, found {len(found)}")
            return found.pop()

        pointers = {}
        for segment in ("__DATA_CONST", "__DATA"):
            pointers[segment] = {}
            for address, value in mac.pointers(source[segment]):
                if value & CACHE_LEVEL:
                    raise ValueError(f"Pointer to another kernel collection in {bundle}")
                offset = new_address(mac.base + (value & TARGET_MASK)) - target.base
                pointers[segment][address + moved[segment]] = value & ~TARGET_MASK | offset

        old = {command: pos for pos, command, _ in load_commands(image, target.entries[replaced][3])}
        table, _, strings, _ = struct.unpack_from("<4I", image, old[LC_SYMTAB] + 8)
        linkedit, = [SEGMENT.unpack_from(image, pos)[3:7] for pos, command, _ in
                     load_commands(image, target.entries[replaced][3]) if command == LC_SEGMENT_64
                     and SEGMENT.unpack_from(image, pos)[2].rstrip(b"\0") == b"__LINKEDIT"]
        top = header(mac, bundle, moved, target, {"linkedit": linkedit, "symtab": (table, 0, strings, 0)})

        for segment in SEGMENTS:
            old_segment, space = source[segment], room[segment]
            start = mac.offset(old_segment.address, old_segment.size)
            contents = bytes(mac_image[start:start + old_segment.size])
            if segment != "__TEXT_EXEC":
                body = len(top) if segment == "__TEXT" else 0
                contents = contents[:body] + own_address(contents[body:], segment, source["__TEXT"].address, moved)
            if segment == "__TEXT":
                contents = bytes(top) + contents[len(top):]
            elif segment == "__TEXT_EXEC":
                words = struct.unpack(f"<{len(contents) // 4}I", contents)
                contents = translate(struct.pack(f"<{len(words)}I", *relocate_code(
                    words, old_segment.address, source, moved)))
            if len(contents) != old_segment.size:
                raise ValueError(f"The size of {segment} changed")
            if segment in pointers:
                target.replace_pointers(space, {})
            start = target.offset(space.address, space.size)
            image[start:start + space.size] = bytes(space.size)
            start = target.offset(old_segment.address + moved[segment], old_segment.size)
            image[start:start + old_segment.size] = contents
            if segment in pointers:
                target.replace_pointers(space, pointers[segment])

        describe(mac, target, bundle, replaced, moved)
        pos, length, name, _ = target.entries.pop(replaced)
        if name + len(bundle) >= length:
            raise ValueError(f"No room for the name {bundle}")
        address = source["__TEXT"].address + moved["__TEXT"]
        struct.pack_into("<QQ", image, pos + COMMAND.size, address, target.offset(address))
        image[pos + name:pos + length] = bundle.encode().ljust(length - name, b"\0")
        target.entries[bundle] = (pos, length, name, target.offset(address))
        print(f"[pectin:usb-serial] {bundle} replaces {replaced} at {address:#x}")
