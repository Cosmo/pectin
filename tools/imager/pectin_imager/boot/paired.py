"""Prepare a matched kernel + Metal update on FAT. Only macOS changes APFS Data."""
import json
import os
from pathlib import Path
import re
import shutil
import tempfile
from uuid import UUID

from engine.core import boot_package as pkg, payload
from engine.core.boot_package import BUILD, CONFIG, CMDLINE, KERNEL, LIMIT, METAL, TARGET, hashes, require, sha
from kernel.signatures import check_metal_transition, signature_table

FORMAT = "Pectin-Pair-Recovery-1"
FIRMWARE_FORMAT = "Pectin-BOOT-Recovery-3"
PREFIXES = ("old/boot/", "new/boot/")
ENTRY = "update.sh"
MEMBERS = [CONFIG, CMDLINE, KERNEL, METAL, TARGET]


def validate(old, new, metal, driver):
    from .transaction import validate_kernel
    before = validate_kernel(old, metal)
    after = validate_kernel(new, {**metal, payload.DRIVER: driver})
    check_metal_transition(signature_table(old), signature_table(new),
                           [bytes.fromhex(s) for s in before.values()],
                           [bytes.fromhex(s) for s in after.values()])


def firmware_members(firmware):
    return {prefix + n: data for prefix, files in zip(PREFIXES, firmware) for n, data in files.items()}


def kit(part, active, texts, fw, old, new, metal, driver, firmware=()):
    """The installer is from the trusted local checkout, never from a supplied ZIP."""
    require(str(UUID(part)) == part and re.fullmatch(r"kernel_2712\.img|pk[0-9a-f]{16}\.img", active),
            "Unsupported active kernel path")
    files = {CONFIG: texts[CONFIG], CMDLINE: texts[CMDLINE]}
    for side, image, executable in (("old", old, metal[payload.DRIVER]), ("new", new, driver)):
        files[side + "/kernel.img"] = image
        for name in payload.FILES:
            if name != payload.KERNEL:
                dest = side + "/" + name.removeprefix("Library/GPUBundles/")
                files[dest] = executable if name == payload.DRIVER else metal[name]
    template = Path(__file__).with_name("install-pair.sh").read_bytes().replace(b"\r\n", b"\n")
    files.update(firmware_members(firmware))
    manifest = hashes(files)
    if not firmware:
        manifest.update({"boot/" + k: v for k, v in fw.items()})
    folder = "Pectin-" + sha(json.dumps([part, active, manifest, sha(template)], sort_keys=True).encode())[:16]
    # All names come from the local fixed profile. Never inject archive paths into shell code.
    require(all(re.fullmatch(r"[A-Za-z0-9._/-]+", k) and re.fullmatch("[a-f0-9]{64}", v)
                for k, v in manifest.items()), "Invalid installer manifest")
    entries = "".join(f"{v}  {k}\n" for k, v in sorted(manifest.items()))
    script = template.decode().replace("@PART@", part).replace("@KERNEL@", active).replace(
        "@FOLDER@", folder).replace("@CHECKSUMS@", entries.rstrip())
    files["update.sh"] = script.rstrip().encode() + b"\n"
    return folder, files


def verify_folder(path, files):
    from .transaction import read
    require(path.is_dir() and not path.is_symlink(), "Invalid BOOT staging directory")
    actual = set()
    for directory, dirs, names in os.walk(path, followlinks=False):
        for name in dirs:
            require(not (Path(directory) / name).is_symlink(), "Unexpected staged link")
        for name in names:
            relative = (Path(directory) / name).relative_to(path).as_posix()
            require(relative in files and read(path, relative, LIMIT) == files[relative],
                    "Unexpected staged file. Keep the previous folder for recovery.")
            actual.add(relative)
    require(actual == files.keys(), "Incomplete staged pair")


def launcher(folder, digest):
    require(re.fullmatch(r"Pectin-[0-9a-f]{16}", folder) and re.fullmatch("[0-9a-f]{64}", digest),
            "Invalid BOOT launcher target")
    template = Path(__file__).with_name("launch-pair.sh").read_text(encoding="utf8")
    return template.replace("@FOLDER@", folder).replace("@SHA256@", digest).encode()


def current_launcher(root):
    from .transaction import read
    if not os.path.lexists(root / ENTRY):
        return None
    current = read(root, ENTRY)
    target = re.search(rb"\nfolder='(Pectin-[0-9a-f]{16})'\nexpected='([a-f0-9]{64})'\n", current)
    require(target and current == launcher(*(value.decode() for value in target.groups())),
            "BOOT/update.sh is not a recognised Pectin launcher. Rename it before staging.")
    return current


