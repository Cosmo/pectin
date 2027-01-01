"""Exercise the real QML controls with a temporary workspace and synthetic jobs."""
import os
from dataclasses import replace
from pathlib import Path
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

from pectin_imager import drives, service, settings
from pectin_imager.flash import ranges, win_helper, writer
from test_flash import DISK, SIZE, fixture, inspect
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

    def open_storage(self):
        self.click("board0")
        self.click("os0")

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
        self.wait(lambda: not self.backend.scanning)
        self.assertEqual(self.window.property("step"), 2)

    def test_large_storage_size_and_format(self):
        drive = drives.Drive("3", "Test NVMe", 250059350016, "test")
        with patch.object(drives, "scan", return_value=[drive]):
            self.open_storage()
            self.wait(lambda: not self.backend.scanning)
        self.click("drive0")
        size = self.find("sizeLimit")
        self.assertEqual(self.find("bytes").property("text"), str(drive.capacity))
        self.assertEqual(size.property("from"), 32)
        size.setProperty("value", 32)
        size.moved.emit()
        self.assertEqual(self.find("bytes").property("text"), "32000000000")
        size.setProperty("value", size.property("to"))
        size.moved.emit()
        self.assertEqual(self.find("bytes").property("text"), str(drive.capacity))
        self.assertTrue(self.find("destination").property("text").endswith(".img"))
        self.click("imageOptions")
        self.find("formatChoice").activated.emit(1)
        self.assertTrue(self.find("destination").property("text").endswith(".img.xz"))
        self.click("next")
        self.assertEqual(self.backend.task["size"], drive.capacity)
        self.assertEqual(self.backend._preferred, drive)

    def test_image_validation_and_review(self):
        self.open_storage()
        self.wait(lambda: not self.backend.scanning)
        self.assertEqual(self.find("driveSelector").property("count"), 1)
        self.click("manualSize")
        self.find("bytes").setProperty("text", "1234")
        self.click("next")
        self.assertTrue(self.window.property("issue"))
        self.assertEqual(self.window.property("step"), 2)
        self.find("bytes").setProperty("text", "63887638528")
        self.click("next")
        self.assertEqual(self.window.property("step"), 3)
        self.assertEqual(self.find("reviewSource").property("text"), "Local checkout")
        self.assertEqual(self.find("reviewCommit").property("text"), "")
        self.assertEqual(self.backend.task, service.plan("build-image", size=63887638528, output=service.suggest("build-image", raw=True)))
        self.click("back")
        self.assertEqual(self.window.property("step"), 2)
        self.assertEqual(self.find("bytes").property("text"), "63887638528")

    def test_build_shows_driver_error_and_keeps_full_log(self):
        self.open_storage()
        self.wait(lambda: not self.backend.scanning)
        self.click("drive0")
        self.click("next")
        self.assertEqual(self.window.property("step"), 3)
        diagnostic = "AssertionError: RX overflow: 0x9391c > 0x91830"
        command = "subprocess.CalledProcessError: Command " + "/kernel/interfaces/build.py " * 40 + "failed"
        with patch.object(service.source, "sandbox") as sandbox, patch.object(service.subprocess, "Popen") as popen:
            sandbox.return_value.__enter__.return_value = settings.HOME
            worker = popen.return_value.__enter__.return_value
            worker.stdout = [diagnostic + "\n", "Traceback (most recent call last):\n", command + "\n"]
            worker.wait.return_value = 1
            self.click("next")
            self.wait(lambda: self.window.property("step") == 4 and not self.backend.running)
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
        self.open_storage()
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
            self.wait(lambda: self.window.property("step") == 5)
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
        self.open_storage()
        self.wait(lambda: not self.backend.scanning)
        self.find("bytes").setProperty("text", "63887638528")
        self.click("next")
        self.assertEqual(self.find("reviewSource").property("text"), REVIEWED.label)
        self.assertEqual(self.find("reviewCommit").property("text"), REVIEWED.commit)
        self.assertEqual(self.backend.task["revision"], REVIEWED)
        self.assertIn(REVIEWED.commit[:12], self.backend.task["output"])
        with patch.object(self.desktop.jobs, "run", return_value=None) as run:
            self.click("next")
            self.wait(lambda: self.window.property("step") == 5)
            self.assertEqual(run.call_args.args[0]["revision"], REVIEWED)
        self.click("next")
        self.assertIsNone(self.backend.revision)
        self.assertFalse(self.backend.selectSource(REVIEWED.commit))
        self.open_storage()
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
        self.enterContext(patch.object(writer, "prepare", return_value=writer.Writer(Path("mock"))))
        self.flash = self.enterContext(patch.object(writer, "flash"))
        self.controller = self.backend.flasher
        return path

    def stage(self, name):
        self.wait(lambda: self.controller.view["stage"] == name)

    def test_size_build_check_and_one_confirmed_flash(self):
        path = self.prepare_flash()
        self.open_storage()
        self.wait(lambda: not self.backend.scanning)
        self.click("drive0")
        self.assertEqual(self.find("bytes").property("text"), str(SIZE))
        self.click("next")
        image = inspect(path)
        with patch.object(self.desktop.jobs, "run", return_value=image):
            self.click("next")
            self.wait(lambda: self.window.property("step") == 5)
        self.flash.assert_not_called()
        self.click("flashBuilt")
        self.stage("choose")
        self.assertEqual(self.find("flashDrive").property("currentIndex"), 1)
        self.click("flashAction")
        self.stage("confirm")
        self.assertIn(DISK.name, self.find("flashTarget").property("text"))
        consent = self.find("eraseConfirmation")
        consent.setProperty("text", "erase")
        self.assertFalse(self.find("flashAction").property("enabled"))
        self.controller.confirm("erase")
        self.flash.assert_not_called()
        consent.setProperty("text", "ERASE")
        self.click("flashAction")
        self.stage("done")
        self.controller.confirm("ERASE")
        self.flash.assert_called_once()
        staged, target = self.flash.call_args.args[1:3]
        self.assertEqual(target, DISK)
        self.assertEqual(staged.raw_sha256, image.raw_sha256)
        self.assertEqual(staged.path.suffix, ".img")
        self.assertFalse(staged.path.exists())
        self.click("flashAction")
        self.stage("idle")

    def test_smaller_image_keeps_drive_and_warns_before_erase(self):
        path = self.prepare_flash()
        drive = replace(DISK, capacity=SIZE + 10_000_384)
        with patch.object(drives, "scan", return_value=[drive]):
            self.backend._found = [drive]
            self.backend.review("build-image", "", str(SIZE), "", 0)
            self.assertEqual(self.backend._preferred, drive)
            self.backend._built = inspect(path)
            self.assertTrue(self.backend.openFlash(False))
            self.find("flashDialog").open()
            self.stage("choose")
            self.assertEqual(self.controller.view["selected"], 1)
            self.click("flashAction")
            self.stage("confirm")
            self.assertEqual(self.controller.view["unallocated"], drive.capacity - SIZE)
            self.assertIn("0.01 GB", self.find("freeSpaceNotice").property("text"))
            self.assertFalse(self.find("flashAction").property("enabled"))
            copy = self.controller._plan.image.path
            self.click("flashCancel")
            self.stage("idle")
            self.assertFalse(copy.exists())
            self.flash.assert_not_called()

    def test_existing_image_requires_selection_and_cancel_discards_plan(self):
        path = self.prepare_flash()
        with patch.object(self.desktop.QFileDialog, "getOpenFileName", return_value=(str(path), "")):
            self.click("settingsButton")
            self.click("flashExisting")
        self.stage("choose")
        self.assertEqual(self.find("flashDrive").property("currentIndex"), 0)
        self.assertFalse(self.find("flashAction").property("enabled"))
        self.find("flashDrive").setProperty("currentIndex", 1)
        self.click("flashAction")
        self.stage("confirm")
        self.click("flashCancel")
        self.stage("idle")
        self.controller.confirm("ERASE")
        self.flash.assert_not_called()

    @unittest.skipUnless(sys.platform == "win32", "Sparse Flash is Windows only")
    def test_sparse_is_opt_in_and_consumes_one_confirmation(self):
        from test_sparse import RUNS
        path = self.prepare_flash()
        disk = replace(DISK, capacity=SIZE + 64_000_000_000)
        self.enterContext(patch.object(drives, "scan", return_value=[disk]))
        self.enterContext(patch.object(ranges, "discover", return_value=RUNS))
        flash = self.enterContext(patch.object(win_helper, "flash", return_value="0"*64))
        with patch.object(self.desktop.QFileDialog, "getOpenFileName", return_value=(str(path), "")):
            self.click("settingsButton")
            self.click("flashExisting")
        self.stage("choose")
        mode = self.find("flashMode")
        self.assertTrue(mode.property("visible"))
        self.assertEqual(mode.property("currentIndex"), 0)
        mode.setProperty("currentIndex", 1)
        self.find("flashDrive").setProperty("currentIndex", 1)
        self.click("flashAction")
        self.stage("confirm")
        self.assertIn("Sparse Flash", self.find("flashScope").property("text"))
        self.assertIn("64.00 GB", self.find("freeSpaceNotice").property("text"))
        self.assertNotIn("entire drive", self.find("freeSpaceNotice").property("text"))
        selection = self.controller._plan.selection
        image = self.controller._plan.image
        self.assertEqual(image.capacity, SIZE)
        self.assertLess(selection.total, SIZE)
        self.controller.confirm("erase")
        flash.assert_not_called()
        self.find("eraseConfirmation").setProperty("text", "ERASE")
        self.click("flashAction")
        self.stage("done")
        self.controller.confirm("ERASE")
        flash.assert_called_once()
        self.flash.assert_not_called()
        writer.prepare.assert_not_called()
        self.assertEqual(self.controller._capacity, selection.total)
        self.assertTrue(flash.call_args.args[0].closed)
        self.assertFalse(image.path.exists())
        self.click("flashAction")
        self.stage("idle")
        self.assertEqual(mode.property("currentIndex"), 0)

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
        self.open_storage()
        self.find("bytes").setProperty("text", "63887638528")
        self.click("next")
        with patch.object(self.desktop.jobs, "run", side_effect=ValueError("Fixture failure")):
            self.click("next")
            self.wait(lambda: not self.window.property("busy"))
            self.assertEqual(self.window.property("step"), 4)
            self.assertIn("Fixture failure", self.find("progress").property("result") or "")

    def test_tools_cancel_keeps_settings(self):
        self.click("settingsButton")
        self.click("editTools")
        self.assertTrue(self.find("tools").property("visible"))
        QTest.keyClick(self.window, Qt.Key_Escape)
        QTest.qWait(100)
        self.assertFalse(settings.CONFIG.exists())
