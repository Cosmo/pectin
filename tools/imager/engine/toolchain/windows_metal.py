"""Compile the Windows shader generator and the Darwin Metal bundle separately."""
import os
import shutil
import subprocess
import sys

from tools.imager_prepare import sources
from graphics.metal.adhoc import sign_slices
from tools.installer.core import payload
from tools.installer.toolchain import metal_build, windows_sdk


def unpack_mesa(cache, tree):
    sources.graphics(cache)
    mesa = tree / "build/graphics/mesa"
    mesa.mkdir(parents=True)
    # The pinned tarball's symlinks are CI, editor and Android-only paths.
    # Exclude those instead of requesting Windows symlink privileges.
    skip = (".github", ".gitlab-ci", "CLAUDE.md", "GEMINI.md", "bin/ci/pipeline_message.py",
            "include/android_stub/sync/sync.h", "src/compiler/isaspec/README.rst", ".clang-format")
    subprocess.run(["tar.exe", "-xf", cache / "mesa-26.3.2.tar.xz", "--strip-components", "1",
                    "-C", mesa, *("--exclude=" + name for name in skip)], check=True)
    for name in ("render", "register-pressure", "byte-dot", "snorm8", "rgb9e5", "unread-attributes"):
        patch = tree / "third_party/mesa/patches" / (name + ".patch")
        subprocess.run(["git.exe", "apply", "--whitespace=nowarn", "-p1", patch],
                       cwd=mesa, env=dict(os.environ, GIT_CEILING_DIRECTORIES=str(mesa.parent)), check=True)
    return mesa


def cross_file(sdk, include):
    # Meson detects the linker before reading c_link_args. Give the driver
    # an explicit Darwin target even for the initial compiler probes.
    flags = ["--target=arm64-apple-macos15.0", "-isysroot", sdk.as_posix(),
             "--start-no-unused-arguments", "-fuse-ld=lld", "--end-no-unused-arguments"]
    content = ["[binaries]", "ar = 'llvm-ar'", "pkg-config = 'unavailable-pkg-config'"]
    for lang in ("c", "cpp", "objc"):
        compiler = "clang++" if lang == "cpp" else "clang"
        content.append(f"{lang} = {[compiler, *flags]!r}")
    content.append("[built-in options]")
    for lang in ("c", "cpp", "objc"):
        content.append(f"{lang}_args = {['-I' + include.as_posix()]!r}")
    content += ["[host_machine]", "system = 'darwin'", "cpu_family = 'aarch64'",
                "cpu = 'arm64'", "endian = 'little'"]
    return "\n".join(content) + "\n"


def mesa_build(tree, mesa, sdk, *, host):
    deps = tree / "third_party/mesa"
    include = deps / "compat/include"
    options = (deps / "options.txt").read_text().split()
    targets = (deps / "targets.txt").read_text().split()
    folder = mesa.parent / ("host" if host else "out")
    folder.mkdir()
    build = folder / "mesa-build"
    env = dict(os.environ, CC="clang", CXX="clang++", CC_FOR_BUILD="clang", CXX_FOR_BUILD="clang++")
    if host:
        env["CFLAGS"] = env["CXXFLAGS"] = "-idirafter " + include.as_posix()
        # Only the debug state is needed from the aggregate. Its other
        # objects use DRM ioctls that do not exist on Windows.
        targets[0] = "src/broadcom/libbroadcom_v3d.a.p/common_v3d_debug.c.obj"
    else:
        config = folder / "darwin.ini"
        config.write_text(cross_file(sdk, include), encoding="utf-8")
        options.extend(["--cross-file", config])
    subprocess.run(["meson", "setup", "mesa-build", mesa, "--wrap-mode=nodownload", *options],
                   cwd=folder, env=env, check=True)
    subprocess.run(["ninja", "-C", "mesa-build", "-j8", *targets], cwd=folder, env=env, check=True)
    paths = [include, *(mesa / x for x in ("include", "src", "src/broadcom", "src/broadcom/cle",
             "src/compiler/nir", "src/gallium/include", "src/mesa")),
             *(build / x for x in ("src", "src/broadcom", "src/broadcom/cle", "src/compiler", "src/compiler/nir"))]
    (folder / "mesa.flags").write_text(" ".join("-I" + p.as_posix() for p in paths), newline="\n")
    if host:
        (folder / "bin").mkdir()
        libs = [(build / name).as_posix() for name in targets]
        (folder / "mesa.libs").write_text(" ".join(libs) + " -lexpat -lz -lsynchronization -pthread\n", newline="\n")
    else:
        (folder / "lib").mkdir()
        # Match third_party/mesa/build.sh without unpacking or losing duplicate member names.
        objects = ["src/broadcom/libbroadcom_v3d.a.p/" + name + ".c.o" for name in
                   ("clif_clif_dump", "common_v3d_device_info", "common_v3d_debug", "common_v3d_util")]
        subprocess.run(["llvm-ar", "--format=darwin", "qcsL", folder / "lib/libpectin_mesa.a",
                        *targets[1:], *objects], cwd=build, check=True)


def build(cache, work, runtime):
    tree = work / "source"
    metal_build.stage_sources(tree)
    print("Extracting the verified macOS SDK and target libraries", flush=True)
    sdk = work / "sdk"
    archive = sources.fetch(cache / "082-41241.pkg", metal_build.SDK_URL, metal_build.SDK_SHA)
    windows_sdk.expand_sdk(archive, sdk)
    subprocess.run(["tar.exe", "-xzf", metal_build.llvm_bottle(cache), "llvm/23.1.7/include/*",
                    "llvm/23.1.7/lib/libLLVM*.a", "llvm/23.1.7/lib/clang/23/lib/darwin/libclang_rt.osx.a"],
                   cwd=work, check=True)
    print("Preparing Mesa for Windows shader generation and Darwin ARM64", flush=True)
    mesa = unpack_mesa(cache, tree)
    mesa_build(tree, mesa, sdk, host=True)
    mesa_build(tree, mesa, sdk, host=False)
    env = dict(os.environ, PECTIN_INPUTS=cache.as_posix(), PECTIN_OUTPUT=runtime.as_posix(),
               SDKROOT=sdk.as_posix(), PECTIN_DARWIN_LLVM=(work / "llvm/23.1.7").as_posix(),
               PECTIN_GRAPHICS_DIAGNOSTICS="0")
    subprocess.run([shutil.which("bash.exe"), "--noprofile", "--norc", "imager-native/graphics.sh"],
                   env=env, cwd=tree, check=True)
    subprocess.run([sys.executable, "-B", "imager-native/metal.py"], env=env, cwd=tree, check=True)
    binary = runtime / payload.DRIVER
    metal_build.verify_darwin_link(binary)
    sign_slices(binary.read_bytes(), (runtime / payload.INFO).read_bytes(),
                (runtime / payload.RESOURCES).read_bytes(), reference=True)
