"""Write and read back a checked Pectin installation using bounded, aligned I/O."""
from dataclasses import dataclass
import hashlib
import mmap
import os
import struct

from recipes.tools.imager_prepare import layout

CHUNK = 4 * layout.MIB
FRONT = 2 * layout.MIB


@dataclass(frozen=True)
class Plan:
    capacity: int
    runs: tuple
    primary: bytes
    backup: bytes

    @property
    def total(self):
        return FRONT + len(self.backup) + sum(b - a for a, b in self.runs)

    def regions(self):
        for a, b in self.runs:
            yield a, b, None
        yield self.capacity - len(self.backup), self.capacity, self.backup
        yield 0, FRONT, self.primary


def plan(source, capacity, runs):
    """Recheck both GPTs and partition bounds, including inside the Windows helper."""
    source.seek(0)
    start = source.read(FRONT)
    size, secondary, parts = layout.geometry(start)
    if source.seek(0, os.SEEK_END) != size:
        raise ValueError("Source length differs from the partition map.")
    source.seek(size - len(secondary))
    if source.read(len(secondary)) != secondary:
        raise ValueError("Invalid backup GPT.")
    primary, backup = layout.map_for_drive(start, capacity)
    runs = tuple(runs)
    previous = FRONT
    required = {p[2] for p in parts[1:]}
    for a, b in runs:
        if (type(a) is not int or type(b) is not int or a % layout.SECTOR or b % layout.SECTOR
                or not previous <= a < b or not any(p[2] <= a < b <= p[3] for p in parts[1:])):
            raise ValueError("Flash range outside its partition or out of order.")
        required.discard(a)
        previous = b
    if required:
        raise ValueError("Missing BOOT or APFS metadata.")
    return Plan(capacity, runs, bytes(primary).ljust(FRONT, b"\0"), bytes(backup))


def _sync(target):
    target.flush()
    os.fsync(target.fileno())


def _pass(source, target, selection, notify, check, expected=None):
    writing = expected is None
    phase = "Writing" if writing else "Verifying"
    notify(phase, 0)
    done = last = 0
    total = selection.total
    receipts = []
    # Windows unbuffered disk I/O needs sector-aligned buffer addresses too.
    with mmap.mmap(-1, CHUNK) as buffer:
        for index, (start, end, generated) in enumerate(selection.regions()):
            if writing and start == 0:
                _sync(target)  # Persist the payload and secondary GPT first.
            check()
            if target.seek(start) != start:
                raise OSError("Incorrect destination offset.")
            if writing and generated is None and source.seek(start) != start:
                raise OSError("Incorrect source offset.")
            digest = hashlib.sha256(struct.pack("<QQ", start, end - start))
            for offset in range(start, end, CHUNK):
                count = min(CHUNK, end - offset)
                with memoryview(buffer)[:count] as block:
                    if writing and generated is not None:
                        block[:] = generated
                    elif (source if writing else target).readinto(block) != count:
                        raise OSError(f"Short read at byte {offset}.")
                    digest.update(block)
                    if writing and target.write(block) != count:
                        raise OSError(f"Short write at byte {offset}.")
                done += count
                percent = min(99, done * 100 // total)
                if percent != last:
                    check()
                    notify(phase, percent)
                    last = percent
            if not writing and digest.digest() != expected[index]:
                raise ValueError(f"Read-back SHA-256 mismatch at bytes {start} to {end - 1}.")
            receipts.append(digest.digest())
    if writing:
        _sync(target)
    check()
    notify(phase, 100)
    return receipts


def transfer(source, target, selection, notify, check):
    """Source must stay write-locked from the checksum pass through verification."""
    receipts = _pass(source, target, selection, notify, check)
    _pass(None, target, selection, notify, check, receipts)
    return hashlib.sha256(b"".join(receipts)).hexdigest()
