"""Pectin's install.sh profile using file-backed APFS.

The container adoption and extent relocation follow Cam396's linux_build.py
(v0.3.6). All paths and preferences here follow Pectin's install.sh.
"""
from bisect import bisect_right
import hashlib
import os
import plistlib
from uuid import UUID, uuid4

from tools.prepare import layout
from tools.installer.core import payload
from tools.installer.core.components import require
from tools.installer.filesystem import account, file_io, manager
from tools.installer.filesystem.volume_inputs import VOLUMES
from tools.installer.filesystem.profile import DRIVER, OVERRIDES, SETUP_DONE, SSHD, SYMLINK, SYSTEM, TYPES

TEMPLATE = "System/Library/Templates/Data"
MANAGER_DESKTOP = "Library/User Template/Non_localized/Desktop/Pectin Manager.app"
MANAGER_TARGET = "/Applications/PectinManager.app"
SAFARI = "Cryptexes/App/System/Applications/Safari.app/Contents/MacOS/Safari"
DYLD = "Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e"
SETTINGS = {
    "Library/Preferences/com.apple.loginwindow.plist": {"SHOWFULLNAME": True},
    "Library/Preferences/com.apple.WindowServer.plist": {"CAEnableIOSurfaceCompression": False},
    OVERRIDES: {"com.apple.fairplayd": True},
}
ISC = {"iSCPreboot": 0x10, "xART": 0x100, "Hardware": 0x140}
CRYPTEX = {"cryptex.raw": ("FizzB26B131.arm64eSystemCryptex", "OS"), "app.raw": ("AppCryptex", "App")}


def files_to_install(runtime):
    files = {DRIVER: runtime[payload.DRIVER]}
    for name in (payload.INFO, payload.NOTICES, payload.RESOURCES):
        files[name] = runtime[name]
    types = payload.PROJECT / "platform/PectinTypes.bundle/Contents"
    for path in [types / "Info.plist", *sorted((types / "Resources").glob("*.icns"))]:
        content = path.read_bytes()
        if path.suffix == ".plist":
            content = content.replace(b"\r\n", b"\n")
        files[TYPES + path.relative_to(types.parent.parent).as_posix()] = content
    return files


def add_link(fs, path, target):
    # Match the inline link attribute and NUL termination in Apple's Data template.
    link = fs.File(fs.IFLNK | 0o755)
    link.xattrs[SYMLINK] = (6, target.encode() + b"\0")
    path.add(link)


def populate(fs, system, files, private=None):
    data = fs.TreePath(fs.load(system, system.lookup(TEMPLATE)))
    require(not (data / SETUP_DONE).exists(), "Expected first-boot Setup Assistant")
    for name, content in files.items():
        dest = data / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.add(fs.File(fs.IFREG | (0o755 if name in (DRIVER, manager.EXECUTABLE) else 0o644), content))
    (data / payload.DRIVER).parent.mkdir(parents=True, exist_ok=True)
    add_link(fs, data / payload.DRIVER, "/" + DRIVER)
    if manager.EXECUTABLE in files:
        # Seed new homes before Imager or Setup Assistant copies the user template.
        add_link(fs, data / MANAGER_DESKTOP, MANAGER_TARGET)
    if private and "account.plist" in private:
        account.install(data, private)
    write_settings(data, private)
    return data.file()


def write_settings(data, private=None):
    for name, values in SETTINGS.items():
        dest = data / name
        prefs = plistlib.loads(dest.read_bytes()) if dest.exists() else {}
        require(isinstance(prefs, dict), f"Expected a dictionary in {name}")
        prefs.update(values)
        if name == OVERRIDES and private and private.get("ssh"):
            prefs[SSHD] = False
        dest.write_bytes(plistlib.dumps(prefs, fmt=plistlib.FMT_BINARY))
        dest.chown(0, 0)
        dest.chmod(0o644)


def check_settings(fs, data, private=None):
    created = bool(private and "account.plist" in private)
    ssh = bool(private and private.get("ssh"))
    try:
        data.lookup(SETUP_DONE)
    except FileNotFoundError:
        require(not created, "Missing setup marker")
    else:
        require(created, "Expected first-boot Setup Assistant")
        account.verify(fs, data, private)
    for name, expected in SETTINGS.items():
        node = fs.load(data, data.lookup(name))
        require((node.uid, node.gid, node.mode) == (0, 0, fs.IFREG | 0o644), f"Incorrect permissions for {name}")
        prefs = plistlib.loads(node.contents())
        require(isinstance(prefs, dict) and all(prefs.get(k) is v for k, v in expected.items()), f"Incorrect {name}")
        if name == OVERRIDES:
            require((prefs.get(SSHD) is False) if ssh else SSHD not in prefs, "Remote Login mismatch")
    print("Verified account settings and Remote Login", flush=True)


