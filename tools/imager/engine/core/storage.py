"""User directory preferences and conservative cleanup of pinned downloads."""
from collections import namedtuple
from contextlib import contextmanager, ExitStack, nullcontext
import heapq
import json
import os
from pathlib import Path
import stat
import sys

from tools.imager_prepare import sources
from tools.installer.core import payload, workspace
from tools.installer.core.components import require

DEFAULTS = {"download-dir": "downloads", "cache": "cache", "work-dir": "tmp", "toolchain": "tools",
            "packages": "packages", "output-dir": "output"}
GROUPS = ("volumes", "firmware", "sources", "packages", "all")
# Shared with the earlier CLI so both programs can safely share a download cache.
LOCK = ".pectin-installer.lock"
Snapshot = namedtuple("Snapshot", "size links identity")


def linked(st):
    return stat.S_ISLNK(st.st_mode) or getattr(st, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT


def lock_file(file):
    """Non-blocking lock released automatically when the caller closes the file."""
    if sys.platform == "win32":
        import msvcrt
        file.seek(0)
        msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
    else:
        import fcntl
        fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)


def using(args):
    compiled = getattr(args, "compiled", None)
    if compiled:
        compiled.mkdir(mode=0o700, parents=True, exist_ok=True)
        require(compiled.resolve() == compiled and not linked(compiled.lstat()),
                "Use a private local directory for compiled bundles.")
    return locked(getattr(args, k, None) for k in ("cache", "packages", "compiled"))


@contextmanager
def locked(folders):
    """Hold OS locks across the job. Keep the inode so later users lock the same file."""
    with ExitStack() as stack:
        for folder in sorted({f.resolve() for f in folders if f and not f.is_file()}):
            folder.mkdir(parents=True, exist_ok=True)
            marker = folder / LOCK
            if os.path.lexists(marker):
                st = marker.lstat()
                require(not linked(st) and stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and not st.st_size,
                        f"Unexpected cache lock file at {marker}")
            file = stack.enter_context(marker.open("ab"))
            try:
                lock_file(file)
            except OSError as error:
                raise ValueError(f"Cache busy or locking unavailable at {folder}") from error
        yield


def pins(group):
    """Only entries with a digest in the trusted checkout or portable application."""
    if group == "volumes":
        from tools.installer.filesystem import volume_inputs
        return {name: sha for name, _, sha in volume_inputs.VOLUMES.values()}
    if group == "firmware":
        radio = {n: sha for n, (_, sha) in sources.RADIO_FILES.items()}
        return {"firmware/" + name: sha for name, sha in (sources.BOOT_TREES | radio).items()}
    if group == "sources":
        from tools.installer.filesystem import volume_tools
        items = {
            "mesa-26.3.2.tar.xz": sources.MESA_SHA, "tf-a-2.16.0.tar.gz": sources.TFA_SHA,
            volume_tools.WINDOWS_IPSW: volume_tools.WINDOWS_SHA, volume_tools.MAC_IPSW: volume_tools.MAC_SHA,
            volume_tools.IPSW_ARCHIVE: volume_tools.IPSW_SHA,
            **{"malum/" + name: sha for name, sha in volume_tools.MODULES.items()},
        }
        if workspace.SOURCE:
            from tools.installer.toolchain import metal_build
            items.update({"llvm-arm64.tar.gz": metal_build.LLVM_SHA, "082-41241.pkg": metal_build.SDK_SHA})
            for line in (payload.PROJECT / "media/hevc/spi/HEADERS.sha").read_text().splitlines():
                sha, name = line.split()
                items["webkit/" + name] = sha
        return items
    if group == "packages" and workspace.SOURCE:
        from tools.installer.toolchain import macos_tools, windows_tools
        items = {"arm.zip": windows_tools.ARM_SHA, "lzfse.tar.gz": sources.LZFSE_SHA,
                 macos_tools.ARM: macos_tools.ARM_SHA, Path(macos_tools.MAMBA).name: macos_tools.MAMBA_SHA}
        for name in ("windows/msys2.json", "linux/ubuntu-24.04.json", "macos/osx-64.json"):
            lock = payload.PROJECT / "third_party" / name
            items.update({Path(pkg).name: sha for pkg, sha in json.loads(lock.read_bytes()).items()})
        return items
    return {}


def snapshot(root, path):
    """Skip links, junctions, nested mount points and non-regular objects."""
    if root.resolve() != root:
        return None
    device = root.stat().st_dev
    current = root
    for part in path.relative_to(root).parts:
        current /= part
        st = current.lstat()
        if linked(st) or st.st_dev != device:
            return None
    if stat.S_ISREG(st.st_mode):
        return Snapshot(st.st_size, st.st_nlink, (st.st_dev, st.st_ino, st.st_mtime_ns, st.st_ctime_ns))


