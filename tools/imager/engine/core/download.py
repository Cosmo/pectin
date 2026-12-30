"""Resume the pinned Apple restore archive and publish it only after full verification."""
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPException
import os
from pathlib import Path
import sys
import time
from urllib.error import HTTPError

import progress
from tools.installer.core import components, storage, workspace
from tools.installer.core.artifact import regular
from tools.installer.core.components import require

CHUNK = 16 * components.MIB
WORKERS = 3


def filename():
    return components.URL.rsplit("/", 1)[1]


def location(folder):
    require(not os.path.lexists(folder) or folder.is_dir(), f"Expected an IPSW directory at {folder}")
    return folder / filename()


def status(folder):
    """Report local bytes without trusting the file, scanning it or accessing Apple."""
    target = location(folder)
    part = target.with_suffix(".ipsw.part")
    if os.path.lexists(target):
        size = regular(target).stat().st_size
        if size != components.SIZE:
            return f"Wrong size ({size:,} bytes). Check {target}"
        return f"Complete size, SHA-256 unchecked ({size / 1e9:.2f} GB)"
    if os.path.lexists(part):
        # Opening the handle gives the current length during a Windows download.
        with regular(part).open("rb") as stream:
            size = os.fstat(stream.fileno()).st_size
        if size > components.SIZE:
            return f"Oversized partial file. Check {part}"
        return f"Partial ({size / 1e9:.2f}/{components.SIZE / 1e9:.2f} GB). Run download to resume."
    return f"Available on demand ({components.SIZE / 1e9:.2f} GB)"


def read_range(offset, count):
    """Retry transport failures. Never retry a failed range or encoding check."""
    require(0 <= offset < components.SIZE and 0 < count <= components.SIZE - offset, "Invalid IPSW range")
    for attempt in range(4):
        try:
            with components.AppleRanges(count) as source:
                source.seek(offset)
                data = source.read(count)
                require(len(data) == count, "Incorrect response length")
                return data
        except (OSError, HTTPException) as error:
            if isinstance(error, HTTPError):
                error.close()
                if error.code not in (408, 429, 500, 502, 503, 504):
                    raise
            if attempt == 3:
                raise OSError(f"Apple range at byte {offset:,} failed after four attempts: {error}") from error
            time.sleep(2 ** attempt)


def iter_range(offset, count):
    """Fetch consecutive ranges in parallel, yielding only the contiguous prefix."""
    require(0 <= offset <= components.SIZE and 0 <= count <= components.SIZE - offset, "Invalid IPSW range")
    pending = deque()
    end = offset + count
    with ThreadPoolExecutor(max_workers=WORKERS) as pool:
        for pos in range(offset, end, CHUNK):
            pending.append(pool.submit(read_range, pos, min(CHUNK, end - pos)))
            if len(pending) == WORKERS:
                yield pending.popleft().result()
        while pending:
            yield pending.popleft().result()


def transfer(stream, start):
    """Issue a bounded number of requests and append only the contiguous prefix."""
    started = last = time.monotonic()
    interval = 0.5 if sys.stderr.isatty() else 10
    total = components.SIZE
    print(f"Downloading {filename()} from byte {start:,} of {total:,}", flush=True)
    for block in iter_range(start, total - start):
        require(stream.write(block) == len(block), "Short IPSW write")
        done = stream.tell()
        now = time.monotonic()
        if done == total or now - last >= interval:
            speed = (done - start) / max(now - started, 0.001)
            progress.display(f"Downloading IPSW  {done * 100 // total:3}%  "
                             f"{done/1e9:.2f}/{total/1e9:.2f} GB  {speed/1e6:.1f} MB/s", final=done == total)
            last = now
    stream.flush()
    os.fsync(stream.fileno())


def ensure(folder: Path) -> Path:
    destination = location(folder.expanduser())
    folder = destination.parent.resolve()
    destination = folder / destination.name
    if os.path.lexists(destination):
        with regular(destination).open("rb") as stream:
            components.verify_ipsw(stream)
            require(os.path.samestat(os.fstat(stream.fileno()), regular(destination).stat()), "IPSW was replaced")
        print(f"Reusing verified IPSW {components.ARCHIVE_SHA256}  {destination}", flush=True)
        return destination

    partial = destination.with_suffix(".ipsw.part")
    existing = os.path.lexists(partial)
    start = regular(partial).stat().st_size if existing else 0
    require(start <= components.SIZE, f"Oversized IPSW partial download: {partial}")
    workspace.check_space((folder, components.SIZE - start))
    folder.mkdir(parents=True, exist_ok=True)
    with partial.open("r+b" if existing else "x+b") as stream:
        try:
            storage.lock_file(stream)
        except OSError as error:
            raise OSError(f"Cannot lock {partial}. Check for another download.") from error
        info = os.fstat(stream.fileno())
        require(info.st_nlink == 1 and os.path.samestat(info, regular(partial).stat()),
                f"Expected a private partial file: {partial}")
        require(stream.seek(0, os.SEEK_END) == start, "Partial IPSW changed. Retry the download.")
        if start < components.SIZE:
            transfer(stream, start)
        components.verify_ipsw(stream)
        require(os.path.samestat(info, regular(partial).stat()), "Partial IPSW was replaced")
        # Same-directory link publishes atomically and fails if another writer won.
        os.link(partial, destination)
    if partial.samefile(destination):
        partial.unlink()
    print(f"{components.ARCHIVE_SHA256}  {destination}", flush=True)
    return destination


def run(args):
    folder = args.download_dir
    try:
        ensure(folder)
    except KeyboardInterrupt:
        raise SystemExit("IPSW download paused. Repeat the command to resume.") from None
