"""Exercise the real QML controls with a temporary workspace and synthetic jobs."""
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

from pectin_imager import drives, service, settings
from pectin_imager.flash import media, ranges, win_helper, posix_helper
from test_flash import DISK, SIZE, fixture
from test_revisions import LINK, REVIEWED

try:
    from PySide6.QtCore import QObject, Qt
    from PySide6.QtTest import QTest
except ImportError:
    QObject = None


@unittest.skipUnless(QObject, "Install requirements-gui.txt to run Qt tests")
class DesktopTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if sys.platform == "linux" and not (os.getenv("DISPLAY") or os.getenv("WAYLAND_DISPLAY")):
            os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
        os.environ.setdefault("QT_QUICK_BACKEND", "software")
        from pectin_imager import desktop
        cls.desktop = desktop
        cls.app = desktop.QApplication.instance() or desktop.QApplication([])
        desktop.QQuickStyle.setStyle("Basic")

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        home = Path(temp.name).resolve()
        self.enterContext(patch.multiple(settings, HOME=home, CONFIG=home / "settings.json"))
        self.enterContext(patch.object(drives, "scan", return_value=[drives.Drive("1", "Card", 63887638528)]))
        self.backend = self.desktop.Backend()
        self.engine = self.desktop.load(self.backend)
        self.window = self.engine.rootObjects()[0]
        self.window.setPosition(-2400, -2400)
        self.window.resize(870, 640)
        QTest.qWait(50)
        self.click("startImage")

    def tearDown(self):
        self.window.close()
        self.engine.deleteLater()
        self.app.processEvents()

    def find(self, name):
        control = self.window.findChild(QObject, name)
        # Repeater delegates are in the visual tree, outside QObject ownership.
        if control is None:
            stack = [self.window.contentItem()]
            while stack:
                item = stack.pop()
                if item.objectName() == name:
                    return item
                stack.extend(item.childItems())
        self.assertIsNotNone(control, name)
        return control

    def click(self, name):
        button = self.find(name)
        point = button.mapToScene(button.boundingRect().center()).toPoint()
        self.assertTrue(self.window.geometry().size().width() > point.x() > 0)
        QTest.mouseClick(self.window, Qt.LeftButton, Qt.NoModifier, point)
        QTest.qWait(30)

    def wait(self, condition):
        start = time.monotonic()
        while not condition() and time.monotonic() - start < 4:
            self.app.processEvents()
            time.sleep(0.01)
        self.assertTrue(condition())

    def open_output(self):
        if self.window.property("page") == "home":
            self.click("startImage")
        self.click("board0")
        self.click("os0")

    def test_boot_flow_requires_review_and_explicit_apply(self):
        from pectin_imager.boot import client
        self.click("back")
        self.assertEqual(self.window.property("page"), "home")
        disk = drives.Drive("3", "External", 64000000000, "sample")
        output = settings.paths()["output-dir"]
        output.mkdir()
        (output / "demo.boot.zip").touch()
        inspection = dict(point="/media/BOOT", snapshot="initial")
        with patch.object(drives, "scan", return_value=[disk]), patch.object(client, "load", return_value=b"demo"), \
             patch.object(client, "linux_boot", return_value="/media/BOOT"), \
             patch.object(client, "perform", side_effect=[inspection, {"token": "approval"}, {"message": "Verified"}]) as run:
            self.click("startUpdate")
            self.wait(lambda: self.find("bootNext").isEnabled())
            self.assertEqual(self.window.property("page"), "drive")
            self.assertEqual(run.call_count, 1)
            self.assertEqual(run.call_args.args[0], disk)
            run.reset_mock()
            self.click("bootNext")
            self.wait(lambda: self.find("bootNext").property("text") == "APPLY")
            run.assert_called_once_with(disk, "package", b"demo", "")
            self.click("bootNext")
            self.wait(lambda: self.find("bootNext").property("text") == "DONE")
            run.assert_called_with(disk, "package", b"demo", "approval")
            self.click("bootNext")
            self.assertEqual(self.window.property("page"), "home")

    def test_paired_update_is_staged_not_installed(self):
        from pectin_imager.boot import client
        self.click("back")
        self.window.resize(680, 480)
        disk = drives.Drive("3", "External", 64000000000, "sample")
        output = settings.paths()["output-dir"]
        output.mkdir()
        (output / "pair.boot.zip").touch()
        command = "bash /Volumes/BOOT/update.sh install"
        replies = [dict(point="/media/BOOT", snapshot="initial"), dict(token="review", paired=True),
                   dict(paired=True, launch=command, script="abcd" * 16, message="Staged and verified. Finish on the Pi.")]
        with patch.object(drives, "scan", return_value=[disk]), patch.object(client, "load", return_value=b"pair"), \
             patch.object(client, "linux_boot", return_value="/media/BOOT"), \
             patch.object(client, "perform", side_effect=replies) as run:
            self.click("startUpdate")
            self.wait(lambda: self.find("bootNext").isEnabled())
            self.click("bootNext")
            self.wait(lambda: self.find("bootNext").property("text") == "STAGE")
            self.assertFalse(self.find("copyPair").isVisible())
            self.click("bootNext")
            self.wait(lambda: self.find("copyPair").isVisible())
            self.assertEqual(self.find("pairCommand").property("text"), command)
            self.assertEqual(self.find("pairCode").property("text"), "ABCD ABCD ABCD ABCD ABCD ABCD")
            run.assert_called_with(disk, "package", b"pair", "review")

    def open_editor_drive(self):
        from pectin_imager.boot import client, editor
        self.click("back")
        self.window.resize(680, 480)
        disk = drives.Drive("3", "External", 64000000000, "sample")
        self.enterContext(patch.object(drives, "scan", return_value=[disk]))
        report = dict(point="/media/BOOT", snapshot="initial", config="abc", cmdline="xyz",
                      files=[dict(name="config.txt", size=3), dict(name="cmdline.txt", size=3)])
        self.request = self.enterContext(patch.object(client, "desktop_request", return_value=report))
        self.launch = self.enterContext(patch.object(editor, "launch", return_value=None))
        self.write = self.enterContext(patch.object(client, "perform"))
        self.click("startUpdate")
        self.wait(lambda: self.find("editConfig").isEnabled())
        self.request.assert_called_once_with(disk, "inspect", "", "")
        self.assertEqual(self.find("bootMount").property("text"), "UNMOUNT")
        self.disk = disk

    def test_boot_listing_and_mount_state(self):
        self.open_editor_drive()
        self.click("bootFiles")
        self.assertEqual(self.find("bootListing").property("count"), 2)
        self.click("closeContents")
        self.request.return_value = dict(point="")
        self.click("bootMount")
        self.wait(lambda: self.find("bootMount").property("text") == "MOUNT")
        self.request.assert_called_with(self.disk, "unmount", "", "")
        self.assertFalse(self.find("bootPoint").property("text").endswith("/media/BOOT"))
        self.request.return_value = dict(point="/media/BOOT")
        self.click("bootMount")
        self.wait(lambda: self.find("bootMount").property("text") == "UNMOUNT")
        self.request.assert_called_with(self.disk, "mount", "", "")
        self.write.assert_not_called()

    def test_external_editor_no_save_means_no_write(self):
        self.open_editor_drive()
        self.click("editCmdline")
        path, = self.launch.call_args.args
        self.assertEqual(path.name, "cmdline.txt")
        self.assertEqual(path.read_bytes(), b"xyz")
        self.assertFalse(self.find("bootMount").isEnabled())
        self.assertFalse(self.find("bootNext").isVisible())
        self.assertFalse(self.find("editConfig").isEnabled())
        self.click("endEdit")
        self.assertFalse(path.exists())
        self.write.assert_not_called()

    def test_external_editor_repeated_and_atomic_saves(self):
        self.open_editor_drive()
        self.write.side_effect = [
            dict(snapshot="second", bytes=4, config="abcd", backup="one", message="ok"),
            dict(snapshot="third", bytes=5, config="abcde", backup="two", message="ok")]
        self.click("editConfig")
        path, = self.launch.call_args.args
        self.assertEqual(path.name, "config.txt")
        self.assertEqual(path.read_text(), "abc")
        tmp = path.with_suffix(".tmp")
        tmp.write_bytes(b"abcd")
        os.replace(tmp, path)
        self.wait(lambda: self.backend.editor.view.get("backup") == "one")
        self.write.assert_called_once_with(self.disk, "edit:config.txt", b"abcd", "initial")
        path.write_bytes(b"abcde")
        self.wait(lambda: self.backend.editor.view.get("backup") == "two")
        self.write.assert_called_with(self.disk, "edit:config.txt", b"abcde", "second")
        self.click("endEdit")
        self.assertFalse(path.exists())
        self.assertEqual(self.write.call_count, 2)
        self.click("editConfig")
        path, = self.launch.call_args.args
        self.assertEqual(path.read_bytes(), b"abcde")
        self.click("endEdit")
        self.assertEqual(self.write.call_count, 2)

    def test_editor_write_failure_does_not_retry_without_consent(self):
        self.open_editor_drive()
        self.write.side_effect = [OSError("Disconnected"),
                                  dict(snapshot="second", bytes=4, config="abcd", backup="copy", message="ok")]
        self.click("editConfig")
        path, = self.launch.call_args.args
        path.write_bytes(b"\xef\xbb\xbfabcd")
        self.wait(lambda: self.find("retryEdit").isVisible())
        self.backend.editor._poll()
        self.backend.editor._poll()
        self.write.assert_called_once_with(self.disk, "edit:config.txt", b"abcd", "initial")
        self.assertFalse(self.backend.editor.finish(False))
        self.click("retryEdit")
        self.wait(lambda: self.backend.editor.view.get("backup") == "copy")
        self.assertEqual(self.write.call_count, 2)
        self.click("endEdit")
        self.assertFalse(path.exists())

    def test_editor_launch_is_not_elevated(self):
        from pectin_imager.boot import editor
        path = settings.HOME / "config.txt"
        if sys.platform == "win32":
            import ctypes
            with patch.object(ctypes.windll.shell32, "IsUserAnAdmin", return_value=False) as elevated, \
                 patch.object(editor.subprocess, "Popen") as launch:
                editor.launch(path)
                self.assertEqual(launch.call_args.args[0], [
                    str(Path(os.environ["SystemRoot"]) / "System32/notepad.exe"), str(path)])
                elevated.return_value = True
                with self.assertRaises(ValueError):
                    editor.launch(path)
                launch.assert_called_once()
        elif sys.platform == "linux":
            with patch.object(os, "geteuid", return_value=1000), \
                 patch.object(editor.QDesktopServices, "openUrl", return_value=True) as launch:
                editor.launch(path)
                self.assertEqual(launch.call_args.args[0].toLocalFile(), str(path))

    def test_external_editor_refuses_replaced_drive(self):
        self.open_editor_drive()
        self.click("editConfig")
        path, = self.launch.call_args.args
        with patch.object(drives, "scan", return_value=[drives.Drive("3", "External", 64000000000, "other")]):
            path.write_bytes(b"changed")
            self.assertFalse(self.backend.editor.finish(False))
            self.wait(lambda: self.find("retryEdit").isVisible())
            self.assertIn("Reconnect", self.find("bootStatus").property("text"))
            self.assertEqual(self.find("endEdit").property("text"), "DISCARD")
            self.click("endEdit")
        self.write.assert_not_called()
        self.assertFalse(path.exists())

    def test_build_from_drive_skips_the_image_catalogue(self):
        self.click("back")
        self.click("startUpdate")
        self.wait(lambda: not self.backend.running)
        self.click("buildBoot")
        self.assertEqual(self.window.property("action"), "build-boot")
        self.assertEqual(self.window.property("step"), 2)
        self.assertTrue(self.find("destination").property("text").endswith(".boot.zip"))
        self.click("next")
        self.assertEqual(self.backend.task, service.plan("build-boot"))
        self.assertEqual(self.window.property("step"), 4)
        self.assertFalse(self.find("skipCustomisation").isVisible())

    def test_latest_manager_is_visible_and_optional(self):
        self.open_output()
        self.click("next")
        self.click("skipCustomisation")
        self.assertEqual(self.backend.task["manager"], "latest")
        self.assertIn("Latest from GitHub", self.find("reviewManager").property("text"))
        self.click("back")
        self.click("back")
        self.click("toggleLatestManager")
        self.click("next")
        self.click("skipCustomisation")
        self.assertNotIn("manager", self.backend.task)

    def test_optional_manager_appears_in_image_review_and_can_be_removed(self):
        from engine.filesystem import manager
        self.window.resize(720, 500)
        self.open_output()
        path = str(settings.HOME / "PectinManager-dev4-arm64.zip")
        expected = dict(path=path, sha256="a" * 64)
        with patch.object(self.desktop.QFileDialog, "getOpenFileName", return_value=(path, "")), \
                patch.object(manager, "read", return_value=(expected, {})) as load:
            self.click("chooseManager")
            self.click("next")
            self.click("skipCustomisation")
            load.assert_called_with(path)
            self.assertEqual(self.backend.task["manager"], expected)
            self.assertEqual(self.find("reviewManager").property("text"), Path(path).name)
            self.click("back")
            self.click("back")
            self.click("chooseManager")
            self.click("next")
            self.click("skipCustomisation")
            self.assertNotIn("manager", self.backend.task)

    def test_review_ssh_and_password_without_logging_it(self):
        import secrets
        secret = secrets.token_hex(12)
        self.open_output()
        self.click("next")
        self.find("accountName").setProperty("text", "piuser")
        for field in ("accountPassword", "accountRepeat"):
            self.find(field).setProperty("text", secret)
        self.click("next")
        self.assertFalse(self.find("enableSSH").property("checked"))
        self.click("enableSSH")
        self.click("next")
        self.assertEqual(self.window.property("step"), 4)
        self.assertTrue(self.backend.task["private"]["ssh"])
        self.assertIn("piuser", self.find("reviewUser").property("text"))
        self.assertIn("SSH", self.find("reviewUser").property("text"))
        self.assertNotIn(secret, repr(self.backend.task))
        self.assertNotIn(secret, repr(self.window.property("plan")))
        self.click("back")
        self.assertIsNone(self.backend.task)
        self.assertTrue(self.find("enableSSH").property("checked"))
        self.click("userStep")
        self.assertEqual(self.find("accountName").property("text"), "piuser")
        self.click("step0")
        self.click("back")
        self.assertEqual(self.find("accountPassword").property("text"), "")

    def test_skip_clears_account_ssh_and_key_even_after_review(self):
        self.window.resize(680, 480)
        self.open_output()
        self.click("next")
        for name, value in (("accountName", "piuser"), ("accountPassword", "example"),
                            ("accountRepeat", "example")):
            self.find(name).setProperty("text", value)
        self.click("remoteStep")
        self.click("enableSSH")
        with patch.object(self.desktop.QFileDialog, "getOpenFileName", return_value=("missing.pub", "")):
            self.click("browseKey")
        self.assertEqual(self.find("sshKey").property("text"), "missing.pub")
        self.click("next")
        self.assertEqual(self.window.property("step"), 3)
        self.assertIn("public key", self.find("issue").property("text"))
        self.click("enableSSH")
        self.assertFalse(self.find("sshKey").property("text"))
        self.click("next")
        self.assertIn("private", self.backend.task)
        self.click("remoteStep")
        self.click("enableSSH")
        self.click("skipCustomisation")
        self.assertEqual(self.window.property("step"), 4)
        self.assertEqual(self.backend.task, service.plan("build-image", manager="latest"))
        self.click("back")
        for name in ("accountName", "accountPassword", "accountRepeat", "sshKey"):
            self.assertEqual(self.find(name).property("text"), "")
        self.assertFalse(self.find("enableSSH").property("checked"))
        self.assertTrue(self.find("accountName").isVisible())

    def test_customisation_guards_and_setup_assistant_with_ssh(self):
        self.open_output()
        self.click("next")
        for invalid in ("root", "guest", "User", "two-words", "a"*32):
            self.find("accountName").setProperty("text", invalid)
            self.assertFalse(self.find("next").isEnabled())
            self.assertFalse(self.find("remoteStep").isEnabled())
        self.find("accountName").setProperty("text", "test_user1")
        self.find("accountPassword").setProperty("text", "one")
        self.find("accountRepeat").setProperty("text", "two")
        self.assertFalse(self.find("next").isEnabled())
        self.assertIn("do not match", self.find("userHint").property("text"))
        self.click("skipCustomisation")
        self.assertNotIn("private", self.backend.task)
        self.click("back")
        self.click("next")
        self.click("enableSSH")
        self.assertFalse(self.find("sshKey").isVisible())
        QTest.keyClick(self.window, Qt.Key_Escape)
        self.assertTrue(self.find("accountName").isVisible())
        self.click("next")
        self.click("next")
        self.assertEqual(self.backend.task["private"], {"ssh": True})

    def test_app_options_keep_the_form_until_the_build_type_changes(self):
        self.open_output()
        self.click("next")
        self.find("accountName").setProperty("text", "piuser")
        self.find("accountPassword").setProperty("text", "example")
        self.click("settingsButton")
        self.click("saveOptions")
        self.assertTrue(self.find("accountName").isVisible())
        self.assertEqual(self.find("accountName").property("text"), "piuser")
        self.click("settingsButton")
        self.find("choices").forceActiveFocus()
        QTest.keyClick(self.window, Qt.Key_Down)
        self.click("saveOptions")
        self.assertEqual(self.window.property("action"), "build-update")
        self.assertTrue(self.find("destination").isVisible())
        self.assertFalse(self.find("accountPassword").property("text"))
        self.assertFalse(self.find("step3").isVisible())
        self.click("next")
        self.assertEqual(self.find("next").property("text"), "BUILD")
        self.assertNotIn("private", self.backend.task)
        self.click("back")
        self.assertTrue(self.find("destination").isVisible())

    def test_default_source_is_the_local_checkout(self):
        from pectin_imager import source
        self.click("settingsButton")
        self.assertEqual(self.find("sourceChoice").property("text"), "Local checkout")
        self.assertEqual(self.backend.info()["repository"], str(source.REPOSITORY))
        self.assertNotIn("commit", self.backend.info())

    def test_device_and_os_catalogue(self):
        for prefix in ("board", "os"):
            self.assertTrue(self.find(prefix + "0").isEnabled())
            for index in (1, 2):
                self.assertFalse(self.find(prefix + str(index)).isEnabled())
            self.click(prefix + "0")
        self.assertEqual(self.window.property("step"), 2)

    def test_choose_name_without_a_drive(self):
        with patch.object(drives, "scan", side_effect=AssertionError):
            self.open_output()
            field = self.find("destination")
            self.assertEqual(field.property("text"), "Pectin-26B131.img.xz")
            self.click("next")
            self.assertEqual(self.backend.task, service.plan("build-image", manager="latest"))

    def test_image_validation_and_review(self):
        self.open_output()
        field = self.find("destination")
        field.setProperty("text", "../outside")
        self.click("next")
        self.assertEqual(self.window.property("step"), 2)
        field.setProperty("text", "My Pi")
        self.click("next")
        self.assertEqual(self.window.property("step"), 3)
        self.assertEqual(Path(self.backend.task["output"]).name, "My Pi.img.xz")

    def test_build_shows_driver_error_and_keeps_full_log(self):
        self.open_output()
        self.click("next")
        self.click("skipCustomisation")
        self.assertEqual(self.window.property("step"), 4)
        diagnostic = "AssertionError: RX overflow: 0x9391c > 0x91830"
        command = "subprocess.CalledProcessError: Command " + "/kernel/interfaces/build.py " * 40 + "failed"
        with patch.object(service.source, "sandbox") as sandbox, patch.object(service.subprocess, "Popen") as popen:
            sandbox.return_value.__enter__.return_value = settings.HOME
            worker = popen.return_value.__enter__.return_value
            worker.stdout = [diagnostic + "\n", "Traceback (most recent call last):\n", command + "\n"]
            worker.wait.return_value = 1
            self.click("next")
            self.wait(lambda: self.window.property("step") == 5 and not self.backend.running)
            result = self.find("progress").property("result")
            self.assertIn(diagnostic, result)
            self.assertNotIn("CalledProcessError", result)
            self.assertIn(str(self.backend.last_log), result)
            self.assertIn(command, self.backend.last_log.read_text(encoding="utf8"))

    def test_keyboard_update_and_completion(self):
        self.click("settingsButton")
        self.find("choices").forceActiveFocus()
        QTest.keyClick(self.window, Qt.Key_Down)
        self.click("saveOptions")
        self.open_output()
        self.assertEqual(self.window.property("action"), "build-update")
        self.assertEqual(self.window.property("step"), 2)
        self.click("next")
        expected = service.plan("build-update")
        self.assertEqual(self.backend.task, expected)

        def build(plan, emit):
            emit("Verified Pectin 623e4d1")
            emit("Build a Pi update completed.")

        with patch.object(self.desktop.jobs, "run", side_effect=build) as run:
            self.click("next")
            self.wait(lambda: self.window.property("step") == 6)
            self.assertEqual(run.call_args.args[0], expected)
            self.assertFalse(self.backend.running)
            self.assertIn("completed", self.find("buildLog").property("text"))
        self.assertFalse(self.find("flashBuilt").property("visible"))
        self.click("next")
        self.assertEqual(self.window.property("step"), 0)

    def preview_source(self):
        self.click("settingsButton")
        self.click("changeSource")
        self.find("sourceLink").setProperty("text", LINK + "/pull/17")
        with patch.object(self.desktop.revisions, "resolve", return_value=REVIEWED):
            self.click("sourceAction")
            self.wait(lambda: not self.backend.resolving)
        self.assertEqual(self.find("sourceCommit").property("text"), REVIEWED.commit)
        self.assertFalse(self.find("sourceAction").property("enabled"))
        self.assertIsNone(self.backend.revision)

    def test_custom_source_is_exact_and_scoped_to_one_build(self):
        self.preview_source()
        self.click("sourceTrust")
        self.click("sourceAction")
        self.assertEqual(self.backend.revision, REVIEWED)
        self.open_output()
        self.click("next")
        self.assertFalse(self.find("skipCustomisation").isVisible())
        self.assertEqual(self.window.property("step"), 4)
        self.assertEqual(self.find("reviewSource").property("text"), REVIEWED.label)
        self.assertEqual(self.find("reviewCommit").property("text"), REVIEWED.commit)
        self.assertEqual(self.backend.task["revision"], REVIEWED)
        self.assertIn(REVIEWED.commit[:12], self.backend.task["output"])
        with patch.object(self.desktop.jobs, "run", return_value=None) as run:
            self.click("next")
            self.wait(lambda: self.window.property("step") == 6)
            self.assertEqual(run.call_args.args[0]["revision"], REVIEWED)
        self.click("next")
        self.assertIsNone(self.backend.revision)
        self.assertFalse(self.backend.selectSource(REVIEWED.commit))
        self.open_output()
        self.assertNotIn("custom-", self.find("destination").property("text"))

    def test_changing_link_removes_consent(self):
        self.preview_source()
        self.click("sourceTrust")
        self.find("sourceRef").setProperty("text", "changed")
        self.assertFalse(self.find("sourceTrust").property("checked"))
        self.assertFalse(self.find("sourceTrust").property("visible"))
        self.assertEqual(self.find("sourceCommit").property("text"), "")
        self.click("defaultSource")
        self.assertIsNone(self.backend.revision)

    def prepare_flash(self):
        path, _ = fixture(self, settings.HOME)
        self.enterContext(patch.object(drives, "scan", return_value=[DISK]))
        from test_sparse import RUNS
        self.enterContext(patch.object(ranges, "filesystem"))
        self.enterContext(patch.object(ranges, "discover", return_value=RUNS))
        helper = win_helper if sys.platform == "win32" else posix_helper
        self.flash = self.enterContext(patch.object(helper, "flash", return_value="0"*64))
        self.controller = self.backend.flasher
        return path

    def stage(self, name):
        self.wait(lambda: self.controller.view["stage"] == name)

    def open_flash(self):
        path = self.prepare_flash()
        with patch.object(self.desktop.QFileDialog, "getOpenFileName", return_value=(str(path), "")):
            self.click("settingsButton")
            self.click("flashExisting")
        self.stage("choose")
        self.assertFalse(self.find("flashAction").property("enabled"))
        self.find("flashDrive").setProperty("currentIndex", 1)
        self.click("flashAction")
        self.stage("confirm")
        self.assertIn(DISK.key, self.find("flashScope").property("text"))
        return path

    def test_cancel_before_any_image_io(self):
        with patch.object(media, "stage", side_effect=AssertionError) as stage:
            self.open_flash()
            self.assertIsNone(self.controller._scratch)
            self.click("flashCancel")
            self.stage("idle")
            stage.assert_not_called()
        self.flash.assert_not_called()

    def test_changed_source_never_starts_writer(self):
        path = self.open_flash()
        path.write_bytes(b"changed since selection")
        self.controller.confirm("ERASE")
        self.stage("failed")
        self.assertIn("changed", self.controller.view["message"])
        self.assertIn("No drive was written", self.controller.view["message"])
        self.flash.assert_not_called()

    def test_removed_drive_blocks_unpack_and_write(self):
        self.open_flash()
        with patch.object(drives, "scan", return_value=[]), patch.object(media, "stage") as stage:
            self.controller.confirm("ERASE")
            self.stage("failed")
            self.assertIn("Drive removed", self.controller.view["message"])
            stage.assert_not_called()
            self.flash.assert_not_called()

    def test_cancel_during_unpack_discards_consent(self):
        from threading import Event
        entered = Event()

        def pause(source, capacity, work, progress, cancelled):
            entered.set()
            cancelled.wait(3)
            raise InterruptedError()

        with patch.object(media, "stage", side_effect=pause):
            self.open_flash()
            self.controller.confirm("ERASE")
            self.wait(entered.is_set)
            self.click("flashCancel")
            self.stage("choose")
            self.controller.confirm("ERASE")
            self.assertIsNone(self.controller._scratch)
            self.flash.assert_not_called()

    def test_sparse_consumes_one_confirmation(self):
        with patch.object(media, "stage", wraps=media.stage) as stage:
            self.open_flash()
            self.controller.confirm("erase")
            self.flash.assert_not_called()
            stage.assert_not_called()
            self.find("eraseConfirmation").setProperty("text", "ERASE")
            self.click("flashAction")
            self.stage("done")
            stage.assert_called_once()
        self.controller.confirm("ERASE")
        self.flash.assert_called_once()
        stream, image, disk, selection, _ = self.flash.call_args.args
        self.assertEqual(disk, DISK)
        self.assertEqual(image.capacity, SIZE)
        self.assertLess(selection.total, SIZE)
        self.assertEqual(self.controller._capacity, selection.total)
        self.assertTrue(stream.closed)
        self.assertFalse(image.path.exists())
        self.click("flashAction")
        self.stage("idle")

    def test_flash_failure_needs_fresh_confirmation(self):
        path = self.prepare_flash()
        self.flash.side_effect = ValueError("Verification failed")
        with patch.object(self.desktop.QFileDialog, "getOpenFileName", return_value=(str(path), "")):
            self.click("settingsButton")
            self.click("flashExisting")
        self.stage("choose")
        self.find("flashDrive").setProperty("currentIndex", 1)
        self.click("flashAction")
        self.stage("confirm")
        self.find("eraseConfirmation").setProperty("text", "ERASE")
        self.click("flashAction")
        self.stage("failed")
        self.assertIn("Verification failed", self.controller.view["message"])
        self.assertTrue(self.controller.view["log"])
        self.click("flashAction")
        self.stage("choose")
        self.click("flashAction")
        self.stage("confirm")
        self.assertEqual(self.find("eraseConfirmation").property("text"), "")
        self.assertFalse(self.find("flashAction").property("enabled"))
        self.click("flashCancel")
        self.stage("idle")
        self.flash.assert_called_once()

    def test_failure_does_not_report_success(self):
        self.assertTrue(self.backend.run(""))
        self.open_output()
        self.click("next")
        self.click("skipCustomisation")
        with patch.object(self.desktop.jobs, "run", side_effect=ValueError("Fixture failure")):
            self.click("next")
            self.wait(lambda: not self.window.property("busy"))
            self.assertEqual(self.window.property("step"), 5)
            self.assertIn("Fixture failure", self.find("progress").property("result") or "")

    def test_tools_cancel_keeps_settings(self):
        self.click("settingsButton")
        self.click("editTools")
        self.assertTrue(self.find("tools").property("visible"))
        QTest.keyClick(self.window, Qt.Key_Escape)
        QTest.qWait(100)
        self.assertFalse(settings.CONFIG.exists())
