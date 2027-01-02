"""Discover occupied blocks in fresh Pectin images, before requesting disk access."""
from contextlib import contextmanager
from pathlib import Path
import struct
import tempfile

from engine.filesystem import volume_tools
from recipes.tools.imager_prepare import layout


def boot_ranges(fat, stream, start, end, root):
    """Include both FATs, reserved sectors and every allocated cluster, even if zero."""
    bpb = fat.bpb(stream, start)
    sectors = (end - start) // layout.SECTOR
    geometry = fat.geometry(sectors)
    expected = dict(label="BOOT", type="FAT32", sectors=sectors, fats=2, reserved=fat.RESERVED,
                    root=2, **{k: geometry[k] for k in ("spc", "fat_sectors", "data_start")})
    if any(bpb[key] != value for key, value in expected.items()):
        raise ValueError("Unsupported BOOT filesystem geometry.")
    stream.seek(start + bpb["reserved"] * layout.SECTOR)
    n = geometry["fat_sectors"] * layout.SECTOR
    table = stream.read(n)
    if len(table) != n or stream.read(n) != table:
        raise ValueError("BOOT allocation tables disagree.")
    data = stream.tell()
    yield start, data
    size = geometry["cluster_bytes"]
    limit = geometry["clusters"] + 2

    def entry(index):
        return struct.unpack_from("<I", table, index * 4)[0] & 0x0fffffff

    if not entry(bpb["root"]):
        raise ValueError("The BOOT root directory is marked free.")
    for index in range(2, limit):
        link = entry(index)
        if link:
            # The builder emits forward-only chains. Reject loops before reading files.
            if link < 0x0ffffff8 and not (index < link < limit and entry(link)):
                raise ValueError("Invalid BOOT cluster chain.")
            offset = data + (index - 2) * size
            yield offset, offset + size
    files = fat.read_files(stream, start)
    binding = b"root=PARTUUID=" + str(root).upper().encode("ascii")
    if binding not in files.get("cmdline.txt", b"").split() or not files.get("kernel_2712.img"):
        raise ValueError("BOOT does not identify this Pectin installation.")


def apfs_ranges(tool, stream, start, end, cancelled):
    def read(offset, length):
        if cancelled.is_set():
            raise InterruptedError("Allocation check cancelled.")
        if offset < 0 or length <= 0 or offset + length > end - start:
            raise ValueError("Read outside APFS partition.")
        stream.seek(start + offset)
        return stream.read(length)

    header = read(0, 4096)
    if len(header) != 4096 or header[:8] != tool.checksum(header):
        raise ValueError("Incorrect APFS superblock checksum.")
    if struct.unpack_from("<Q", header, 40)[0] * 4096 != end - start:
        raise ValueError("APFS container size does not match GPT.")
    runs = tool.allocated(read, end - start)
    # A previous installation may have left valid checkpoints with newer transaction IDs.
    # Only accept a fresh layout whose complete descriptor and data rings are allocated.
    desc_count, data_count, desc, data = struct.unpack_from("<IIQQ", header, 104)
    for block, count in ((desc, desc_count), (data, data_count)):
        if not any(a <= block * 4096 and (block + count) * 4096 <= b for a, b in runs):
            raise ValueError("APFS checkpoint area is not fully allocated.")
    for a, b in runs:
        if not 0 <= a < b <= end - start or a % 4096 or b % 4096:
            raise ValueError("Invalid APFS allocation range.")
        yield start + a, start + b


def coalesce(ranges):
    """Trade small gaps for sequential transfers on flash media."""
    merged = []
    for a, b in ranges:
        if a < 0 or a >= b or a % layout.SECTOR or b % layout.SECTOR or (merged and a < merged[-1][1]):
            raise ValueError("Invalid or overlapping flash ranges.")
        if merged and a - merged[-1][1] <= layout.MIB:
            merged[-1] = merged[-1][0], b
        else:
            merged.append((a, b))
    return tuple(merged)


@contextmanager
def filesystem(cache, work):
    """Use only the builder's SHA-256 pinned modules. No downloads or elevated imports."""
    if not volume_tools.cached(cache):
        raise ValueError("Sparse Flash needs the filesystem tools from an image build. "
                         "Restore the build cache before flashing.")
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=work, prefix="allocation-") as tmp:
        yield volume_tools.filesystem(cache, Path(tmp).resolve(), offline=True)


def discover(stream, tool, cancelled):
    stream.seek(0)
    _, _, parts = layout.geometry(stream.read(2 * layout.MIB))
    runs = list(coalesce(boot_ranges(tool.fat, stream, *parts[1][2:4], parts[2][4])))
    for _, _, start, end, _ in parts[2:]:
        runs.extend(coalesce(apfs_ranges(tool, stream, start, end, cancelled)))
    return tuple(runs)
