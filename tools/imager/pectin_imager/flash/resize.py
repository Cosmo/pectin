"""Fit a fresh Pectin image in private scratch space before authorizing any drive I/O."""
import hashlib
import os
import stat
import tempfile
from uuid import UUID

from engine.filesystem import file_io
from recipes.tools.imager_prepare import layout
from . import ranges

BLOCK = 4096
ROLES = {"Macintosh HD": 1, "Macintosh HD - Data": 64, "Preboot": 16, "VM": 8}


def _require(condition):
    if not condition:
        raise ValueError("Unexpected APFS layout. Use a fresh Pectin Imager build.")


def _runs(tool, image, start, end, cancel):
    return [((a-start)//BLOCK, (b-start)//BLOCK)
            for a, b in ranges.apfs_ranges(tool, image, start, end, cancel)]


def _container(tool, image, start, end, cancel, work):
    current = tool.read.Container(image, start)
    sb = current.sb
    _require(sb["block_count"] * BLOCK == end - start and len(current.volumes) == len(ROLES)
             and {v.name: v.sb["role"] for v in current.volumes} == ROLES
             and all(not v.sealed and not v.sb["num_snapshots"] for v in current.volumes))
    entries = current.omap.entries()
    _require(set(entries) == {v.oid for v in current.volumes}
             and all(xid == current.xid for xid, _ in entries.values()))
    runs = _runs(tool, image, start, end, cancel)
    _require(runs[0] == (0, 1) and runs[-1][1] == sb["omap_oid"] + 2
             and current.omap.root == sb["omap_oid"] + 1)

    # Reproduce the source checkpoint using the same pinned writer as the builder.
    # Only its container metadata can be replaced. Every volume block stays in place.
    with tempfile.TemporaryFile(dir=work) as test:
        file_io.sparse(test)
        writer = tool.write.ContainerWriter(test, 0, sb["block_count"], sb["desc_base"],
                                            current.xid, sb["spaceman_oid"])
        if runs[-1][0] == sb["desc_base"]:
            # Original builder puts the volumes between the pool and object map.
            payload = runs[1:-1] + [(writer.space.next, sb["omap_oid"])]
            writer.space.next = sb["omap_oid"]
        else:
            # A fitted image has all container metadata after its volumes.
            _require(runs[-1][0] < sb["desc_base"] and writer.space.next == sb["omap_oid"])
            payload = runs[1:-1] + [(runs[-1][0], sb["desc_base"])]
        _require(all(payload[-1][0] <= original_block < payload[-1][1]
                     for _, original_block in entries.values()))
        _finish(writer, current, payload)
        for block in writer.written:
            _require(file_io.pread(test.fileno(), BLOCK, block * BLOCK) == current.read(block))
    return current, payload


def _finish(writer, original, payload):
    for first, last in payload:
        writer.space.mark(first, last - first)
    writer.next_oid = original.sb["next_oid"]
    writer.volumes = [(v.oid, original.omap[v.oid]) for v in original.volumes]
    return writer.finish(UUID(bytes=original.sb["uuid"]))


def _copy(src, dst, count, cancel, digest):
    while count:
        if cancel.is_set():
            raise InterruptedError("Image preparation cancelled.")
        data = src.read(min(count, 4 << 20))
        if not data or dst.write(data) != len(data):
            raise OSError("Short iBoot transfer.")
        digest.update(data)
        count -= len(data)


def fit(tool, image, capacity, cancel, work):
    """Modify only a verified, disposable raw file. Never call on a user image or device."""
    info = os.fstat(image.fileno())
    _require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1)
    image.seek(0)
    front = image.read(2 * layout.MIB)
    size, secondary, parts = layout.geometry(front)
    _require(image.seek(0, os.SEEK_END) == size)
    image.seek(size - len(secondary))
    _require(image.read(len(secondary)) == secondary)
    if size == capacity:
        return
    store, boot, root, isc = [p[-1] for p in parts]
    primary, backup, target = layout.encode_map(capacity, root, UUID(bytes_le=front[568:584]), store, boot, isc)
    start, end = parts[2][2:4]
    new_end = target[2][3]
    blocks = (new_end - start) // BLOCK
    if not tool.write.MIN_BLOCKS <= blocks <= tool.write.MAX_BLOCKS:
        raise ValueError("Unsupported APFS container size.")
    current, payload = _container(tool, image, start, end, cancel, work)
    if payload[-1][1] >= blocks:
        raise ValueError("The APFS data does not fit on the selected drive.")
    identities = [(v.oid, v.block) for v in current.volumes]
    # Save the entire allocated iBoot content before moving it, even for overlapping ranges.
    before = hashlib.sha256()
    after = hashlib.sha256()
    with tempfile.TemporaryFile(dir=work) as saved:
        boot_runs = _runs(tool, image, end, parts[3][3], cancel)
        for a, b in boot_runs:
            image.seek(end + a*BLOCK)
            _copy(image, saved, (b-a)*BLOCK, cancel, before)
        saved.seek(0)
        image.truncate(min(end, new_end))
        image.seek(capacity - len(backup))
        image.write(backup)
        for a, b in boot_runs:
            image.seek(new_end + a*BLOCK)
            _copy(saved, image, (b-a)*BLOCK, cancel, after)
    _require(before.digest() == after.digest())
    # Put the new checkpoint and space manager after the last volume block. Never
    # move a System, Data or Preboot extent when the checkpoint rings change size.
    writer = tool.write.ContainerWriter(image, start, blocks, payload[-1][1],
                                        current.xid, current.sb["spaceman_oid"])
    free = _finish(writer, current, payload)
    writer.read_back()
    image.seek(0)
    image.write(primary)
    image.flush()
    os.fsync(image.fileno())
    resized = tool.read.Container(image, start)
    _require(resized.sb["block_count"] == blocks and resized.sb["uuid"] == current.sb["uuid"]
             and [(v.oid, v.block) for v in resized.volumes] == identities)
    updated = _runs(tool, image, start, new_end, cancel)
    _require(updated[:-1] == [(0, 1), *payload[:-1]] and updated[-1] == (payload[-1][0], writer.space.next)
             and blocks - sum(b-a for a, b in updated) == free)
    _require(_runs(tool, image, new_end, target[3][3], cancel) == boot_runs)
    actual = hashlib.sha256()
    for a, b in boot_runs:
        image.seek(new_end + a*BLOCK)
        for chunk in file_io.logical_blocks(image, (b-a)*BLOCK, 4 << 20):
            actual.update(chunk)
    _require(actual.digest() == before.digest())
    image.seek(0)
    _require(layout.geometry(image.read(2*layout.MIB))[2] == target)
