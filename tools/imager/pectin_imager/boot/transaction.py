"""Change one BOOT selector or text file per transaction. Never write raw sectors."""
import json
import os
from pathlib import Path
import re
import shutil
import stat
import sys
import tempfile

from engine.core import boot_package as package, payload
from engine.core.boot_package import BUILD, CMDLINE, CONFIG, KERNEL, LIMIT, STUB, hashes, require, sha
from kernel.image import BootArguments, DEVICE_TREES
from kernel.signatures import signature_table

PROJECT = Path(__file__).resolve().parents[4]
TEXT = (CONFIG, CMDLINE)
BACKUP = "Pectin-Recovery-1"
SELECTOR = re.compile(r"(?im)^([ \t]*kernel[ \t]*=[ \t]*)(kernel_2712\.img|pk[0-9a-f]{16}\.img)(?=[ \t]*(?:#.*)?\r?$)")


def read(root, name, limit=65536):
    path = root / name
    st = path.lstat()
    require(stat.S_ISREG(st.st_mode) and not path.is_symlink() and 0 < st.st_size <= limit,
            "Unexpected BOOT file " + name)
    with path.open("rb") as f:
        data = f.read(limit + 1)
    require(len(data) == st.st_size, "BOOT changed while reading " + name)
    return data


def config(files, part):
    text, cmd = (files[n].decode("utf8") for n in TEXT)
    require(all(0 < len(files[n]) <= 65536 and b"\0" not in files[n] for n in TEXT),
            "Invalid BOOT text")
    lines = [line.partition("#")[0].strip().lower() for line in text.splitlines()]
    matches = SELECTOR.findall(text)
    require(len(matches) == 1 and len([s for s in lines if re.match(r"kernel\s*=", s)]) == 1
            and not any(re.match(r"(?:include\b|(?:os_prefix|cmdline|armstub|kernel_old)\s*=)", s)
                        for s in lines), "Keep one Pectin kernel and the standard BOOT paths")
    require([s for s in lines if re.match(r"kernel_address\s*=", s)] == ["kernel_address=0x80000"],
            "Keep kernel_address=0x80000")
    roots = [s for s in cmd.split() if s.lower().startswith(("root=", "rd="))]
    require(len(cmd.splitlines()) == 1 and len(files[CMDLINE]) <= 1024 and len(roots) == 1
            and roots[0].startswith("root=PARTUUID=") and roots[0].split("=")[2].lower() == part
            and roots[0].count("=") == 2, "Keep one command line with the original root PARTUUID")
    BootArguments.check_integrity_options(files[CMDLINE])
    init = [s for s in lines if s.startswith("initramfs")]
    require(init in ([], ["initramfs nvram.bin 0x08000000"]), "Unexpected NVRAM configuration")
    return matches[0][1], bool(init)


def validate_kernel(kernel, metal):
    files = {**metal, payload.KERNEL: kernel}
    files["SHA256SUMS"] = payload.checksums(files)
    return payload.check_pair(files, notices_sha256=sha(metal[payload.NOTICES]), project=PROJECT)


def firmware_files(root, *, repair=False):
    directory = root / "overlays"
    if os.path.lexists(directory):
        attrs = getattr(directory.lstat(), "st_file_attributes", 0)
        require(not directory.is_symlink() and not (attrs & stat.FILE_ATTRIBUTE_REPARSE_POINT),
                "Unexpected overlays link")
    files = {}
    for name in sorted({STUB, *DEVICE_TREES} | package.AUDIO):
        if name in package.AUDIO or repair:
            if not os.path.lexists(root / name):
                continue
        files[name] = read(root, name, package.FW_LIMIT)
    return files


def firmware(root):
    files = firmware_files(root)
    require(files[STUB][240:244] == bytes.fromhex("0b57fe5a") and
            all(files[n][:4] == b"\xd0\x0d\xfe\xed" for n in files if n != STUB), "Invalid firmware or device tree")
    return hashes(files)


def sync(root):
    if sys.platform == "win32":
        import _winapi as win
        handle = win.CreateFile(str(root).rstrip("\\"), win.GENERIC_WRITE, 3, 0, win.OPEN_EXISTING, 0, 0)
        try:
            import ctypes
            from ctypes import wintypes
            flush = ctypes.WinDLL("kernel32", use_last_error=True).FlushFileBuffers
            flush.argtypes = [wintypes.HANDLE]
            flush.restype = wintypes.BOOL
            if not flush(handle):
                raise ctypes.WinError(ctypes.get_last_error())
        finally:
            win.CloseHandle(handle)
    else:
        fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