def publish(root, folder, files, guard, previous, entry):
    from .transaction import read, sync, write
    final = root / folder
    guard()
    if not os.path.lexists(final):
        # A partial copy never acquires the name displayed to the user.
        with tempfile.TemporaryDirectory(dir=root, prefix="pkt-pair-") as temporary:
            path = Path(temporary)
            for name, data in files.items():
                dest = path / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                with dest.open("xb") as f:
                    require(f.write(data) == len(data), "Short BOOT write")
                    f.flush()
                    os.fsync(f.fileno())
            sync(root)
            verify_folder(path, files)
            guard()
            require(not os.path.lexists(final), "Staging folder changed during copy")
            os.rename(path, final)
            sync(root)
    guard()
    verify_folder(final, files)
    # Switch the public entry point only after verifying the entire referenced pair.
    if previous != entry:
        write(root, ENTRY, entry, previous, guard)
    guard()
    require(read(root, ENTRY) == entry, "BOOT launcher changed during staging")


def free_space(root, folder, files, kernel_size):
    path = root / folder
    needed = 2 * kernel_size + (16 << 20)  # On the Pi both old and new kernels are copied before the switch.
    needed += sum(len(v) for n, v in files.items() if n.startswith(PREFIXES))
    if os.path.lexists(path):
        verify_folder(path, files)
    else:
        needed += sum(map(len, files.values()))
    require(shutil.disk_usage(root).free >= needed, "Insufficient space for both pairs and a temporary kernel on BOOT")


def plan(report, folder, files, token, mode, *, staged=False, repair=False):
    label = "Repair BOOT" if repair else "Stage kernel and Metal"
    if report.get("firmwareCount") and mode == "install":
        label = "Stage kernel, Metal and firmware"
    if mode == "restore" and not repair:
        label = "Prepare rollback"
    digest = sha(files["update.sh"])
    fields = dict(folder=folder, script=digest, launcher=sha(launcher(folder, digest)),
                  launch=f"bash /Volumes/BOOT/{ENTRY} {mode}", paired=True)
    if not staged:
        return dict(report, **fields, token=token, message=label + ". Finish on the Pi.")
    message = "BOOT repaired. Finish rollback on the Pi." if repair else "Staged and verified. Finish on the Pi."
    return dict(report, **fields, message=message)


def stage(root, part, active, texts, fw, old, new, metal, driver, identity, approval, refresh, save, report, firmware=()):
    from .transaction import firmware_files, read
    validate(old, new, metal, driver)
    folder, files = kit(part, active, texts, fw, old, new, metal, driver, firmware)
    if firmware:
        report["firmwareCount"] = len(firmware[1])
    free_space(root, folder, files, max(len(old), len(new)))
    report.update(target=sha(new), targetMetal=sha(driver))
    previous = current_launcher(root)
    entry = launcher(folder, sha(files[ENTRY]))
    present = (root / folder).is_dir()
    state = ["stage", identity, part, folder, present, sha(previous or b""), sha(entry)]
    token = sha(json.dumps(state).encode())[:16]
    if not approval:
        result = plan(report, folder, files, token, "install")
        if present and previous == entry:
            result.pop("token")
            result.update(alreadyStaged=True, message="Already staged. The original pair is still installed.")
        elif present:
            result.update(launcherOnly=True, message="Enable the verified update with BOOT/update.sh.")
        return result
    require(approval == token, "Drive or pair changed. Check again.")

    def guard():
        refresh()
        require(hashes(firmware_files(root)) == fw, "Firmware changed during staging")
        require(not present or (root / folder).is_dir(), "Recheck the staged folder")
        require(read(root, active, LIMIT) == old and all(read(root, n) == v for n, v in texts.items()),
                "Active BOOT files changed during staging")

    guard()
    if not present:
        saved = {**texts, KERNEL: old, METAL: metal[payload.DRIVER], TARGET: new}
        saved.update(firmware_members(firmware))
        info = dict(format=FIRMWARE_FORMAT if firmware else FORMAT, build=BUILD, root=part, firmware=fw, metal=hashes(metal),
                    files=hashes(saved), targetMetal=sha(driver))
        archive = pkg.pack(info, saved)
        require(len(archive) <= pkg.ARCHIVE_LIMIT, "Pair backup exceeds the recovery transfer limit")
        require(unpack_backup(archive) == (info, saved), "Invalid pair backup")
        save(archive)
    publish(root, folder, files, guard, previous, entry)
    return plan(report, folder, files, token, "install", staged=True)