def entries(group, root, protected):
    for name, sha in sorted(pins(group).items()):
        path = root / name
        require(path.is_relative_to(root) and ".." not in path.parts and path != root,
                "Invalid relative path in download manifest")
        if any(path.is_relative_to(p) for p in protected):
            continue
        try:
            before = snapshot(root, path)
        except (FileNotFoundError, NotADirectoryError):
            continue
        if before:
            yield path, sha, before


def size_text(size):
    for unit in ("bytes", "KB", "MB", "GB", "TB"):
        if size < 1000 or unit == "TB":
            return f"{size:.2f} {unit}" if unit != "bytes" else f"{size} bytes"
        size /= 1000


def show_downloads(folder):
    if not folder.is_dir() or linked(folder.lstat()):
        return
    largest = []
    count = total = 0
    with os.scandir(folder) as entries:
        for entry in entries:
            st = entry.stat(follow_symlinks=False)
            if stat.S_ISREG(st.st_mode) and not linked(st):
                count += 1
                total += st.st_size
                heapq.heappush(largest, (st.st_size, entry.name))
                if len(largest) > 5:
                    heapq.heappop(largest)
    print(f"Downloads kept in {folder}: {count} file{'s' if count != 1 else ''}, {total:,} bytes")
    for size, name in sorted(largest, reverse=True):
        print(f"{size_text(size):>12}  {name}")


def inventory(roots, excluded, args):
    """Use metadata only. Count shared files by their logical sizes, never as reclaimable space."""
    known = set()
    total = shared = protected = 0
    for group, root in roots.items():
        size = kept = count = 0
        for path, _, row in entries(group, root, excluded):
            known.add(path)
            count += 1
            size += row.size
            if row.links != 1:
                kept += row.size
            if args.verbose:
                print(f"{row.size:>15,} bytes  {path}" + (" (shared)" if row.links != 1 else ""))
        if count:
            print(f"{group:10} {count:4} files  {size_text(size):>12}" +
                  (f"  ({size_text(kept)} shared)" if kept else ""))
        total += size
        shared += kept
    if args.group == "all":
        for root in sorted(set(roots.values())):
            for path in root.iterdir():
                if path in known or path.name == LOCK:
                    continue
                st = path.lstat()
                if stat.S_ISREG(st.st_mode) and not linked(st):
                    protected += st.st_size
                    if args.verbose:
                        print(f"{st.st_size:>15,} bytes  {path} (protected)")
    print(f"Logical size: {size_text(total + protected)} ({total + protected:,} bytes)")
    print(f"Kept: {size_text(shared)} shared and {size_text(protected)} other top-level files")
    print(f"Cleanup candidates: {size_text(total - shared)} (hashes unchecked)")


def cache(args):
    profile = {key: Path(getattr(args, key.replace("-", "_"))) for key in DEFAULTS}
    groups = GROUPS[:-1] if args.group == "all" else [args.group]
    protected = [profile[k].resolve() for k in ("work-dir", "toolchain", "download-dir", "output-dir")]
    roots = {}
    for group in groups:
        key = "packages" if group == "packages" else "cache"
        root = (getattr(args, key) or profile[key]).absolute()
        if not os.path.lexists(root):
            continue
        require(not linked(root.lstat()) and root.is_dir(), f"Expected a cache directory at {root}")
        root = root.resolve()
        require(root.parent != root and not any(root.is_relative_to(p) for p in protected),
                f"Refusing cleanup inside a protected folder: {root}")
        roots[group] = root
    if args.operation == "list":
        inventory(roots, protected, args)
        return show_downloads(profile["download-dir"])
    total = count = shared = 0
    with locked(roots.values()) if args.apply else nullcontext():
        for group, root in roots.items():
            for path, sha, before in entries(group, root, protected):
                if before.links != 1:
                    shared += before.size
                    continue
                if sources.digest(path) != sha or snapshot(root, path) != before:
                    print(f"Keeping changed or unrecognized file: {path}")
                    continue
                if args.apply:
                    path.unlink()
                print(f"{group:9} {before.size:>15,} bytes  {path}")
                total += before.size
                count += 1
    label = "Removed" if args.apply else "Dry run"
    print(f"{label}: {count} file{'s' if count != 1 else ''}, {total:,} bytes")
    if shared:
        print(f"Kept {size_text(shared)} of shared files.")
    if not args.apply:
        print("No changes. Repeat with --apply to remove the verified downloads.")
