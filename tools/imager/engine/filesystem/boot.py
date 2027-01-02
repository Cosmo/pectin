"""Add the single BOOT/overlays directory to a freshly formatted FAT32 volume.

Project Malum v0.3.6 owns the BPB, root files and VFAT name encoding. Its
formatter packs clusters consecutively, starting at 2. Allocate the directory
and its children in the next free clusters before publishing the private file.
"""
import os
import re
import struct
import time

from tools.installer.core.components import require


def write(fat, stream, size, files, *, volume_id, hidden_sectors):
    root = dict(files)
    overlays = root.pop("overlays")
    now = time.time()
    info = fat.write(stream, 0, size, root, label="BOOT", volume_id=volume_id,
                     hidden_sectors=hidden_sectors, when=now)
    cluster = info["cluster_bytes"]
    data = info["data_start"] * fat.SECTOR
    first = 2 + info["used_clusters"]
    cursor = first + 1
    links = [fat.EOC]
    writes = []

    def read(offset, count):
        stream.seek(offset)
        result = stream.read(count)
        require(len(result) == count, "Short BOOT read")
        return result

    def entry(name, used, attrs, start, length):
        short = fat.short_name(name, used)
        used.add(short)
        return b"".join(fat._lfn_entries(name, fat.lfn_checksum(short))) + fat._sfn_entry(
            short, attrs, start, length, now)

    entries = [fat._sfn_entry(b".          ", fat.ATTR_DIR, first, 0, now),
               fat._sfn_entry(b"..         ", fat.ATTR_DIR, 0, 0, now)]
    used = set()
    for name, blob in overlays.items():
        require(re.fullmatch(r"[a-z0-9-]+\.dtbo", name) and blob, "Invalid firmware overlay")
        count = (len(blob) + cluster - 1) // cluster
        entries.append(entry(name, used, fat.ATTR_ARCHIVE, cursor, len(blob)))
        writes.append((data + (cursor - 2) * cluster, blob))
        links.extend(range(cursor + 1, cursor + count))
        links.append(fat.EOC)
        cursor += count
    directory = b"".join(entries)
    require(len(directory) + fat.ENTRY <= cluster and cursor <= 2 + info["clusters"],
            "BOOT overlay directory exceeds its allocation")
    writes.append((data + (first - 2) * cluster, directory.ljust(cluster, b"\0")))

    # The reviewed root fits one cluster. Refuse a changed layout.
    root_block = read(data, cluster)
    names = set()
    for pos in range(0, cluster, fat.ENTRY):
        if not root_block[pos]:
            break
        if root_block[pos + 11] != fat.ATTR_LFN:
            names.add(root_block[pos:pos + 11])
    record = entry("overlays", names, fat.ATTR_DIR, first, 0)
    require(pos + len(record) + fat.ENTRY <= cluster, "BOOT root directory full")
    writes.append((data + pos, record))
    allocation = struct.pack(f"<{len(links)}I", *links)
    for i in range(fat.FATS):
        offset = (fat.RESERVED + i * info["fat_sectors"]) * fat.SECTOR + first * 4
        require(read(offset, len(allocation)) == bytes(len(allocation)), "BOOT cluster already allocated")
        writes.append((offset, allocation))
    for sector in (1, 7):
        offset = sector * fat.SECTOR + 488
        free, nxt = struct.unpack("<II", read(offset, 8))
        require(nxt == first and free >= len(links), "Inconsistent FAT32 free space")
        writes.append((offset, struct.pack("<II", free - len(links), cursor)))
    for offset, payload in writes:
        stream.seek(offset)
        require(stream.write(payload) == len(payload), "Short FAT32 write")
    stream.flush()
    os.fsync(stream.fileno())
    require(fat.read_files(stream, 0) == root, "FAT32 root read-back failed")
    for offset, payload in writes:
        require(read(offset, len(payload)) == payload, "FAT32 overlay read-back failed")