def unpack_backup(blob):
    meta, saved = pkg.unpack(blob, MEMBERS, firmware_prefixes=PREFIXES)
    require(meta.get("files") == hashes(saved), "Recovery checksum mismatch")
    if meta.get("format") == FIRMWARE_FORMAT:
        before, after = backup_firmware(saved)
        for files in (before, after):
            pkg.validate_firmware(files)
        require(before.keys() <= after.keys() and after.keys() in (pkg.BASE, pkg.MANAGED)
                and hashes(before) == meta.get("firmware"), "Invalid firmware recovery set")
    else:
        require(meta.get("format") == FORMAT and set(saved) == set(MEMBERS), "Unknown pair backup")
    return meta, saved


def backup_firmware(saved):
    return tuple({k[len(p):]: v for k, v in saved.items() if k.startswith(p)} for p in PREFIXES)


def recover(root, part, metal, blob, identity, approval, refresh):
    """Re-pair a torn BOOT switch with the driver actually present, never raw-write APFS."""
    from .transaction import config, firmware_files, read, sync, validate_kernel, write
    meta, saved = unpack_backup(blob)
    require(meta.get("root") == part, "Pair backup does not match this drive")
    firmware = backup_firmware(saved) if meta["format"] == FIRMWARE_FORMAT else ()
    live = firmware_files(root, repair=bool(firmware))
    fw = hashes(live)
    if firmware:
        before, after = firmware
        require(live.keys() <= after.keys() and all(v in (before.get(n), after[n]) for n, v in live.items()),
                "Unknown firmware on BOOT. Refusing to overwrite it.")
    else:
        require(meta.get("firmware") == fw, "Pair backup does not match this drive")
    texts = {n: read(root, n) for n in (CONFIG, CMDLINE)}
    require(all(texts[n] == saved[n] for n in texts), "BOOT settings changed since this backup")
    active, _ = config(texts, part)
    old, new = saved[KERNEL], saved[TARGET]
    original = {**metal, payload.DRIVER: saved[METAL]}
    require(hashes(original) == meta["metal"], "Metal resources changed since this backup")
    validate_kernel(old, original)
    current_driver = metal[payload.DRIVER]
    upgraded = current_driver != saved[METAL]
    if upgraded:
        require(sha(current_driver) == meta["targetMetal"], "Unknown installed Metal driver")
        validate(old, new, original, current_driver)
    current = read(root, active, LIMIT) if os.path.lexists(root / active) else None
    require(current in (None, old, new), "Refusing to overwrite a later kernel")
    expected = new if upgraded else old
    desired = firmware[int(upgraded)] if firmware else live
    repair = current != expected or live != desired
    report = dict(root=part, kernel=sha(current) if current else "missing", metal=sha(current_driver),
                  target=sha(expected), repair=repair)
    if firmware:
        report["firmwareCount"] = len(desired)
    state = ["repair", identity, part, sha(blob), report, fw]
    if upgraded:
        folder, files = kit(part, active, texts, fw, old, new, original, current_driver, firmware)
        free_space(root, folder, files, max(len(old), len(new)))
        previous = current_launcher(root)
        entry = launcher(folder, sha(files[ENTRY]))
        state.extend([sha(previous or b""), sha(entry)])
    elif not repair:
        return dict(report, message="No changes")
    token = sha(json.dumps(state, sort_keys=True).encode())[:16]
    if not approval:
        if upgraded:
            return plan(report, folder, files, token, "restore", repair=repair)
        return dict(report, token=token, message="Restore BOOT to match the original Metal driver")
    require(approval == token, "Recovery inputs changed. Check again.")

    def guard():
        refresh()
        require(all(read(root, n) == v for n, v in texts.items()), "BOOT settings changed during recovery")
        require(firmware_files(root, repair=True) == live, "Firmware changed during recovery")

    if upgraded:
        publish(root, folder, files, guard, previous, entry)
    # Each replacement is independently resumable from the same verified archive.
    # Rollback removes only a known target overlay absent in the original snapshot.
    for name in sorted(live.keys() | desired.keys()):
        if name not in desired:
            guard()
            (root / name).unlink()
            sync(root)
            del live[name]
        elif live.get(name) != desired[name]:
            write(root, name, desired[name], live.get(name), guard)
            live[name] = desired[name]
    if current != expected:
        write(root, active, expected, current, guard)
    guard()
    require(read(root, active, LIMIT) == expected, "Kernel changed during recovery")
    if upgraded:
        return plan(report, folder, files, token, "restore", staged=True, repair=repair)
    return dict(report, message="Previous kernel and Metal verified")
