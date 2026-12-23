"""Adapt the Mac's own copy of Rosetta 2 to the Cortex-A76.

Apple cores have a mode for x86 floating point that the Cortex-A76 lacks. The patch makes both translators,
the one for programs and the one that runs ahead of time, mark the instructions that need it, see hook.S.
"""
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
FILES = ("libexec/oah/libRosettaRuntime", "lib/libRosettaAot.dylib")  # in /Library/Apple/usr

# emit_word, with None for the call that grows the buffer. The hook replaces the first instruction.
EMIT_WORD = [
    0xA9BE4FF4, 0xA9017BFD, 0x910043FD, 0xAA0103F4, 0xAA0003F3, 0xA940A408, 0x9100110A, 0xEB09015F,
    0x54000083, 0xAA1303E0, None, 0xF9400668, 0xF9400269, 0xB8286934, 0xF9400668, 0x91001108,
    0xF9000668, 0xA9417BFD, 0xA8C24FF4, 0xD65F03C0,
]


def hook(address, emit_word):
    with tempfile.TemporaryDirectory() as directory:
        program = Path(directory) / "hook"
        subprocess.run(["aarch64-elf-gcc", "-nostdlib", "-static", "-Wl,--build-id=none,-e,0", f"-Wl,-Ttext={address:#x}",
                        f"-Wl,--defsym=emit_word={emit_word:#x}", "-x", "assembler-with-cpp", HERE / "hook.S",
                        "-o", program], check=True)
        code = program.with_suffix(".bin")
        subprocess.run(["aarch64-elf-objcopy", "-O", "binary", "-j", ".text", program, code], check=True)
        return code.read_bytes()


def arm64_slice(data):
    if struct.unpack_from(">I", data)[0] != 0xCAFEBABE:
        return 0
    for i in range(struct.unpack_from(">I", data, 4)[0]):
        kind, _, offset, _, _ = struct.unpack_from(">5I", data, 8 + 20 * i)
        if kind == 0x0100000C:
            return offset
    raise ValueError("Rosetta has no arm64 code")


def text_segment(data, start):
    """The end of the last section and of the segment, both from the start of the slice."""
    magic, kind, _, _, count = struct.unpack_from("<5I", data, start)
    if (magic, kind) != (0xFEEDFACF, 0x0100000C):
        raise ValueError("Unexpected Rosetta file format")
    command = start + 32
    for _ in range(count):
        number, size = struct.unpack_from("<II", data, command)
        if number == 0x19 and data[command + 8:command + 24].rstrip(b"\0") == b"__TEXT":
            offset, length = struct.unpack_from("<QQ", data, command + 40)
            sections = struct.unpack_from("<I", data, command + 64)[0]
            ends = []
            for section in range(command + 72, command + 72 + 80 * sections, 80):
                section_size, section_offset = struct.unpack_from("<QI", data, section + 40)
                ends.append(section_offset + section_size)
            return max(ends), offset + length
        command += size
    raise ValueError("Rosetta has no __TEXT segment")


def patch(data):
    start = arm64_slice(data)
    sections_end, segment_end = text_segment(data, start)
    pattern = b"".join(rb"[\s\S]{3}[\x94-\x97]" if word is None else re.escape(struct.pack("<I", word)) for word in EMIT_WORD)
    found = [match.start() - start for match in re.finditer(pattern, data[:start + sections_end]) if match.start() >= start]
    if len(found) != 1 or found[0] % 4:
        raise ValueError("Unknown version of Rosetta. Update macOS on this Mac")
    emit_word, address = found[0], (sections_end + 15) & ~15
    code = hook(address, emit_word)
    end = address + len(code)
    if end > segment_end or any(data[start + address:start + end]):
        raise ValueError("No room for the hook in this version of Rosetta")
    result = bytearray(data)
    result[start + address:start + end] = code
    struct.pack_into("<I", result, start + emit_word, 0x14000000 | (address - emit_word) >> 2)
    return bytes(result)


def install(source, target):
    """Write a patched and signed copy of /Library/Apple/usr. Returns the two files, or none without Rosetta."""
    shutil.rmtree(target, ignore_errors=True)
    if not all((source / name).is_file() for name in FILES):
        return []
    for name in FILES:
        output = target / name
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_bytes(patch((source / name).read_bytes()))
        output.chmod(0o755)
        subprocess.run(["codesign", "-f", "-s", "-", "--preserve-metadata=identifier", output], check=True, capture_output=True)
    for name in ("runtime", "debugserver", "translate_tool"):
        (target / "libexec/oah" / name).symlink_to("/usr/libexec/rosetta/" + name)
    return [target / name for name in FILES]
