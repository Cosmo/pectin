"""Opt in with PECTIN_INTEGRATION=1. Use this checkout and temporary files."""
from contextlib import ExitStack
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from pectin_imager import settings, source


@unittest.skipUnless(os.environ.get("PECTIN_INTEGRATION") == "1", "requires Pectin checkout")
class AssembledTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        stack = ExitStack()
        cls.addClassCleanup(stack.close)
        cls.tree = stack.enter_context(source.sandbox(settings.paths()["work-dir"], settings.HOME / "sources"))
        cls.prepare = cls.tree / "tools/imager_prepare"
        stack.enter_context(patch.object(sys, "path", [str(cls.tree), str(cls.prepare), str(cls.tree / "tools/prepare"), *sys.path]))

    def test_preserve_runtime_and_config(self):
        for name in ("kernel", "graphics", "drivers", "config", "platform", "tools/prepare"):
            for path in (source.REPOSITORY / name).rglob("*"):
                if not path.is_file() or path.name.startswith(".") or "__pycache__" in path.parts:
                    continue
                data = path.read_bytes()
                if b"\0" not in data:
                    data = data.replace(b"\r\n", b"\n")
                self.assertEqual(data, (self.tree / path.relative_to(source.REPOSITORY)).read_bytes(), str(path))

    def test_wifi_verifier(self):
        self.assertTrue((self.tree / "tests/wifi/verify_wifi_native_wcl.py").is_file())

    def test_build_profile(self):
        import restore
        from tools.installer.toolchain import macos_build
        self.assertEqual(macos_build.mesa_targets("arm64"), ("arm64",))
        self.assertEqual(macos_build.mesa_targets("x86_64"), ("x86_64", "arm64"))
        with self.assertRaises(ValueError):
            restore.identity(b"invalid", "26B131")

    def test_publish_exclusive_and_verify(self):
        from tools.installer.core import artifact
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "out.bin"
            with artifact.publish(out, ".bin") as staged:
                staged.write_bytes(b"test")
            self.assertEqual(artifact.verify_file(out), sha256(b"test").hexdigest())
            with self.assertRaises(FileExistsError):
                with artifact.publish(out, ".bin"):
                    self.fail("overwrote existing output")
            out.write_bytes(b"changed")
            with self.assertRaises(ValueError):
                artifact.verify_file(out)

    def test_cleanup_rechecks_hash_and_protects_unrelated_files(self):
        from argparse import Namespace
        from tools.installer.core import storage
        with tempfile.TemporaryDirectory() as tmp:
            folders = {k.replace("-", "_"): Path(tmp) / v for k, v in settings.FOLDERS.items()}
            root = folders["cache"]
            root.mkdir()
            args = Namespace(**folders, group="sources", operation="clean", apply=False)
            known = {"one": sha256(b"one").hexdigest(), "two": "0" * 64}
            for name in ("one", "two", "unknown"):
                (root / name).write_bytes(name.encode())
            with patch.object(storage, "pins", return_value=known):
                storage.cache(args)
                self.assertTrue((root / "one").is_file())
                args.apply = True
                storage.cache(args)
                self.assertFalse((root / "one").exists())
                self.assertTrue((root / "two").is_file())
                self.assertTrue((root / "unknown").is_file())

    def test_reject_wrong_baseline_before_processing_payload(self):
        from tools.installer.core import update
        with patch.object(update, "read_archive", return_value={"PREVIOUS.sha256": b"unreviewed"}), \
                self.assertRaisesRegex(ValueError, "53baed0"):
            update.verify(None)

    def test_fat32_overlay_directory_offline(self):
        from tools.installer.filesystem import boot, file_io, volume_tools
        cache = settings.paths()["cache"]
        if not volume_tools.cached(cache):
            self.skipTest("no local filesystem modules")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp).resolve()
            tools = volume_tools.filesystem(cache, folder, offline=True)
            files = {"config.txt": b"test", "overlays": {"one.dtbo": b"x", "long-name.dtbo": bytes(5300)}}
            with (folder / "boot.img").open("x+b") as stream:
                file_io.allocate(stream, 1 << 30)
                boot.write(tools.fat, stream, 1 << 30, files, volume_id=1, hidden_sectors=4096)
                self.assertEqual(tools.fat.read_files(stream, 0), {"config.txt": b"test"})

    def test_worker_passes_verified_image_digest_to_flash(self):
        from tools.installer import worker
        from tools.installer.filesystem import builder, disk_image
        from pectin_imager.flash.media import built_image
        from test_flash import SIZE, fixture, inspect

        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp).resolve()
            _, data = fixture(self, folder)
            source = folder / "input.img"
            source.write_bytes(data)
            output = folder / "built.img.xz"
            options = dict(action="build-image", cache=folder / "cache", work_dir=folder,
                           download_dir=folder, size=SIZE, output=output, ipsw=None, threads=2)

            def export(*args, **kwargs):
                return disk_image.export(source, output, 1, threads=2, fast=True)

            with patch.object(worker, "tree", folder), patch.object(builder, "preflight"), \
                    patch.object(worker.workspace, "image_inputs", return_value=(None, None)), \
                    patch.object(builder, "build", side_effect=export), \
                    patch.multiple(disk_image.layout, MIN_DRIVE=SIZE, BOOT=1 << 20, ISC_SIZE=1 << 20):
                worker.run(options)
            digest = (folder / "verified-image.sha256").read_text()
            self.assertEqual(digest, sha256(data).hexdigest())
            self.assertEqual(built_image(output, SIZE, digest), inspect(output))

    def test_sparse_export_writes_a_complete_image_and_rejects_bad_hash(self):
        from tools.installer.core import artifact
        from tools.installer.filesystem import disk_image
        from test_flash import SIZE, fixture, inspect

        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp).resolve()
            _, data = fixture(self, folder)
            original = folder / "source.img"
            original.write_bytes(data)
            output = folder / "test.img"
            with patch.multiple(disk_image.layout, MIN_DRIVE=SIZE, BOOT=1 << 20, ISC_SIZE=1 << 20):
                digest = disk_image.export(original, output, 1)
            self.assertEqual(inspect(output).raw_sha256, digest)
            self.assertEqual(output.read_bytes(), data)
            bad = folder / "bad.img"
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                with artifact.publish(bad, ".img", expected=sha256(data)) as staged:
                    staged.write_bytes(b"partial")
            self.assertFalse(bad.exists())

    def test_llvm_uses_system_curl_and_reuses_verified_archive(self):
        from tools.installer.toolchain import metal_build
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(patch.object(sys, "platform", "win32"))
        self.enterContext(patch.dict(os.environ, SystemRoot=str(root)))
        self.enterContext(patch.object(metal_build, "LLVM_SHA", sha256(b"archive").hexdigest()))
        curl = str(root / "System32/curl.exe")

        def download(cmd, *, input, check):
            self.assertEqual(cmd[0], curl)
            self.assertIn("=https", cmd)
            self.assertNotIn("test-token", " ".join(map(str, cmd)))
            self.assertEqual(input, b"Authorization: Bearer test-token\n")
            Path(cmd[cmd.index("-o") + 1]).write_bytes(b"archive")

        with patch("urllib.request.urlopen", side_effect=AssertionError("unexpected urllib call")), \
                patch.object(subprocess, "check_output", return_value=b'{"token":"test-token"}') as request, \
                patch.object(subprocess, "run", side_effect=download) as fetch:
            archive = metal_build.llvm_bottle(root)
            self.assertEqual(metal_build.llvm_bottle(root), archive)
            request.assert_called_once()
            cmd = request.call_args.args[0]
            self.assertEqual(cmd[:2], [curl, "-q"])
            self.assertIn("=https", cmd)
            self.assertIn("https://ghcr.io/token?", cmd[-1])
            fetch.assert_called_once()

    def test_llvm_stops_on_untrusted_certificate_or_invalid_token(self):
        from tools.installer.toolchain import metal_build
        with tempfile.TemporaryDirectory() as tmp, patch.object(metal_build.sources, "fetch") as fetch, \
                patch("urllib.request.urlopen", side_effect=AssertionError("unexpected urllib call")), \
                patch.object(subprocess, "check_output", side_effect=[
                    subprocess.CalledProcessError(60, "curl"), b"<html>", b'{"token":"bad\\nheader"}'
                ]):
            for message in ("certificate", "token", "token"):
                with self.assertRaisesRegex(ValueError, message):
                    metal_build.llvm_bottle(Path(tmp))
            fetch.assert_not_called()

    def test_cache_key_tracks_source_toolchain_and_recipes(self):
        from tools.installer.toolchain import metal_cache
        with tempfile.TemporaryDirectory() as tmp, patch.object(metal_cache, "tool_identity", return_value=["a"]) as tools:
            root = Path(tmp)
            with patch.object(metal_cache.update, "PROJECT", root):
                before = metal_cache.cache_key()
                for name in ("graphics/shader.m", "drivers/gpu/jobs.h", "third_party/windows/msys2.json",
                             "tools/installer/native/metal.py", "media/hevc/spi/HEADERS.sha",
                             "tools/imager_prepare/sources.py", "third_party/licenses/mesa.txt"):
                    file = root / name
                    file.parent.mkdir(exist_ok=True, parents=True)
                    file.write_bytes(b"input")
                    self.assertNotEqual(before, metal_cache.cache_key())
                    file.unlink()
                    self.assertEqual(before, metal_cache.cache_key())
                tools.return_value = ["b"]
                self.assertNotEqual(before, metal_cache.cache_key())

    def test_only_restore_verified_metal_members(self):
        from tools.installer.toolchain import metal_cache
        with tempfile.TemporaryDirectory() as tmp, patch.object(metal_cache, "cache_key", return_value="a") as key, \
                patch.object(metal_cache, "verify") as verify:
            folder = Path(tmp).resolve()
            slot = metal_cache.Slot(folder)
            files = {name: name.encode() for name in metal_cache.update.FILES}
            self.assertFalse(slot.restore(folder / "first"))
            slot.publish(files)
            runtime = folder / "restored"
            self.assertTrue(slot.restore(runtime))
            verify.assert_called_once_with(runtime)
            self.assertFalse((runtime / metal_cache.update.KERNEL).exists())
            for name in metal_cache.MEMBERS:
                self.assertEqual((runtime / name).read_bytes(), files[name])
            key.return_value = "b"
            self.assertFalse(metal_cache.Slot(folder).restore(folder / "new"))
            self.assertFalse((folder / "new").exists())
            with patch.object(metal_cache, "verify", side_effect=ValueError("bad seal")):
                with self.assertRaisesRegex(ValueError, "bad seal"):
                    slot.restore(folder / "bad-seal")
            slot.path.write_bytes(slot.path.read_bytes().replace(b"PectinMetal", b"PectinMetax", 1))
            with self.assertRaisesRegex(ValueError, "Invalid Metal cache"):
                slot.restore(folder / "bad-archive")

    def test_metal_hit_still_compiles_and_checks_kernel(self):
        from argparse import Namespace
        from tools.installer.core import storage, update
        from tools.installer.toolchain import metal_cache, source_build as compiler

        def metal(cache, work, runtime):
            for name in metal_cache.MEMBERS:
                path = runtime / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(name.encode())

        def kernel(inputs, runtime):
            path = runtime / update.KERNEL
            path.parent.mkdir()
            path.write_bytes(b"test kernel")
            return []

        root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        args = Namespace(cache=root / "downloads", compiled=root / "compiled")
        self.enterContext(storage.using(args))
        (args.cache / "boot.zip").touch()
        self.enterContext(patch.object(compiler.components, "unpack", side_effect=lambda a, b, p: p.mkdir(parents=True)))
        self.enterContext(patch.object(compiler.sources, "radio", return_value=[]))
        self.enterContext(patch.object(metal_cache, "cache_key", return_value="fixture"))
        verifier = self.enterContext(patch.object(metal_cache, "verify"))
        kernels = self.enterContext(patch.object(compiler.cross_build, "compile_kernel", side_effect=kernel))
        self.enterContext(patch.object(compiler.cross_build, "check_image"))
        self.enterContext(patch.object(compiler.reference, "matches", return_value=False))
        self.enterContext(patch.object(update, "check_pair"))
        self.enterContext(patch.object(update, "package_files"))
        records = self.enterContext(patch.object(compiler, "check_records"))
        with patch.object(compiler, "check_records", side_effect=ValueError("bad records")), \
                self.assertRaisesRegex(ValueError, "bad records"):
            compiler.assemble(args.cache, root / "bad", None, metal, compiled=args.compiled)
        self.assertFalse(list(args.compiled.glob("*.zip")))
        compiler.assemble(args.cache, root / "first", None, metal, compiled=args.compiled)
        compiler.assemble(args.cache, root / "second", None, self.fail, compiled=args.compiled)
        verifier.assert_called_once_with(root / "second/runtime")
        self.assertEqual(kernels.call_count, 3)
        self.assertEqual(records.call_count, 2)

    def test_validate_local_artifacts(self):
        from tools.installer.core import update
        from tools.installer.filesystem import builder
        packages = sorted(settings.HOME.glob("*/*.update.tar.gz"))
        if not packages:
            self.skipTest("no local builds")
        for path in packages:
            with self.subTest(file=path.name):
                self.assertEqual(set(builder.payload(path)), set(update.FILES))