def volumes(tool, image, size, expected, *, offset=0, installed=False):
    container = tool.read.Container(image, offset)
    require(container.sb["block_count"] * tool.read.BLOCK == size, "Incorrect APFS container size")
    actual = {v.name: v.sb["role"] for v in container.volumes}
    # A booted 26B131 installation can also have an Update volume.
    # Apple File System Reference, Volume Roles: APFS_VOL_ROLE_UPDATE = 3 << 6.
    if installed and "Update" in actual:
        expected = {**expected, "Update": 3 << 6}
    ids = {v.sb["uuid"] for v in container.volumes}
    require(len(container.volumes) == len(expected) == len(ids) and bytes(16) not in ids
            and actual == expected, f"Unexpected APFS volume identities: {actual}")
    print(f"APFS: {actual}", flush=True)
    return {v.name: v for v in container.volumes}


def check_space(tool, image, size, table, free=None, *, offset=0):
    """Use the checkpoint's allocation bitmaps to check every volume extent."""
    runs = tool.allocated(lambda off, count: file_io.pread(image.fileno(), count, offset + off), size)
    starts = [begin for begin, _ in runs]
    block = tool.read.BLOCK
    available = size - sum(b - a for a, b in runs)
    if free is not None:
        require(available == free * block, "Inconsistent APFS free space")
    checked = 0
    for name, volume in table.items():
        for first, count in volume.data_blocks():
            index = bisect_right(starts, first * block) - 1
            require(index >= 0 and count > 0 and (first + count) * block <= runs[index][1],
                    f"{name}: file extent outside allocated APFS space")
            checked += 1
    print(f"Checked {checked:,} extents against APFS allocation maps, {available:,} bytes free", flush=True)


