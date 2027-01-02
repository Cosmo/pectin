"""Run the rendered Pi transaction in a disposable directory, without privileges or devices."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import uuid4

from engine.core import boot_package as pkg
from pectin_imager import source


@unittest.skipUnless(sys.platform == "linux" and shutil.which("bash") and shutil.which("shasum"),
                     "needs Bash and shasum on Linux")
class PairScriptTests(unittest.TestCase):
    def setUp(self):
        with patch.object(sys, "path", [str(source.ROOT / "recipes"), str(source.REPOSITORY), *sys.path]):
            from pectin_imager.boot import paired
        self.lab = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.boot = self.lab / "BOOT"
        self.boot.mkdir()
        self.kernel = self.boot / pkg.KERNEL
        self.driver = self.lab / "driver"
        self.kernel.write_bytes(b"old kernel")
        self.driver.write_bytes(b"old driver")
        texts = {pkg.CONFIG: b"config", pkg.CMDLINE: b"cmdline"}
        for name, data in texts.items():
            (self.boot / name).write_bytes(data)
        (self.boot / pkg.STUB).write_bytes(b"stub")
        metal = {k: b"old driver" for k in paired.payload.FILES}
        self.before = {pkg.STUB: b"stub", "overlays/dwc2.dtbo": b"old dt"}
        self.after = {pkg.STUB: b"new stub", "overlays/dwc2.dtbo": b"new dt",
                      **{n: n.encode() for n in pkg.AUDIO}}
        (self.boot / "overlays").mkdir()
        (self.boot / "overlays/dwc2.dtbo").write_bytes(b"old dt")
        (self.boot / "overlays/user.dtbo").write_bytes(b"custom")
        (self.boot / "nvram.bin").write_bytes(b"nvram")
        firmware = (self.before, self.after) if self._testMethodName.startswith("test_v3") else ()
        folder, files = paired.kit(str(uuid4()), pkg.KERNEL, texts, {pkg.STUB: pkg.sha(b"stub")},
                                   b"old kernel", b"new kernel", metal, b"new driver", firmware)
        self.paired = paired
        self.launch = self.boot / "update.sh"
        self.launch.write_bytes(paired.launcher(folder, pkg.sha(files["update.sh"])))
        self.kit = self.boot / folder
        for name, data in files.items():
            p = self.kit / name
            p.parent.mkdir(exist_ok=True, parents=True)
            p.write_bytes(data)
        shutil.copytree(self.kit / "old/PectinMetal.bundle", self.lab / "bundle")
        script = files["update.sh"].decode()
        subprocess.run(["bash", "-n"], input=script, text=True, check=True)
        # Replace only platform probes, absolute system paths and privileged commands.
        # The manifest checks, switching, verification and EXIT handler run unchanged.
        mock = r'''
set -euo pipefail
mode=$1
lab=$PAIR_LAB
fault=$PAIR_FAULT
[[ $PWD == / && $0 == Pectin-Pair ]] || exit 40
for fd in /proc/$$/fd/*; do
    case "$(readlink "$fd")" in
        "$lab/BOOT/"*) echo "BOOT still open" >&2; exit 41 ;;
    esac
done
fail() { echo "$*" >&2; exit 1; }
installed=$lab/bundle
data=$lab/driver
driver=$data
boot=$lab/BOOT
device=virtual
identify() { kit=$boot/$folder; }
sudo() {
    case "$1" in
        mkdir|mktemp|chmod|cp|unlink|rmdir) "$@" ;;
        install) cp "$8" "$9" ;;
        mv)
            if [[ $fault == firmware && $3 == "$ktmp/f1-new" ]]; then return 54; fi
            if [[ $fault == between && $3 == "$ktmp/new" ]]; then return 55; fi
            "$@"
            ;;
        diskutil)
            echo "$*" >> "$lab/events"
            [[ $fault != remount || $2 != mount ]]
            ;;
        *) fail "Unexpected request $1" ;;
    esac
}
codesign() { [[ $fault != signature ]]; }
ditto() { cp -R "$@"; }
sync() { :; }
'''
        script = mock + script[script.index("part='"):script.index("installed=/Library")] + script[script.index("digest() {"):]
        script = script.replace("/private/tmp/", "$lab/").replace("/private/var/run/", "$lab/")
        self.mock = script.encode()

    def action(self, mode="install", fault="", ok=True):
        (self.kit / "update.sh").write_bytes(self.mock)
        self.launch.write_bytes(self.paired.launcher(self.kit.name, pkg.sha(self.mock)))
        result = subprocess.run(["bash", str(self.launch), mode], cwd=self.lab,
                                env={"PATH": "/usr/bin:/bin", "PAIR_LAB": str(self.lab), "PAIR_FAULT": fault},
                                text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode == 0, ok, result.stderr + result.stdout)
        return result.stderr

    def assert_pair(self, side):
        self.assertEqual(self.kernel.read_bytes(), side + b" kernel")
        self.assertEqual(self.driver.read_bytes(), side + b" driver")
        self.assertEqual((self.boot / pkg.CONFIG).read_bytes(), b"config")
        self.assertEqual((self.boot / pkg.CMDLINE).read_bytes(), b"cmdline")
        self.assertFalse(list(self.lab.rglob(".pectin.*")))
        self.assertFalse(list(self.lab.glob("pectin-pair.*")))

    def test_launch_checks_the_script_before_running_it(self):
        def run(*args, cwd=None):
            return subprocess.run(["bash", str(self.launch), *args], cwd=cwd or self.lab, text=True,
                                  env={"PATH": "/usr/bin:/bin"}, capture_output=True, timeout=10)

        for args in ([], ["bad"], ["install", "restore"]):
            self.assertIn("Use check", run(*args).stderr)
        self.assertIn("Run cd ~", run("install", cwd=self.boot).stderr)
        # Reaching the platform gate means the unmodified nested installer passed the hash check.
        result = run("check")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Requires macOS 26B131", result.stderr)
        installer = self.kit / "update.sh"
        installer.write_bytes(installer.read_bytes() + b"\n")
        self.assertIn("checksum mismatch", run("check").stderr)
        installer.write_text("echo unexpected")
        result = run("install")
        self.assertIn("checksum mismatch", result.stderr)
        self.assertNotIn("unexpected", result.stdout)
        installer.unlink()
        self.assertIn("missing", run("restore").stderr)
        self.assert_pair(b"old")

    def test_install_and_restore(self):
        self.action("check")
        self.assert_pair(b"old")
        self.assertFalse((self.lab / "events").exists())
        self.action()
        self.assertEqual((self.lab / "events").read_text().splitlines(), [
            "diskutil unmount virtual", "diskutil mount nobrowse virtual", "diskutil unmount virtual"])
        self.action()
        self.assert_pair(b"new")
        self.action("restore")
        self.assert_pair(b"old")
        self.driver.write_bytes(b"new driver")
        self.action("check", ok=False)
        self.action(ok=False)
        self.action("restore")
        self.assert_pair(b"old")

    def assert_firmware(self, files):
        for name in self.after:
            path = self.boot / name
            if name in files:
                self.assertEqual(path.read_bytes(), files[name])
            else:
                self.assertFalse(path.exists())
        self.assertEqual((self.boot / "overlays/user.dtbo").read_bytes(), b"custom")
        self.assertEqual((self.boot / "nvram.bin").read_bytes(), b"nvram")

    def test_v3_switch(self):
        self.action("check")
        self.action()
        self.assert_pair(b"new")
        self.assert_firmware(self.after)
        self.action("restore", fault="between", ok=False)
        self.assert_pair(b"new")
        self.assert_firmware(self.after)
        self.action("restore")
        self.assert_pair(b"old")
        self.assert_firmware(self.before)
        (self.boot / pkg.STUB).write_bytes(self.after[pkg.STUB])
        self.action(ok=False)
        self.action("restore")
        self.assert_firmware(self.before)

    def test_v3_failure(self):
        for fault in ("firmware", "between", "remount"):
            self.assertIn("Original pair restored", self.action(fault=fault, ok=False))
            self.assert_pair(b"old")
            self.assert_firmware(self.before)
        overlay = self.boot / sorted(pkg.AUDIO)[0]
        overlay.write_bytes(b"custom")
        self.action("restore", ok=False)
        self.assertEqual(overlay.read_bytes(), b"custom")
        overlay.unlink()
        (self.kit / "old/boot" / pkg.STUB).write_bytes(b"broken")
        self.action(ok=False)
        self.assert_firmware(self.before)

    def test_rollback_and_refusal(self):
        for fault in ("between", "remount"):
            self.assertIn("Original pair restored", self.action(fault=fault, ok=False))
            self.assert_pair(b"old")
        self.action(fault="signature", ok=False)
        self.assert_pair(b"old")
        (self.kit / "new/kernel.img").write_bytes(b"unexpected")
        self.action(ok=False)
        self.assert_pair(b"old")
