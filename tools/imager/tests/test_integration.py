"""Opt in with PECTIN_INTEGRATION=1. Use this checkout and temporary files."""
from contextlib import ExitStack, nullcontext
from argparse import Namespace
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import uuid4

from pectin_imager import settings, source


@unittest.skipUnless(os.environ.get("PECTIN_INTEGRATION") == "1", "requires Pectin checkout")
class AssembledTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        stack = ExitStack()
        cls.addClassCleanup(stack.close)
        cls.tree = stack.enter_context(source.sandbox(settings.paths()["work-dir"], settings.HOME / "sources"))
        stack.enter_context(patch.object(sys, "path", [
            str(cls.tree), str(cls.tree / "tools/prepare"), str(cls.tree / "kernel"), *sys.path]))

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

    def test_boot_uuid_binding(self):
        from tools.prepare import layout
        root = uuid4()
        template = "quiet root=PARTUUID={root_uuid}\n"
        self.assertEqual(layout.boot_command(template, root), f"quiet root=PARTUUID={str(root).upper()}\n")
        for bad in ("root=/dev/disk1", template + template, "root=x " + template):
            with self.assertRaises(ValueError):
                layout.boot_command(bad, root)

    def test_build_profile(self):
        from tools.imager_prepare import restore
        from tools.installer.toolchain import macos_build
        self.assertEqual(macos_build.mesa_targets("arm64"), ("arm64",))
        self.assertEqual(macos_build.mesa_targets("x86_64"), ("x86_64", "arm64"))
        with self.assertRaises(ValueError):
            restore.identity(b"invalid", "26B131")

    def test_boot_layout_uses_prepare_and_initializes_each_new_drive(self):
        from tools.installer.filesystem import builder
        from tools.prepare import layout
        from tools.imager_prepare import layout as flash
        self.assertIs(builder.layout, layout)
        with tempfile.TemporaryDirectory() as tmp:
            cache = Path(tmp)
            for name in builder.DEVICE_TREES:
                path = cache / "firmware" / name
                path.parent.mkdir(exist_ok=True, parents=True)
                path.write_bytes(bytes.fromhex("d00dfeed"))
            for size in (32_000_000_000, 250_059_350_016):
                root = uuid4()
                primary, backup, parts = layout.partition_map(size, root)
                self.assertEqual(flash.geometry(bytes(primary).ljust(2 * layout.MIB, b"\0")), (size, backup, parts))
                files = builder.boot_files(cache, root, b"kernel", b"stub")
                self.assertIn(str(root).upper().encode(), files["cmdline.txt"])
                self.assertEqual(files["nvram.bin"], layout.empty_banks())
                self.assertIn(b"initramfs nvram.bin ", files["config.txt"])

    def test_apple_release_matches_prepare_catalog(self):
        from tools.installer.core import components, payload
        catalog = (self.tree / "tools/prepare/Sources/PectinSetup/Release.swift").read_text()
        release = catalog.split(f'build: "{payload.BUILD}"', 1)[1].split("archiveHash:", 1)
        self.assertIn(f'URL(string: "{components.URL}")', release[0])
        self.assertIn(f'downloadBytes: {components.SIZE},', release[0].replace("_", ""))
        self.assertTrue(release[1].lstrip().startswith(f'"{components.ARCHIVE_SHA256}"'))

    def test_prepare_dependency_pins_match_imager(self):
        from tools.prepare import sources as upstream
        from tools.imager_prepare import sources

        def plan(recipe):
            downloads = {}
            with tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / "pydeps").mkdir()
                (root / "pydeps/.ready").touch()

                def record(path, url, sha):
                    downloads[path.relative_to(root)] = url, sha
                    return path

                with patch.object(recipe, "fetch", side_effect=record):
                    if recipe is upstream:
                        recipe.runtime(root, intel=False)
                    else:
                        recipe.graphics(root)
                        recipe.tf_a(root)
                        recipe.firmware(root)
                        recipe.radio(root / "firmware")
            return downloads

        from tools.installer.core import storage
        expected = plan(upstream)
        with patch.object(subprocess, "run", side_effect=AssertionError("unexpected subprocess")):
            sources.runtime_downloads.cache_clear()
            self.assertEqual(expected, plan(sources))
            pins = storage.pins("firmware") | storage.pins("sources")
        for path, (_, digest) in expected.items():
            self.assertEqual(pins[path.as_posix()], digest)

    def test_boot_downloads_follow_the_selected_checkout(self):
        from kernel import image
        from tools.imager_prepare import sources
        from tools.installer.filesystem import builder

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            overlay = "overlays/new-panel.dtbo"
            name = "firmware/" + overlay
            downloads = dict(sources.runtime_downloads())
            self.enterContext(patch.object(image, "DEVICE_TREES", (*image.DEVICE_TREES, overlay)))
            self.enterContext(patch.object(sources, "runtime_downloads", return_value=downloads))
            # A stale cache entry must never replace a missing Prepare pin.
            (root / name).parent.mkdir(parents=True)
            (root / name).write_bytes(b"old overlay")
            with self.assertRaisesRegex(ValueError, "new-panel"):
                builder.preflight(root, root, root / "pi.img", 32_000_000_000)
            downloads[name] = ("https://example.org/new-panel.dtbo", "a" * 64)
            with patch.object(sources, "fetch") as fetch:
                sources.firmware(root)
                fetch.assert_any_call(root / name, *downloads[name])
                self.assertEqual(fetch.call_count, len(image.DEVICE_TREES))

    def test_mesa_staging_follows_prepare_archive(self):
        from tools.imager_prepare import sources
        from tools.installer.toolchain import metal_build

        name = "mesa-next.tar.xz"
        pin = ("https://example.org/" + name, "b" * 64)
        with patch.object(sources, "runtime_downloads", return_value={name: pin}), \
                patch.object(sources, "fetch", side_effect=lambda path, *_: path) as fetch, \
                patch.object(Path, "symlink_to"):
            env = metal_build.stage_graphics(Path("cache"), Path("inputs"))
            fetch.assert_called_once_with(Path("cache") / name, *pin)
            self.assertEqual(env["PECTIN_MESA_ARCHIVE"], name)
            self.assertEqual(env["PECTIN_MESA_SHA256"], pin[1])

    @unittest.skipUnless(sys.platform == "linux", "requires Linux executable lookup")
    def test_linux_existing_tools_add_only_the_driver_linker(self):
        from tools.installer.core import workspace
        from tools.installer.toolchain import linux_build as linux

        work = Path(self.enterContext(tempfile.TemporaryDirectory()))
        tools = work / "tools"
        args = Namespace(toolchain=tools, packages=work / "packages", cache=work / "cache")
        old = tools / "usr/lib/llvm-18/bin"
        old.mkdir(parents=True)
        (tools / "pectin.sha256").write_text(linux.fingerprint())
        (tools / "liblzfse.so").touch()
        for name in ("ld.lld", "ld64.lld"):
            (old / name).write_text("#!/bin/sh\nexit 1\n")
            (old / name).chmod(0o755)

        def extract(lock, stage, cache):
            self.assertEqual((lock, cache), (linux.DRIVER_PACKAGES, args.packages))
            elf = stage / "usr/lib/llvm-20/bin/ld.lld"
            elf.parent.mkdir(parents=True)
            elf.write_text('#!/bin/sh\ntest "$*" = "-m aarch64elf --enable-non-contiguous-regions --version"\n')
            elf.chmod(0o755)

        with linux.environment(tools), self.assertRaisesRegex(ValueError, "driver linker"):
            linux.verify_driver_linker(tools)
        with patch.object(linux, "check_host"), patch.object(workspace, "check_space"), \
             patch.object(linux, "verify_tools", side_effect=linux.verify_driver_linker), \
             patch.object(linux, "extract_packages", side_effect=extract) as install:
            for _ in range(2):
                with workspace.compiler(args, work):
                    self.assertEqual(linux.shutil.which("ld64.lld"), str(old / "ld64.lld"))
            install.assert_called_once()
        linux.check_lock(tools)

    def test_linux_interrupted_linker_upgrade_preserves_tools(self):
        from tools.installer.toolchain import linux_build as linux

        work = Path(self.enterContext(tempfile.TemporaryDirectory()))
        tools = work / "tools"
        tools.mkdir()
        marker = tools / "pectin.sha256"
        marker.write_text(linux.fingerprint())
        (tools / "liblzfse.so").touch()
        with patch.object(linux, "check_host"), patch.object(linux.workspace, "check_space"), \
             patch.object(linux, "extract_packages", side_effect=ValueError("Checksum mismatch")), \
             self.assertRaisesRegex(ValueError, "Checksum mismatch"):
            linux.setup(tools, work / "packages")
        linux.check_lock(tools)
        self.assertFalse(linux.driver_root(tools).exists())

    @unittest.skipUnless(sys.platform == "linux", "requires the Linux driver launcher")
    def test_linux_driver_compiler_preserves_optimization_policy(self):
        from tools.installer.native import launchers
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            recorder = folder / "record arguments"
            recorder.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            recorder.chmod(0o755)
            with patch.object(launchers, "executable", return_value=str(recorder)):
                launchers.linux_driver_compiler(folder)
            target = "--target=aarch64-none-elf"
            for flags, extra in (([target, "-O2", "-Os"], ["-Oz"]), ([target, "-Oz"], []),
                                 ([target, "-O2"], []), ([target, "-Os", "-O2"], []),
                                 (["-Os"], []), (["--target=x86_64-linux-gnu", "-Os"], [])):
                with self.subTest(flags=flags):
                    args = [*flags, "-c", "a driver.cpp", "-o", "a driver.o"]
                    actual = subprocess.check_output([folder / "clang++", *args], text=True)
                    self.assertEqual(actual.splitlines(), args + extra)

    def test_firmware_delegates_patch_order_to_checkout(self):
        from tools.installer.toolchain import source_build
        work = Path(self.enterContext(tempfile.TemporaryDirectory()))
        root = work / "checkout"
        recipe = root / "third_party/tf-a"
        recipe.mkdir(parents=True)
        (root / "Makefile").write_text("timebase: ; bash third_party/tf-a/build.sh")
        (recipe / "build.sh").write_text("patch -p1 < extra.patch")
        (recipe / "extra.patch").write_bytes(b"additional patch")
        env = {"PECTIN_INPUTS": "inputs"}
        self.enterContext(patch.object(source_build.payload, "PROJECT", root))
        self.enterContext(patch.object(source_build.sources, "tf_a"))
        self.enterContext(patch.object(source_build, "firmware_tools", return_value=env))
        # Stop at Make. The worker must stage the whole recipe and let a
        # failure in that target abort the build before objcopy or publication.
        with patch.object(subprocess, "run", side_effect=subprocess.CalledProcessError(1, "make")) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                source_build.firmware(work / "inputs", work, work / "result.bin", "aarch64-elf-")
        run.assert_called_once_with(["make", "timebase"], env=env, cwd=work, check=True)
        for name in ("Makefile", "third_party/tf-a/build.sh", "third_party/tf-a/extra.patch"):
            self.assertEqual((work / name).read_bytes(), (root / name).read_bytes())
        self.assertFalse((work / "result.bin").exists())

    def test_native_mac_uses_checkout_graphics_target(self):
        from tools.installer.toolchain import macos_build
        with tempfile.TemporaryDirectory() as tmp, patch.object(macos_build.platform, "machine", return_value="arm64"), \
                patch.object(macos_build.metal_build, "stage_graphics"), \
                patch.object(macos_build.metal_build, "llvm_bottle", side_effect=AssertionError("unexpected download")), \
                patch.object(macos_build.metal_build, "verify_darwin_link") as verify, \
                patch.object(subprocess, "run") as run:
            work = Path(tmp)
            macos_build.build_metal(work / "cache", work, work / "runtime")
            self.assertEqual(run.call_args.args[0][:2], ["/usr/bin/make", "graphics"])
            self.assertEqual(run.call_args.kwargs["cwd"], self.tree)
            verify.assert_called_once()

    def test_image_does_not_depend_on_update_archive(self):
        from tools.installer.core import reference, update, workspace
        from tools.installer.toolchain import source_build
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        work = root / "scratch"
        work.mkdir()
        args = Namespace(cache=root, output=root / "pi.img.xz", ipsw=None)
        (root / "pi.update.tar.gz").write_bytes(b"existing update")
        self.enterContext(patch.object(workspace, "compiler", return_value=nullcontext(("prefix", None, None))))
        self.enterContext(patch.object(reference, "previous_manifest", side_effect=AssertionError("baseline read")))
        self.enterContext(patch.object(update, "write_archive", side_effect=AssertionError("update written")))
        self.enterContext(patch.object(update, "verify", side_effect=AssertionError("update read")))
        self.enterContext(patch.object(source_build, "firmware",
                                       side_effect=lambda c, w, p, prefix: p.write_bytes(b"firmware")))
        self.enterContext(patch.object(source_build, "assemble", return_value=({"kernel": b"new"}, {})))
        files, stub = workspace.image_inputs(args, work)
        self.assertEqual(stub.parent, work)
        self.assertFalse(list(root.glob("*.bin*")))
        self.assertEqual(files, {"kernel": b"new"})
        self.assertEqual(stub.read_bytes(), b"firmware")
        self.assertEqual((root / "pi.update.tar.gz").read_bytes(), b"existing update")

    def test_update_rejects_changed_resources_before_build(self):
        from tools.installer import worker
        with tempfile.TemporaryDirectory() as tmp, patch.object(worker, "media", side_effect=AssertionError("IPSW")):
            with self.assertRaisesRegex(ValueError, "Metal resources"):
                worker.run(dict(action="build-update", cache=tmp, work_dir=tmp, output=str(Path(tmp) / "pi.tar.gz")))

    def test_boot_cache_distinguishes_the_additional_mac_input(self):
        from tools.installer.core import components
        from tools.imager_prepare import restore
        from unittest.mock import Mock
        self.assertIn("MacKernelCache", components.MEMBERS)
        self.assertNotEqual(components.BOOT_CACHE, "boot.zip")
        archive = Mock()
        manifest = {key: {"Info": {"Path": key}} for key in components.MEMBERS}
        sizes = {components.MANIFEST: 1, "MacKernelCache": 32_576_352}
        archive.getinfo.side_effect = lambda name: Namespace(file_size=sizes.get(name, 1))
        archive.namelist.return_value = list(sizes)
        with patch.object(restore, "identity", return_value=manifest):
            self.assertEqual(components.read_manifest(archive)[1], manifest)
            sizes["MacKernelCache"] += 1
            with self.assertRaisesRegex(ValueError, "Mac17,7"):
                components.read_manifest(archive)
            del manifest["MacKernelCache"]
            with self.assertRaisesRegex(ValueError, "disagree"):
                components.read_manifest(archive)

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

    def test_archive_uses_reviewed_notices_even_if_checkout_changed(self):
        from tools.installer.core import payload, reference, update
        previous = reference.previous_manifest()
        files = {"PREVIOUS.sha256": previous}
        with patch.object(update, "read_archive", return_value=files), \
                patch.object(update, "check_pair", side_effect=ValueError("stop here")) as check, \
                self.assertRaisesRegex(ValueError, "stop here"):
            update.verify(None)
        check.assert_called_once_with(files, notices_sha256=payload.parse_checksums(previous)[payload.NOTICES])

    def test_apfs_installs_metal_and_links_bundle_executable(self):
        from tools.installer.core import payload
        from tools.installer.filesystem import volume_tools, volumes
        cache = settings.paths()["cache"]
        if not volume_tools.cached(cache):
            self.skipTest("no local filesystem modules")
        with tempfile.TemporaryDirectory() as tmp:
            fs = volume_tools.filesystem(cache, Path(tmp).resolve(), offline=True).files
            system = Namespace(lookup=lambda path: path)
            template = fs.File(fs.IFDIR | 0o755)
            for name in volumes.SETTINGS:
                (fs.TreePath(template) / name).parent.mkdir(parents=True, exist_ok=True)
            files = volumes.files_to_install({name: name.encode() for name in payload.FILES})
            with patch.object(fs, "load", return_value=template):
                data = fs.TreePath(volumes.populate(fs, system, files))
            self.assertEqual((data / volumes.DRIVER).read_bytes(), payload.DRIVER.encode())
            link = (data / payload.DRIVER).file()
            self.assertEqual(link.mode & fs.IFMT, fs.IFLNK)
            self.assertEqual(link.xattrs[volumes.SYMLINK], (6, ("/" + volumes.DRIVER).encode() + b"\0"))
            for name in (payload.INFO, payload.NOTICES, payload.RESOURCES):
                self.assertEqual((data / name).read_bytes(), name.encode())
            self.assertFalse((data / volumes.MANAGER_DESKTOP).exists())

    def test_manager_desktop_shortcut_for_setup_and_personalised_images(self):
        import plistlib
        import secrets
        from pectin_imager import account
        from tools.installer.filesystem import account as home, manager, volume_tools, volumes

        cache = settings.paths()["cache"]
        if not volume_tools.cached(cache):
            self.skipTest("no local filesystem modules")
        with tempfile.TemporaryDirectory() as tmp:
            fs = volume_tools.filesystem(cache, Path(tmp).resolve(), offline=True).files
            system = Namespace(lookup=lambda path: path)
            secret = secrets.token_hex()
            for user in (None, account.prepare("piuser", secret, secret, False)):
                template = fs.TreePath(fs.File(fs.IFDIR | 0o755))
                for name in (*volumes.SETTINGS, volumes.MANAGER_DESKTOP, "Users/piuser", home.DB + "/users/user"):
                    (template / name).parent.mkdir(parents=True, exist_ok=True)
                (template / home.DB / "groups").mkdir()
                for group in ("admin", "staff"):
                    (template / home.DB / "groups" / (group + ".plist")).write_bytes(plistlib.dumps({}))
                with patch.object(fs, "load", return_value=template.file()):
                    data = fs.TreePath(volumes.populate(fs, system, {manager.EXECUTABLE: b"app"}, user))
                self.assertEqual((data / manager.EXECUTABLE).read_bytes(), b"app")
                self.assertEqual((data / "Users/piuser").exists(), bool(user))
                expected = [("Library/User Template/Non_localized", 0, 0)]
                if user:
                    expected.append(("Users/piuser", 501, 20))
                for root, uid, gid in expected:
                    link = (data / root / "Desktop/Pectin Manager.app").file()
                    self.assertEqual((link.mode, link.uid, link.gid), (fs.IFLNK | 0o755, uid, gid))
                    self.assertEqual(link.xattrs[volumes.SYMLINK], (6, b"/Applications/PectinManager.app\0"))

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
        from test_flash import SIZE, fixture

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
            receipt = built_image(output, SIZE, digest)
            self.assertEqual(receipt.file_sha256, sha256(output.read_bytes()).hexdigest())
            self.assertEqual(receipt.raw_sha256, digest)
            receipt.recheck()

    def test_sparse_export_writes_a_complete_image_and_rejects_bad_hash(self):
        from tools.installer.core import artifact
        from tools.installer.filesystem import disk_image
        from test_flash import SIZE, fixture

        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp).resolve()
            _, data = fixture(self, folder)
            original = folder / "source.img"
            original.write_bytes(data)
            output = folder / "test.img"
            with patch.multiple(disk_image.layout, MIN_DRIVE=SIZE, BOOT=1 << 20, ISC_SIZE=1 << 20):
                digest = disk_image.export(original, output, 1)
            self.assertEqual(sha256(output.read_bytes()).hexdigest(), digest)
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
            with patch.object(metal_cache.payload, "PROJECT", root):
                before = metal_cache.cache_key()
                for name in ("Makefile", "tools/prepare/sources.py", "graphics/shader.m", "drivers/gpu/jobs.h", "third_party/windows/msys2.json",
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
            files = {name: name.encode() for name in metal_cache.payload.FILES}
            self.assertFalse(slot.restore(folder / "first"))
            slot.publish(files)
            runtime = folder / "restored"
            self.assertTrue(slot.restore(runtime))
            verify.assert_called_once_with(runtime)
            self.assertFalse((runtime / metal_cache.payload.KERNEL).exists())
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
        from tools.installer.core import payload, storage
        from tools.installer.toolchain import metal_cache, source_build as compiler

        def metal(cache, work, runtime):
            for name in metal_cache.MEMBERS:
                path = runtime / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(name.encode())

        def kernel(inputs, runtime):
            path = runtime / payload.KERNEL
            path.parent.mkdir()
            path.write_bytes(b"test kernel")
            return []

        root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        args = Namespace(cache=root / "downloads", compiled=root / "compiled")
        self.enterContext(storage.using(args))
        (args.cache / compiler.components.BOOT_CACHE).touch()
        self.enterContext(patch.object(compiler.components, "unpack", side_effect=lambda a, b, p: p.mkdir(parents=True)))
        self.enterContext(patch.object(compiler.sources, "radio", return_value=[]))
        self.enterContext(patch.object(metal_cache, "cache_key", return_value="fixture"))
        verifier = self.enterContext(patch.object(metal_cache, "verify"))
        kernels = self.enterContext(patch.object(compiler.cross_build, "compile_kernel", side_effect=kernel))
        self.enterContext(patch.object(compiler.cross_build, "check_image"))
        self.enterContext(patch.object(payload, "check_pair", return_value={}))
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
        from tools.installer.core import update, payload
        packages = sorted(settings.HOME.glob("*/*.update.tar.gz"))
        if not packages:
            self.skipTest("no local builds")
        for path in packages:
            with self.subTest(file=path.name):
                self.assertTrue(set(payload.FILES).issubset(update.verify(path)))