def iboot(tool, path):
    with path.open("x+b", buffering=0) as image:
        file_io.allocate(image, layout.ISC_SIZE)
        writer = tool.write.ContainerWriter(image, 0, layout.ISC_SIZE // tool.read.BLOCK)
        for name, role in ISC.items():
            writer.volume(name, role)
        free = writer.finish()
        writer.read_back()
    with path.open("rb") as image:
        table = volumes(tool, image, layout.ISC_SIZE, ISC)
        check_space(tool, image, layout.ISC_SIZE, table, free)


def compressed_payload(fs, node):
    # Both 26B131 executables have decmpfs type 14 with data in the resource fork.
    expected = b"fpmc" + (14).to_bytes(4, "little") + node.plain_size.to_bytes(8, "little")
    require(node.mode & fs.IFMT == fs.IFREG and node.mode & 0o111 and node.bsd_flags & fs.UF_COMPRESSED
            and node.plain_size and node.xattrs.get(fs.COMPRESSION) == (fs.IN_RECORD, expected),
            "Unexpected cryptex executable metadata")
    flags, stream = node.xattrs[fs.FORK]
    require(flags == fs.IN_STREAM and stream.size, "Missing cryptex resource fork")
    return node.mode, node.bsd_flags, expected, stream.read()


def compare_tree(fs, source, installed, path):
    """Compare the relocated extents, including compressed data and sparse holes."""
    def stream(value):
        return (value.size, value.extents) if isinstance(value, fs.Stream) else value

    def attributes(node):
        attrs = {k: (flags, stream(v)) for k, (flags, v) in node.xattrs.items()}
        return node.mode, node.uid, node.gid, node.bsd_flags, node.plain_size, stream(node.data), attrs

    require(attributes(source) == attributes(installed), f"Different cryptex metadata or extents: {path}")
    if source.children is None:
        return 1
    require(source.children.keys() == installed.children.keys(), f"Different cryptex entries: {path}")
    return 1 + sum(compare_tree(fs, child, installed.children[name][0], path + "/" + name[:-1].decode())
                   for name, (child, _) in source.children.items())


def check_system(tool, image, size, files, group, system_id, cache, free=None, *, offset=0, private=None):
    table = volumes(tool, image, size, SYSTEM, offset=offset)
    check_space(tool, image, size, table, free, offset=offset)
    system, data, preboot = (table[k] for k in ("Macintosh HD", "Macintosh HD - Data", "Preboot"))
    if group is None:
        group = UUID(bytes=data.sb["uuid"])
    require(system.sb["uuid"] == system_id and system.sb["volume_group"] == group.bytes
            and data.sb["uuid"] == data.sb["volume_group"] == group.bytes, "System and Data are not paired")
    fs = tool.files

    def read(vol, path):
        return fs.load(vol, vol.lookup(path))

    version = read(system, "System/Library/CoreServices/SystemVersion.plist").contents()
    require(plistlib.loads(version)["ProductBuildVersion"] == payload.BUILD, "Unexpected System build")
    for path, content in files.items():
        file = read(data, path)
        mode = 0o755 if path in (DRIVER, manager.EXECUTABLE) else 0o644
        require((file.uid, file.gid, file.mode) == (0, 0, fs.IFREG | mode) and file.contents() == content,
                f"Data read-back failed for {path}")
    check_settings(fs, data, private)
    if manager.EXECUTABLE in files:
        shortcuts = [(MANAGER_DESKTOP, 0, 0)]
        if private and "account.plist" in private:
            _, user, _ = account.identity(private)
            shortcuts.append((f"Users/{user}/Desktop/Pectin Manager.app", 501, 20))
        for name, uid, gid in shortcuts:
            link = read(data, name)
            require((link.uid, link.gid, link.mode) == (uid, gid, fs.IFLNK | 0o755)
                    and link.xattrs.get(SYMLINK) == (6, MANAGER_TARGET.encode() + b"\0"),
                    f"Incorrect Pectin Manager shortcut at {name}")
        print("Verified Pectin Manager desktop shortcut", flush=True)
    for vol, name, target in (
        (data, payload.DRIVER, "/" + DRIVER),
        (data, "Applications/Safari.app", "../System/Cryptexes/App/System/Applications/Safari.app"),
        (system, "System/Cryptexes/App", "../../System/Volumes/Preboot/Cryptexes/App"),
    ):
        node = read(vol, name)
        require(node.mode & fs.IFMT == fs.IFLNK and node.xattrs[SYMLINK] == (6, target.encode() + b"\0"),
                f"Incorrect link: {name}")
    base = VOLUMES["OS"][1] // tool.read.BLOCK
    for name, path in (("cryptex.raw", DYLD), ("app.raw", SAFARI)):
        with (cache / name).open("rb") as original:
            source, = tool.read.Container(original).volumes
            directory = "Cryptexes/" + CRYPTEX[name][1]
            before = fs.load(source, move=lambda n, start=base: n + start)
            after = fs.load(preboot, preboot.lookup(directory), move=lambda n: n)
            print(f"Verified {compare_tree(fs, before, after, directory):,} entries under {directory}", flush=True)
            base += original.seek(0, os.SEEK_END) // tool.read.BLOCK
            expected = compressed_payload(fs, read(source, path.split("/", 2)[2]))
            require(compressed_payload(fs, read(preboot, path)) == expected,
                    f"Cryptex read-back failed for {path}")
    print(f"Verified {payload.BUILD}, volume group {group}, Data files, links and Preboot", flush=True)


def copy_images(cache, image):
    """Keep Apple images separate from the mutable container. Verify the copies at their final offsets."""
    locations = {}
    zeros = bytes(4 << 20)
    for name, length, expected in VOLUMES.values():
        start = image.tell()
        locations[name] = start
        with (cache / name).open("rb") as source:
            for block in iter(lambda: source.read(4 << 20), b""):
                if block == zeros:
                    image.seek(len(block), os.SEEK_CUR)
                else:
                    require(image.write(block) == len(block), "Short APFS write")
                file_io.release_pages(source, source.tell() - len(block), len(block))
        require(image.tell() == start + length, f"Incorrect length for {name}")
        image.seek(start)
        h = hashlib.sha256()
        for offset in range(0, length, 4 << 20):
            count = min(4 << 20, length - offset)
            h.update(image.read(count))
            file_io.release_pages(image, start + offset, count)
        require(h.hexdigest() == expected, f"APFS copy verification failed for {name}")
        print(f"Verified {name} at {start:,}", flush=True)
    return locations


def compose(tool, image, size, positions, files, private=None):
    fs, read, write = tool.files, tool.read, tool.write
    group = uuid4()
    behind = image.tell() // read.BLOCK
    source = read.Container(image)
    system, = source.volumes
    require(system.name == "Macintosh HD" and system.sb["role"] == write.SYSTEM
            and not system.sealed and not system.sb["num_snapshots"], "Unexpected System volume")
    data = populate(fs, system, files, private)
    boot = fs.TreePath(fs.File(fs.IFDIR | 0o755))
    (boot / "Cryptexes").mkdir()
    for name, (identity, folder) in CRYPTEX.items():
        offset = positions[name]
        original, = read.Container(image, offset).volumes
        require(original.name == identity and original.sealed, f"Unexpected {identity} image")
        relocated = fs.load(original, move=lambda b, base=offset // read.BLOCK: base + b)
        (boot / "Cryptexes" / folder).add(relocated)
    writer = write.ContainerWriter(image, 0, size // read.BLOCK, behind,
                                   source.sb["next_xid"], source.sb["next_oid"])
    writer.adopt(system, group)
    writer.volume("Macintosh HD - Data", write.DATA, data, volume_id=group, group=group)
    writer.volume("Preboot", write.PREBOOT, boot.file())
    writer.volume("VM", write.VM)
    free = writer.finish()
    os.fsync(image.fileno())
    print(f"Read back {writer.read_back():,} new APFS blocks, {free * read.BLOCK:,} bytes free", flush=True)
    return group, system.sb["uuid"], free


def system(tool, cache, path, size, runtime, private=None, *, applications=None):
    files = files_to_install(runtime)
    if applications:
        files.update(applications)
    with path.open("x+b", buffering=0) as image:
        file_io.allocate(image, size)
        positions = copy_images(cache, image)
        group, identity, free = compose(tool, image, size, positions, files, private)
    with path.open("rb") as image:
        check_system(tool, image, size, files, group, identity, cache, free, private=private)
        if applications:
            print("Verified Pectin Manager on APFS Data, including executable permissions", flush=True)