def write(root, name, data, previous, refresh):
    refresh()
    # Keep incomplete files out of the boot path, even when interrupted mid-write.
    with tempfile.NamedTemporaryFile(dir=root, prefix="pkt-", suffix=".tmp", delete=False) as f:
        staged = Path(f.name)
        require(f.write(data) == len(data), "Short BOOT write")
        f.flush()
        os.fsync(f.fileno())
    require(read(root, staged.name, LIMIT) == data, "Staged BOOT read-back failed")
    refresh()
    dest = root / name
    if previous is None:
        require(not os.path.lexists(dest), "File appeared on BOOT during update")
    else:
        require(read(root, name, LIMIT) == previous, "BOOT changed after review")
    os.replace(staged, dest)
    sync(root)
    require(read(root, name, LIMIT) == data, "BOOT read-back failed")


def recovery(blob, part, metal, fw):
    meta, saved = package.unpack(blob, [*TEXT, KERNEL])
    require(meta.get("format") == BACKUP and meta.get("root") == part and meta.get("files") == hashes(saved)
            and meta.get("metal") == hashes(metal) and meta.get("firmware") == fw
            and meta.get("change") in TEXT and re.fullmatch("[a-f0-9]{64}", meta.get("after", "")),
            "Backup belongs to a different installation")
    config(saved, part)
    validate_kernel(saved[KERNEL], metal)
    return meta, saved


def listing(root):
    """Only metadata from the FAT root and its overlays directory crosses the pipe."""
    rows = []
    budget = 240000
    for prefix in ("", "overlays/"):
        directory = root / prefix
        if prefix and (directory.is_symlink() or not directory.is_dir()):
            continue
        with os.scandir(directory) as entries:
            for entry in entries:
                name = prefix + entry.name
                try:
                    st = entry.stat(follow_symlinks=False)
                except (PermissionError, FileNotFoundError):
                    continue
                if not (stat.S_ISREG(st.st_mode) or stat.S_ISDIR(st.st_mode)):
                    continue
                row = dict(name=name, size=st.st_size if stat.S_ISREG(st.st_mode) else -1)
                budget -= len(json.dumps(row)) + 2
                if budget < 0 or len(rows) >= 1024:
                    return sorted(rows, key=lambda r: r["name"].casefold()), True
                rows.append(row)
    return sorted(rows, key=lambda r: r["name"].casefold()), False


