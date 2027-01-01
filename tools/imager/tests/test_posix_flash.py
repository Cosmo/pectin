"""Check POSIX privilege and unmount rules with no privileged processes or real disks."""
from dataclasses import replace
import os
import sys
import unittest
from unittest.mock import patch

from pectin_imager.flash import posix_helper as helper
from test_flash import DISK


class PosixFlashTests(unittest.TestCase):
    def test_authentication_only_receives_local_channel_and_digest(self):
        for host, program in [("linux", "/usr/bin/pkexec"), ("darwin", "/usr/bin/osascript")]:
            with self.subTest(host=host), patch.object(sys, "platform", host):
                command = helper._command("/tmp/channel", "a"*64)
                self.assertEqual(command[0], program)
                self.assertEqual(command[-2:], ["/tmp/channel", "a"*64])
                self.assertIn("-IBS", command)
                self.assertNotIn("/dev/", " ".join(command))

    def test_linux_refuses_mounted_media_before_open(self):
        disk = replace(DISK, key="sdy", mounts=("/media/boot",))
        with patch.object(sys, "platform", "linux"), patch.object(helper.targets, "current", return_value=disk), \
                patch.object(os, "O_NOFOLLOW", 0, create=True), patch.object(os, "open") as opened:
            with self.assertRaisesRegex(ValueError, "Unmount"):
                helper._open_disk(disk)
            opened.assert_not_called()

    def test_macos_rechecks_identity_after_unmount(self):
        disk = replace(DISK, key="disk93")
        changed = ValueError("Drive removed")
        with patch.object(sys, "platform", "darwin"), patch.object(helper.targets, "current", side_effect=[disk, changed]), \
                patch.object(os, "O_NOFOLLOW", 0, create=True), patch.object(os, "open") as opened, \
                patch.object(helper.subprocess, "run") as run:
            with self.assertRaisesRegex(ValueError, "removed"):
                helper._open_disk(disk)
            run.assert_called_once_with(["/usr/sbin/diskutil", "unmountDisk", "/dev/disk93"], check=True, timeout=60)
            opened.assert_not_called()
