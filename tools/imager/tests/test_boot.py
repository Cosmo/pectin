"""Exercise BOOT decisions and interrupted writes on disposable ordinary files."""
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import uuid4

from engine.core import boot_package as pkg
from pectin_imager import account, settings, source
from pectin_imager.boot import client
from recipes.tools.imager_prepare import layout


class BootTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with patch.object(sys, "path", [str(source.ROOT / "recipes"), str(source.REPOSITORY), *sys.path]):
            from pectin_imager.boot import media, paired, transaction
        cls.paired = paired
        cls.media = media
        cls.tx = transaction

    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.root = self.folder / "BOOT"
        self.root.mkdir()
        self.enterContext(patch.object(settings, "HOME", self.folder / "host"))
        self.part = str(uuid4())
        self.metal = {self.tx.payload.DRIVER: b"metal"}
        self.config = b"[all]\r\nkernel=kernel_2712.img\r\nkernel_address=0x80000\r\n"
        self.cmd = ("quiet root=PARTUUID=" + self.part + "\n").encode()
        self.old = b"old kernel"
        self.new = b"new kernel"
        self.stub = b"\0" * 240 + bytes.fromhex("0b57fe5a") + b"Built : 10:11:12, Jan  1 2027\0"
        (self.root / pkg.STUB).write_bytes(self.stub)
        (self.root / pkg.CONFIG).write_bytes(self.config)
        (self.root / pkg.CMDLINE).write_bytes(self.cmd)
        (self.root / pkg.KERNEL).write_bytes(self.old)
        self.enterContext(patch.object(self.tx, "DEVICE_TREES", ()))
        self.enterContext(patch.object(self.tx, "validate_kernel"))
        self.enterContext(patch.object(self.tx, "signature_table", return_value=b"same"))
        if sys.platform == "win32":
            # FlushFileBuffers on the volume itself is reserved for a real elevated write.
            self.enterContext(patch.object(self.tx, "sync"))
        self.meta = dict(build=pkg.BUILD, format="Pectin-BOOT-1", nvram=False,
                         kernel=pkg.sha(self.new), metal=pkg.hashes(self.metal),
                         firmware={pkg.STUB: pkg.sha(self.stub.replace(b"10:11", b"20:12"))},
                         tf_a_time="20:12:12, Jan  1 2027")
        self.backups = []

    def archive(self):
        return pkg.pack(self.meta, {pkg.KERNEL: self.new})

    def save(self, data):
        path = client.save(data)
        self.backups.append(client.load(path, True))

    def action(self, op="package", data=None, token="", identity="device"):
        return self.tx.run(self.root, self.part, self.metal, op, self.archive() if data is None else data,
                           token, lambda: None, self.save, identity)

    def apply(self, op, data):
        token = self.action(op, data)["token"]
        self.action(op, data, token)

    def pair_archive(self):
        self.enterContext(patch.object(self.paired, "validate"))
        self.metal.update({name: b"unchanged" for name in self.tx.payload.FILES
                           if name not in (self.tx.payload.KERNEL, self.tx.payload.DRIVER)})
        self.next_driver = b"signed replacement"
        self.meta.update(format="Pectin-BOOT-2",
                         metal=pkg.hashes({**self.metal, self.tx.payload.DRIVER: self.next_driver}))
        return pkg.pack(self.meta, {pkg.KERNEL: self.new, pkg.METAL: self.next_driver})

    def firmware_archive(self):
        self.pair_archive()
        self.enterContext(patch.object(self.tx, "DEVICE_TREES", tuple(pkg.BASE - {pkg.STUB})))
        self.before = {n: b"\xd0\x0d\xfe\xed" + n.encode() for n in pkg.BASE}
        self.before[pkg.STUB] = self.stub
        (self.root / "overlays").mkdir()
        for n, data in self.before.items():
            (self.root / n).write_bytes(data)
        self.after = {n: b"\xd0\x0d\xfe\xed" + n.encode() + b"2" for n in pkg.MANAGED}
        self.after[pkg.STUB] = self.stub + b"new"
        self.meta.update(format=pkg.V3, firmware=pkg.hashes(self.after), tf_a_time=pkg.timestamp(self.stub))
        self.members = {pkg.KERNEL: self.new, pkg.METAL: self.next_driver,
                        **{"boot/" + k: v for k, v in self.after.items()}}
        return pkg.pack(self.meta, self.members)

    def test_v3_verify_and_repair_both_directions(self):
        blob = self.firmware_archive()
        custom = self.root / "overlays/custom.dtbo"
        custom.write_bytes(b"private")
        review = self.action(data=blob)
        self.assertEqual(review["firmwareCount"], 13)
        self.action(data=blob, token=review["token"])
        self.assertEqual(self.tx.firmware_files(self.root), self.before)
        backup, = self.backups
        self.assertEqual(self.action("restore", backup)["message"], "No changes")
        added = self.root / sorted(pkg.AUDIO)[0]
        added.write_bytes(b"custom")
        with self.assertRaisesRegex(ValueError, "Unknown firmware"):
            self.action("restore", backup)
        added.write_bytes(self.after[sorted(pkg.AUDIO)[0]])
        (self.root / pkg.STUB).unlink()
        self.apply("restore", backup)
        self.assertEqual(self.tx.firmware_files(self.root), self.before)
        self.metal[self.tx.payload.DRIVER] = self.next_driver
        self.apply("restore", backup)
        self.assertEqual(self.tx.firmware_files(self.root), self.after)
        self.assertEqual((self.root / pkg.KERNEL).read_bytes(), self.new)
        self.assertEqual(self.action(data=blob)["message"], "Already installed")
        self.assertEqual(custom.read_bytes(), b"private")
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)
        self.assertEqual((self.root / pkg.CMDLINE).read_bytes(), self.cmd)

    def test_v3_preserve_existing_overlay_and_reject_concurrent_edits(self):
        blob = self.firmware_archive()
        name = sorted(pkg.AUDIO)[0]
        overlay = self.root / name
        overlay.write_bytes(self.after[name] + b"local")
        with self.assertRaisesRegex(ValueError, "existing audio overlay"):
            self.action(data=blob)
        overlay.write_bytes(self.after[name])
        self.apply("package", blob)
        backup, = self.backups
        (self.root / pkg.STUB).write_bytes(self.after[pkg.STUB])
        review = self.action("restore", backup)
        overlay.write_bytes(b"local")
        with self.assertRaisesRegex(ValueError, "Unknown firmware"):
            self.action("restore", backup, review["token"])
        self.assertEqual(overlay.read_bytes(), b"local")
        overlay.write_bytes(self.after[name])
        self.apply("restore", backup)
        self.assertEqual(overlay.read_bytes(), self.after[name])

    def test_v3_reject_damaged_or_extra_files(self):
        blob = self.firmware_archive()
        for key in ("boot/" + pkg.STUB, "boot/../config.txt", "boot/overlays/user.dtbo", "boot/nvram.bin"):
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.action(data=pkg.pack(self.meta, {**self.members, key: self.stub}))
        self.members.pop("boot/" + pkg.STUB)
        with self.assertRaises(ValueError):
            self.action(data=pkg.pack(self.meta, self.members))
        token = self.action(data=blob)["token"]
        (self.root / pkg.STUB).write_bytes(self.stub + b"changed")
        with self.assertRaisesRegex(ValueError, "changed"):
            self.action(data=blob, token=token)
        self.assertFalse(self.backups)

    def test_pair_stage_backup_and_repair(self):
        blob = self.pair_archive()
        review = self.action(data=blob)
        self.assertTrue(review["paired"])
        staged = self.root / review["folder"]
        self.assertFalse(staged.exists())
        self.assertFalse(self.backups)
        with self.assertRaisesRegex(ValueError, "changed"):
            self.action(data=blob, token=review["token"], identity="other")
        receipt = self.action(data=blob, token=review["token"])
        self.assertEqual(receipt["launch"], "bash /Volumes/BOOT/update.sh install")
        already = self.action(data=blob)
        self.assertTrue(already["alreadyStaged"])
        self.assertNotIn("token", already)
        self.assertEqual(receipt["launch"], already["launch"])
        launcher = (self.root / "update.sh").read_bytes()
        self.assertEqual(pkg.sha(launcher), receipt["launcher"])
        self.assertIn(pkg.sha((staged / "update.sh").read_bytes()).encode(), launcher)
        self.assertEqual((staged / "new/kernel.img").read_bytes(), self.new)
        self.assertEqual((staged / "old/kernel.img").read_bytes(), self.old)
        active = self.root / pkg.KERNEL
        self.assertEqual(active.read_bytes(), self.old)
        backup, = self.backups
        self.assertEqual(self.action("restore", backup)["message"], "No changes")
        active.write_bytes(self.new)
        self.apply("restore", backup)
        self.assertEqual(active.read_bytes(), self.old)
        self.metal[self.tx.payload.DRIVER] = self.next_driver
        for missing in (False, True):
            if missing:
                active.unlink()
            check = self.action("restore", backup)
            self.assertTrue(check["repair"])
            receipt = self.action("restore", backup, check["token"])
            self.assertEqual(receipt["launch"], "bash /Volumes/BOOT/update.sh restore")
            self.assertEqual(active.read_bytes(), self.new)
        self.assertFalse(self.action("restore", backup)["repair"])
        active.write_bytes(b"unknown")
        with self.assertRaisesRegex(ValueError, "later kernel"):
            self.action("restore", backup)
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)
        self.assertEqual((self.root / pkg.CMDLINE).read_bytes(), self.cmd)

    def test_add_launcher_to_an_existing_verified_pair(self):
        blob = self.pair_archive()
        self.apply("package", blob)
        entry = self.root / "update.sh"
        initial = entry.read_bytes()
        entry.unlink()
        original = {p: p.stat().st_mtime_ns for p in self.root.rglob("*") if p.is_file()}
        result = self.action(data=blob)
        self.assertTrue(result["launcherOnly"])
        self.assertFalse(entry.exists())
        receipt = self.action(data=blob, token=result["token"])
        self.assertEqual(entry.read_bytes(), initial)
        self.assertEqual(receipt["launcher"], pkg.sha(initial))
        self.assertEqual(len(self.backups), 1)
        self.assertEqual({p: p.stat().st_mtime_ns for p in original}, original)
        self.assertEqual(set(self.root.rglob("*.tmp")), set())

    def test_preserve_foreign_launcher_and_bind_review_to_managed_one(self):
        blob = self.pair_archive()
        entry = self.root / "update.sh"
        old = self.paired.launcher("Pectin-" + "a" * 16, "1" * 64)
        for unknown in (b"user script", old + b"changed"):
            entry.write_bytes(unknown)
            with self.assertRaisesRegex(ValueError, "Rename it"):
                self.action(data=blob)
            self.assertEqual(entry.read_bytes(), unknown)
            self.assertFalse(self.backups)
        entry.write_bytes(old)
        token = self.action(data=blob)["token"]
        entry.unlink()
        with self.assertRaisesRegex(ValueError, "changed"):
            self.action(data=blob, token=token)
        entry.write_bytes(old)
        self.action(data=blob, token=token)
        self.assertNotEqual(entry.read_bytes(), old)
        self.assertTrue(self.action(data=blob)["alreadyStaged"])

    def test_pair_fails_closed(self):
        blob = self.pair_archive()
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.action(data=pkg.pack(self.meta, {pkg.KERNEL: self.new, pkg.METAL: b"corrupt"}))
        check = self.action(data=blob)
        with patch.object(self, "save", side_effect=OSError("full")), self.assertRaises(OSError):
            self.action(data=blob, token=check["token"])
        self.assertFalse((self.root / check["folder"]).exists())
        with patch.object(self.paired.os, "rename", side_effect=OSError("lost drive")), self.assertRaises(OSError):
            self.action(data=blob, token=check["token"])
        self.assertFalse((self.root / check["folder"]).exists())
        self.assertEqual((self.root / pkg.KERNEL).read_bytes(), self.old)
        self.action(data=blob, token=check["token"])
        (self.root / check["folder"] / "update.sh").write_bytes(b"other")
        with self.assertRaisesRegex(ValueError, "Unexpected staged file"):
            self.action(data=blob)
        self.metal[self.tx.payload.NOTICES] = b"other"
        with self.assertRaisesRegex(ValueError, "resources changed"):
            self.action(data=blob)

    def test_round_trip_and_read_only_review(self):
        before = set(self.root.iterdir())
        token = self.action()["token"]
        self.assertEqual(set(self.root.iterdir()), before)
        self.assertFalse(self.backups)
        with self.assertRaisesRegex(ValueError, "changed"):
            self.action(token=token, identity="other")
        self.action(token=token)
        self.assertEqual((self.root / pkg.KERNEL).read_bytes(), self.old)
        self.assertEqual((self.root / pkg.CMDLINE).read_bytes(), self.cmd)
        self.assertIn(b"kernel=pk", (self.root / pkg.CONFIG).read_bytes())
        self.assertEqual(self.action()["message"], "Already installed")
        self.apply("restore", self.backups[0])
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)
        self.assertEqual(len(self.backups), 1)

    def test_editor_snapshot_guards_both_files_and_identity(self):
        report = self.action("inspect")
        self.assertIn(dict(name="config.txt", size=len(self.config)), report["files"])
        initial = report["snapshot"]
        desired = self.config + b"# one\r\n"
        for token in ("", "bad"):
            with self.assertRaisesRegex(ValueError, "BOOT changed"):
                self.action("edit:config.txt", desired, token)
        with self.assertRaisesRegex(ValueError, "BOOT changed"):
            self.action("edit:config.txt", desired, initial, identity="other")
        with self.assertRaisesRegex(ValueError, "root PARTUUID"):
            self.action("edit:cmdline.txt", b"quiet root=PARTUUID=other", initial)
        with self.assertRaisesRegex(ValueError, "Unknown BOOT"):
            self.action("edit:kernel_2712.img", desired, initial)
        self.assertEqual(self.backups, [])
        updated = self.action("edit:config.txt", desired, initial)
        self.assertEqual(updated["snapshot"], self.action("inspect")["snapshot"])
        self.assertEqual(updated["config"].encode(), desired)
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), desired)
        with self.assertRaisesRegex(ValueError, "BOOT changed"):
            self.action("edit:cmdline.txt", b"-v " + self.cmd, initial)
        self.action("edit:cmdline.txt", b"-v " + self.cmd, updated["snapshot"])
        self.assertEqual(len(self.backups), 2)
        self.apply("restore", self.backups[1])
        self.apply("restore", self.backups[0])
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)
        self.assertEqual((self.root / pkg.CMDLINE).read_bytes(), self.cmd)

    def test_windows_unmount_uses_verified_letter_and_checks_removal(self):
        from pectin_imager import drives
        from pectin_imager.flash import windows
        root = "\\\\?\\Volume{" + str(uuid4()) + "}\\"
        disk = drives.Drive("3", "SSD", 64000000000, "identity", ("Z:\\", root))
        unmounted = drives.Drive("3", "SSD", disk.capacity, disk.identity, (root,))
        with patch.dict(os.environ, {"SystemRoot": "C:\\Windows"}), \
             patch.object(windows, "volume_name", return_value=root) as resolve, \
             patch.object(self.media.targets, "current", return_value=unmounted), \
             patch.object(self.media.subprocess, "run") as run:
            self.assertEqual(self.media.mount_windows(disk, root, True), "")
            self.assertEqual(run.call_args.args[0][1:], ["Z:\\", "/D"])
            resolve.return_value = "unrelated"
            with self.assertRaisesRegex(ValueError, "letter changed"):
                self.media.mount_windows(disk, root, True)
            run.assert_called_once()

    def test_linux_inspection_waits_for_mount(self):
        from pectin_imager import drives
        disk = drives.Drive("sdb", "SD", 64000000000, "identity")
        with patch.object(sys, "platform", "linux"), patch.object(client, "perform") as run, \
             patch.object(client, "linux_boot", return_value=""):
            self.assertEqual(client.desktop_request(disk, "inspect", "", "")["point"], "")
            run.assert_not_called()

    def test_config_and_cmdline_guards(self):
        for name, data in [(pkg.CONFIG, self.config + b"kernel=other.img\n"),
                           (pkg.CONFIG, b"include unsafe.txt\n" + self.config),
                           (pkg.CMDLINE, self.cmd + b"root=x"), (pkg.CMDLINE, b"quiet\n"),
                           (pkg.CMDLINE, b"amfi_get_out_of_my_way=1 " + self.cmd)]:
            with self.subTest(data=data), self.assertRaises(ValueError):
                self.action(name, data)
        self.apply(pkg.CMDLINE, b"-v " + self.cmd)
        self.apply("restore", self.backups[-1])
        self.assertEqual((self.root / pkg.CMDLINE).read_bytes(), self.cmd)
        self.apply(pkg.CONFIG, self.config + b"dtparam=spi=on\n")
        self.apply("restore", self.backups[-1])
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)

    def test_stop_if_backup_fails(self):
        token = self.action()["token"]
        with patch.object(client, "save", side_effect=OSError("full")), self.assertRaisesRegex(OSError, "full"):
            self.action(token=token)
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)
        self.assertFalse(list(self.root.glob("pk*.img")))

    def test_lost_power_during_switch(self):
        replace = os.replace

        def crash(src, dest):
            if Path(dest).name == pkg.CONFIG:
                Path(dest).unlink()
                raise SystemExit("power loss")
            replace(src, dest)

        with patch.object(os, "replace", side_effect=crash), self.assertRaises(SystemExit):
            self.apply("package", self.archive())
        self.assertEqual((self.root / pkg.KERNEL).read_bytes(), self.old)
        self.apply("restore", self.backups[0])
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)

    def test_disconnect_while_staging(self):
        replace = os.replace

        def unplug(src, dest):
            if Path(dest).name.endswith(".img"):
                raise OSError("removed")
            replace(src, dest)

        with patch.object(os, "replace", side_effect=unplug), self.assertRaises(OSError):
            self.apply("package", self.archive())
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)
        self.assertEqual(len(self.backups), 1)

    def test_automatic_rollback_and_stale_backup(self):
        replace = os.replace
        switched = []

        def fail_once(src, dest):
            replace(src, dest)
            if Path(dest).name == pkg.CONFIG and not switched:
                switched.append(True)
                raise OSError("read-back failed")

        with patch.object(os, "replace", side_effect=fail_once), self.assertRaises(OSError):
            self.apply("package", self.archive())
        self.assertEqual((self.root / pkg.CONFIG).read_bytes(), self.config)
        (self.root / pkg.CONFIG).write_bytes(self.config + b"# user's later change\n")
        with self.assertRaisesRegex(ValueError, "later change"):
            self.action("restore", self.backups[0])
        self.part = str(uuid4())
        with self.assertRaisesRegex(ValueError, "different installation"):
            self.action("restore", self.backups[0])

    def test_reject_mismatch_before_backup(self):
        for key, value in [("build", "wrong"), ("format", "future"), ("kernel", "0" * 64),
                           ("metal", {"other": "1"*64}), ("nvram", True), ("tf_a_time", "invalid")]:
            with self.subTest(key=key), patch.dict(self.meta, {key: value}), self.assertRaises(ValueError):
                self.action()
        (self.root / pkg.STUB).write_bytes(self.stub + b"!")
        with self.assertRaisesRegex(ValueError, "armstub"):
            self.action()
        self.assertFalse(self.backups)

    def test_recovery_marker_survives_missing_receipt(self):
        from contextlib import nullcontext
        from pectin_imager import drives
        import json
        disk = drives.Drive("3", "test", 64000000000, "identity")
        snapshot = b"recovery data"
        event = dict(backup=pkg.sha(snapshot), root=self.part)

        class Pipe:
            def __init__(self, messages):
                self.messages = iter([b"ready", *messages])

            def send_bytes(self, data):
                pass

            def recv_bytes(self, size):
                return next(self.messages)

        def call(messages, approval):
            with patch.object(client.targets, "guard"), patch.object(client, "channel", return_value=nullcontext(Pipe(messages))), \
                 patch.object(client.volume_tools, "cached", return_value=True), patch.object(sys, "platform", "win32"):
                return client.perform(disk, "package" if approval else "inspect", b"demo", approval)

        with self.assertRaisesRegex(ValueError, "Backup"):
            call([json.dumps(event), snapshot, json.dumps(dict(error="disconnect", root=self.part))], "token")
        path = client.pending(self.part)
        self.assertTrue(path.is_file())
        result = json.dumps(dict(result=dict(root=self.part, message="OK")))
        self.assertIn("interrupted", call([result], "")["message"])
        receipt = call([json.dumps(event), snapshot, result], "token")
        self.assertFalse(path.exists())
        self.assertEqual(client.load(receipt["backup"], True), snapshot)

    def test_linux_mount_targets_only_partition_two(self):
        from pectin_imager import drives
        import json
        disk = drives.Drive("mmcblk1", "SD", 64000000000, "identity")
        partitions = [dict(parttype=t) for t in (layout.STORE, layout.EFI, layout.APFS, layout.ISC)]
        partitions[1].update(path="/dev/mmcblk1p2", fstype="vfat", label="BOOT", size=layout.BOOT)
        tree = dict(blockdevices=[dict(children=partitions)])
        with patch.object(sys, "platform", "linux"), patch.object(client.targets, "current"), \
             patch.object(drives, "read", side_effect=lambda *a: json.dumps(tree)), \
             patch.object(client.subprocess, "check_output", return_value="Mounted") as mount:
            client.linux_mount(disk, False)
            mount.assert_called_once_with(["/usr/bin/udisksctl", "mount", "-b", "/dev/mmcblk1p2"], text=True)
            partitions[1]["label"] = "OTHER"
            with self.assertRaises(ValueError):
                client.linux_mount(disk, False)
            mount.assert_called_once()

    def test_store_preserved_and_backup_gpt_checked(self):
        # Use a bounded stream. No writes to any physical device.
        size = layout.MIN_DRIVE
        front, back, _ = layout.partition_map(size, uuid4())

        class Sectors(io.BytesIO):
            def seek(self, offset, *args):
                if offset == size - len(back):
                    offset = 3 << 20
                return super().seek(offset, *args)

        f = Sectors()
        f.write(front)
        f.seek(layout.MIB)
        f.write(b"persistent")
        sector = bytearray(512)
        sector[11:13] = (512).to_bytes(2, "little")
        sector[32:36] = (layout.BOOT // 512).to_bytes(4, "little")
        sector[71:82] = b"BOOT       "
        sector[82:90] = b"FAT32   "
        sector[510:] = b"\x55\xaa"
        f.seek(2 << 20)
        f.write(sector)
        with self.assertRaisesRegex(ValueError, "Backup GPT"):
            self.media.geometry(f, size)
        f.seek(3 << 20)
        f.write(back)
        self.assertEqual(len(self.media.geometry(f, size)), 4)
        f.seek(layout.MIB)
        self.assertEqual(f.read(10), b"persistent")


class PersonalisationTests(unittest.TestCase):
    def test_prepare_account_uses_no_plaintext(self):
        import secrets
        secret = secrets.token_hex()
        result = account.prepare("piuser", secret, secret, True)
        self.assertEqual(set(result), {"account.plist", "ssh"})
        self.assertNotIn(secret, str(result))
        self.assertIsNone(account.prepare("", "", "", False))
        for name, confirm in [("root", secret), ("piuser", "different")]:
            with self.assertRaises(ValueError):
                account.prepare(name, secret, confirm, False)
        with self.assertRaises(ValueError):
            account.prepare("piuser", secret, secret, True, custom=True)