def run(root, part, metal, operation, blob, approval, refresh, save, identity):
    if operation == "restore" and package.paired_backup(blob):
        from . import paired
        return paired.recover(root, part, metal, blob, identity, approval, refresh)
    fw = firmware(root)
    saved = None
    if operation == "restore":
        meta, saved = recovery(blob, part, metal, fw)
    texts = {}
    for name in TEXT:
        try:
            texts[name] = read(root, name)
        except FileNotFoundError:
            if not saved or name != meta["change"]:
                raise
    before = None
    if saved:
        name = meta["change"]
        for other in TEXT:
            if other != name:
                require(texts[other] == saved[other], "Other BOOT settings changed since this backup")
        before = texts.get(name)
        require(before is None or sha(before) == meta["after"] or before == saved[name],
                "This backup would overwrite a later change")
        active, nvram = config(saved, part)
        kernel = saved[KERNEL]
    else:
        active, nvram = config(texts, part)
        kernel = read(root, active, LIMIT)
        validate_kernel(kernel, metal)
    if nvram:
        read(root, "nvram.bin", 2 << 20)
    report = dict(root=part, kernel=sha(kernel), metal=sha(metal[payload.DRIVER]),
                  config=texts.get(CONFIG, b"").decode(), cmdline=texts.get(CMDLINE, b"").decode())

    def snapshot():
        state = [identity, part, hashes(metal), fw, hashes(texts), sha(kernel)]
        return sha(json.dumps(state, sort_keys=True).encode())

    if operation == "inspect":
        files, truncated = listing(root)
        return dict(report, snapshot=snapshot(), files=files, truncated=truncated,
                    message="Verified BOOT and PectinMetal")

    # Saving in an external editor authorises one text change from this exact inspection.
    # The helper launch digest already binds the request to the new bytes and filename.
    editing = operation in ("edit:" + CONFIG, "edit:" + CMDLINE)
    if editing:
        require(approval == snapshot(), "BOOT changed. Refresh and reopen the file before editing.")
        operation = operation.removeprefix("edit:")

    target = None
    selected = None
    if saved:
        target, desired = active, saved[name]
    elif operation in TEXT:
        name = operation
        require(config({**texts, name: blob}, part) == (active, nvram), "Keep the active kernel and NVRAM")
        desired = blob
    elif operation == "package":
        meta, new, driver, target_fw = package.read_full(blob)
        changed = meta["metal"] != hashes(metal)
        if changed:
            require(driver, "Metal differs. Use Build new to include the signed driver.")
            require(meta["metal"] == hashes({**metal, payload.DRIVER: driver}),
                    "The signed Metal resources changed. This update cannot replace them.")
        require(meta["nvram"] == nvram, "Incompatible NVRAM layout")
        expected = dict(fw)
        expected[STUB] = package.firmware_hash(read(root, STUB, 2 << 20), meta["tf_a_time"])
        if target_fw and expected != meta["firmware"]:
            from . import paired
            original = firmware_files(root)
            package.validate_firmware(original)
            require(hashes(original) == fw, "Firmware changed during review")
            require(original.keys() <= target_fw.keys(), "Update would remove installed overlays")
            for path in package.AUDIO & original.keys():
                require(original[path] == target_fw[path], "Refusing to replace an existing audio overlay " + path)
            return paired.stage(root, part, active, texts, fw, kernel, new, metal, driver,
                                identity, approval, refresh, save, report, firmware=(original, target_fw))
        for component in sorted(set(fw) | set(meta["firmware"])):
            if expected.get(component) != meta["firmware"].get(component):
                raise ValueError(f"{component} differs. Installed {fw.get(component)}, "
                                 f"required {meta['firmware'].get(component)}")
        if changed:
            from . import paired
            return paired.stage(root, part, active, texts, fw, kernel, new, metal, driver,
                                identity, approval, refresh, save, report)
        validate_kernel(new, metal)
        require(signature_table(kernel) == signature_table(new), "The kernel signature records changed")
        if kernel == new:
            return dict(report, message="Already installed")
        target = "pk" + sha(new)[:16] + ".img"
        name = CONFIG
        desired = SELECTOR.sub(lambda m: m[1] + target, report["config"]).encode()
        require(config({**texts, name: desired}, part) == (target, nvram), "Invalid kernel selector")
    else:
        raise ValueError("Unknown BOOT action")
    if not saved:
        before = texts[name]
    missing = target and not os.path.lexists(root / target)
    if target:
        selected = kernel if saved else new
        require(missing or read(root, target, LIMIT) == selected, "Another kernel occupies the target slot")
        report["target"] = sha(selected)
    if desired == before and not missing:
        return dict(report, snapshot=snapshot(), bytes=len(desired), message="No changes")
    needed = (len(selected) if missing else 0) + len(desired) + (2 << 20)
    require(shutil.disk_usage(root).free >= needed, "Insufficient free space on BOOT")
    token = sha(json.dumps([identity, part, hashes(metal), fw, hashes(texts), sha(kernel), operation, sha(blob)],
                           sort_keys=True).encode())[:16]
    if not approval:
        return dict(report, token=token, message="Ready to restore" if saved else "Compatible")
    if not editing:
        require(approval == token, "Drive, settings or update changed. Check again.")
    refresh()
    sync(root)
    if not saved:
        original = {**texts, KERNEL: kernel}
        info = dict(format=BACKUP, build=BUILD, root=part, files=hashes(original), metal=hashes(metal),
                    firmware=fw, change=name, after=sha(desired))
        archive = package.pack(info, original)
        recovery(archive, part, metal, fw)
        save(archive)
    if missing:
        write(root, target, selected, None, refresh)
    if before != desired:
        def guard():
            refresh()
            for key, value in texts.items():
                require(read(root, key) == value, "Settings changed during update")
            if not saved:
                require(read(root, active, LIMIT) == kernel, "Active kernel changed")
            if target:
                require(read(root, target, LIMIT) == selected, "Staged kernel changed")
        try:
            write(root, name, desired, before, guard)
        except Exception as exc:
            # Only undo our own switch. Never guess when media disappeared or changed.
            if before and not saved:
                try:
                    refresh()
                    if read(root, name) == desired:
                        write(root, name, before, desired, refresh)
                except Exception as rollback:
                    raise OSError("Reconnect this drive and restore the saved backup. " + str(rollback)) from exc
            raise
    if editing:
        texts[name] = desired
        report[name.removesuffix(".txt")] = desired.decode("utf8")
        report.update(snapshot=snapshot(), bytes=len(desired))
    return dict(report, message="Restored and verified" if saved else "Updated and verified")
