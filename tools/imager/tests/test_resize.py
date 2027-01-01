"""Exercise fresh Pectin containers in sparse scratch files. Never open a device."""
import os
from pathlib import Path
import tempfile
from threading import Event
import unittest
from uuid import uuid4

from engine.filesystem import file_io, volume_tools
from pectin_imager import settings
from pectin_imager.flash import ranges, resize
from recipes.tools.imager_prepare import layout


@unittest.skipUnless(os.getenv("PECTIN_INTEGRATION") == "1", "requires cached filesystem tools")
class ResizeTests(unittest.TestCase):
    def setUp(self):
        paths = settings.paths()
        if not volume_tools.cached(paths["cache"]):
            self.skipTest("requires cached filesystem tools")
        self.work = Path(self.enterContext(tempfile.TemporaryDirectory(dir=paths["work-dir"])))
        self.tool = self.enterContext(ranges.filesystem(paths["cache"], self.work))
        self.image = self.enterContext((self.work / "scratch.img").open("x+b", buffering=0))
        file_io.allocate(self.image, layout.MIN_DRIVE)
        self.primary, backup, self.parts = layout.partition_map(layout.MIN_DRIVE, uuid4())
        self.image.write(self.primary)
        self.image.seek(layout.MIN_DRIVE - len(backup))
        self.image.write(backup)
        for index, roles in ((2, resize.ROLES), (3, {"iSCPreboot": 16, "xART": 256, "Hardware": 320})):
            start, end = self.parts[index][2:4]
            writer = self.tool.write.ContainerWriter(self.image, start, (end - start) // 4096, 1024)
            for name, role in roles.items():
                writer.volume(name, role)
            writer.finish()
            writer.read_back()

    def test_resize_preserves_guids_payload_and_partitions(self):
        start = self.parts[2][2]
        original = self.tool.read.Container(self.image, start)
        volumes = {v.name: (v.sb["uuid"], v.block, original.omap[v.oid]) for v in original.volumes}
        for capacity in (layout.MIN_DRIVE + 512, 32_000_000_000, 63_887_638_528,
                         250_059_350_016, layout.MIN_DRIVE):
            with self.subTest(bytes=capacity):
                resize.fit(self.tool, self.image, capacity, Event(), self.work)
                self.image.seek(0)
                front = self.image.read(2 * layout.MIB)
                size, backup, parts = layout.geometry(front)
                self.assertEqual(size, capacity)
                self.assertEqual(front[568:584], self.primary[568:584])
                self.assertEqual([p[4] for p in parts], [p[4] for p in self.parts])
                self.assertEqual(parts[:2], self.parts[:2])
                self.assertEqual(parts[2][3], parts[3][2])
                self.assertLess(capacity - len(backup) - parts[3][3], layout.MIB)
                self.image.seek(-len(backup), os.SEEK_END)
                self.assertEqual(self.image.read(), backup)
                current = self.tool.read.Container(self.image, start)
                self.assertEqual(current.sb["block_count"] * 4096, parts[2][3] - start)
                self.assertEqual({v.name: (v.sb["uuid"], v.block, current.omap[v.oid])
                                  for v in current.volumes}, volumes)
                isc = self.tool.read.Container(self.image, parts[3][2])
                self.assertEqual({v.name for v in isc.volumes}, {"iSCPreboot", "xART", "Hardware"})

    def test_reject_unexpected_checkpoint_before_resizing(self):
        start = self.parts[2][2]
        original = self.tool.read.Container(self.image, start)
        self.image.seek(start + 4096 * (original.sb["desc_base"] + original.sb["desc_blocks"] - 1))
        self.image.write(b"unexpected checkpoint")
        with self.assertRaises(ValueError):
            resize.fit(self.tool, self.image, 64_000_000_000, Event(), self.work)
        self.assertEqual(self.image.seek(0, os.SEEK_END), layout.MIN_DRIVE)
