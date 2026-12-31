from contextlib import redirect_stdout
from io import StringIO
import json
import os
from pathlib import Path
import plistlib
import tempfile
import unittest
from unittest.mock import patch

from pectin_imager import cli, drives, service, settings

SD = 63_887_638_528


class InterfaceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.home = Path(temp.name).resolve()
        self.enterContext(patch.multiple(settings, HOME=self.home, CONFIG=self.home / "settings.json"))
        self.enterContext(redirect_stdout(StringIO()))

    def command(self, *argv):
        return cli.options(cli.parser().parse_args(argv))

    def test_only_one_pinned_build(self):
        self.assertEqual(set(service.SUFFIX), {"build-image", "build-update"})
        self.assertEqual(self.command("build-update"), service.plan("build-update"))
        self.assertEqual(self.command("build-image", "--size", str(SD)),
                         service.plan("build-image", size=SD))

    def test_compiled_cache_is_private_and_can_be_bypassed(self):
        for args in [("build-image", "--size", str(SD)), ("build-update",)]:
            self.assertEqual(self.command(*args)["compiled"], str(self.home / "compiled"))
            self.assertNotIn("compiled", self.command(*args, "--no-build-cache"))
        self.assertNotIn("compiled", self.command("setup"))

    def test_guided_build_never_asks_for_a_revision(self):
        from pectin_imager import jobs
        with patch.object(cli.console, "picker", side_effect=["2", "q"]), \
                patch.object(cli, "ask", side_effect=["", "", "y", ""]) as ask, \
                patch.object(jobs, "run") as run:
            cli.menu(cli.parser())
        self.assertFalse(any("SHA" in call.args[0] for call in ask.call_args_list))
        run.assert_called_once_with(service.plan("build-update"))

    def test_drive_lookup_reads_only_capacity(self):
        media = [drives.Drive("5", "Card", SD)]
        with patch.object(drives, "scan", return_value=media):
            result = self.command("build-image", "--detect-size")
            self.assertEqual(result["size"], SD)
            self.assertNotIn("disk", result)
            media.append(drives.Drive("8", "USB", SD))
            with self.assertRaises(ValueError):
                self.command("build-image", "--detect-size")
            self.assertEqual(result, self.command("build-image", "--disk", "5"))
            with self.assertRaises(ValueError):
                self.command("build-image", "--disk", "0")

    def test_capacity_and_worker_limits(self):
        self.assertEqual(drives.size("63,887,638,528"), SD)
        for bad in (None, SD - 1, 1024, "64 GB", -1):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                drives.size(bad)
        for count in (0, 9, -1):
            with self.assertRaises(ValueError):
                service.plan("build-image", size=SD, threads=count)

    def test_device_sector_filter(self):
        rows = [(1, "SD\nCard", SD, 512), (2, "USB", SD, 4096), (3, "tiny", 512, 512)]
        with patch.object(drives, "candidates", return_value=rows):
            self.assertEqual(drives.scan(), [drives.Drive("1", "SDCard", SD)])

    def test_linux_excludes_system_disks(self):
        sd = {"name": "sdb", "type": "disk", "rm": True, "size": SD, "log-sec": 512}
        boot = dict(sd, name="sda", children=[{"mountpoints": ["/"]}])
        with patch("sys.platform", "linux"), patch.object(drives, "read", return_value=json.dumps(
                {"blockdevices": [sd, boot]})):
            self.assertEqual([d.key for d in drives.scan()], ["sdb"])

    def test_macos_physical_disk(self):
        info = dict(Internal=False, WholeDisk=True, DeviceIdentifier="disk5", VirtualOrPhysical="Physical",
                    MediaName="USB", TotalSize=SD, DeviceBlockSize=512)
        listing = {"AllDisksAndPartitions": [{"DeviceIdentifier": "disk5", "Size": SD}]}
        results = [plistlib.dumps(v) for v in ({"WholeDisks": ["disk5"]}, listing, [], info)]
        with patch("sys.platform", "darwin"), patch.object(drives, "read", side_effect=results):
            self.assertEqual(drives.scan(), [drives.Drive("disk5", "USB", SD)])

    def test_windows_capacity(self):
        data = json.dumps([dict(Number=3, FriendlyName="SD", Size=SD, LogicalSectorSize=512)])
        with patch("sys.platform", "win32"), patch.dict(os.environ, SystemRoot=str(self.home)), \
                patch.object(drives, "read", return_value=data):
            self.assertEqual(drives.scan(), [drives.Drive("3", "SD", SD)])

    def test_worker_error_preserves_the_underlying_build_failure(self):
        wrapper = "subprocess.CalledProcessError: Command " + "x" * 1000
        for diagnostic in ("AssertionError: RX overflow: 0x9391c > 0x91830",
                           "ld.lld: error: undefined symbol: memmove",
                           "driver.cpp:12:3: fatal error: header not found"):
            with self.subTest(diagnostic=diagnostic):
                lines = ["33 warnings generated.", diagnostic, wrapper, "Traceback (most recent call last):",
                         "raise CalledProcessError(retcode, process.args,", wrapper]
                self.assertEqual(service.failure_summary(lines), diagnostic)
        self.assertEqual(service.failure_summary(["error: old", "ValueError: bad image"]), "ValueError: bad image")
        self.assertEqual(service.failure_summary([]), "Build stopped")
        self.assertEqual(len(service.failure_summary([wrapper])), 270)

    def test_image_ignores_existing_update(self):
        output = self.home / "pi.img"
        (self.home / "pi.update.tar.gz").touch()
        service.plan("build-image", output=output, size=SD)
        self.assertEqual([p.name for p in service.targets(output, "build-image")],
                         ["pi.img", "pi.img.sha256", "pi.tf-a.bin", "pi.tf-a.bin.sha256"])

    def test_protected_artifacts(self):
        first = service.suggest("build-image", self.home)
        for path in service.targets(first, "build-image"):
            path.touch()
            with self.subTest(path=path), self.assertRaises(ValueError):
                service.plan("build-image", output=first, size=SD)
            self.assertNotEqual(first, service.suggest("build-image", self.home))
            path.unlink()

    def test_settings_and_immutable_cache(self):
        out = self.home / "My images"
        settings.save({"output-dir": out})
        self.assertEqual(Path(service.plan("build-update")["output"]).parent, out)
        with self.assertRaises(ValueError):
            settings.save({"output-dir": self.home / "sources"})
        with self.assertRaises(ValueError):
            service.plan("build-update", folders={"cache": self.home / "sources/test"})
        with self.assertRaises(ValueError):
            service.plan("build-update", output=self.home / "sources/a.tar.gz")
        self.assertEqual(settings.paths()["output-dir"], out)

    def test_ipsw_selection(self):
        archive = self.home / "local.ipsw"
        with self.assertRaises(ValueError):
            service.plan("build-update", ipsw=archive)
        archive.touch()
        self.assertEqual(self.command("build-update", "--ipsw", str(archive))["ipsw"], str(archive))

    def test_child_does_not_inherit_compiler_overrides(self):
        with patch.dict(os.environ, CC="other", PYTHONPATH="other", GIT_DIR="other"):
            child = service.child_environment()
            self.assertTrue(set(child).isdisjoint({"CC", "PYTHONPATH", "GIT_DIR"}))
