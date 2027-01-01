"""Share verified Metal inputs and Darwin checks across hosts. Build Mesa on Linux."""
import json
import lzma
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

from graphics.metal.adhoc import sign_slices
from tools.imager_prepare import sources
from tools.installer.core import payload
from tools.installer.core.components import require

# Apple software update catalog 082-41241, Command Line Tools 16.4.
SDK_URL = ("https://swcdn.apple.com/content/downloads/52/01/082-41241-A_0747ZN8FHV/"
           "dectd075r63pppkkzsb75qk61s0lfee22j/CLTools_macOSNMOS_SDK.pkg")
SDK_SHA = "ba3453d62b3d2babf67f3a4a44e8073d6555c85f114856f4390a1f53bd76e24a"
# Homebrew core/llvm 23.1.7, arm64_sequoia. Only target headers and static
# archives are used. No tooling from this target bottle runs on the host.
LLVM_SHA = "47fb0cac14656908de024d58ea254894aef0415a15b2c3f70c6475764a029e8a"


def llvm_token():
    url = "https://ghcr.io/token?service=ghcr.io&scope=repository:homebrew/core/llvm:pull"
    try:
        response = subprocess.check_output([*sources.curl_command(), "--silent", "--max-time", "20",
                                            "--max-filesize", "65536", url])
    except subprocess.CalledProcessError as error:
        if error.returncode == 60:
            raise ValueError("Cannot verify the TLS certificate for ghcr.io. "
                             "Check the system trust store and HTTPS proxy settings.") from None
        raise ValueError(f"Cannot request the LLVM download token from ghcr.io (curl {error.returncode}).") from None
    try:
        token = json.loads(response)["token"]
    except (ValueError, KeyError, TypeError):
        token = None
    if not isinstance(token, str) or not token or not token.isascii() or not token.isprintable() or " " in token:
        raise ValueError("Invalid LLVM download token from ghcr.io.")
    return token


def llvm_bottle(cache):
    path = cache / "llvm-arm64.tar.gz"
    if path.is_file() and sources.digest(path) == LLVM_SHA:
        return path
    print("Requesting LLVM download token from ghcr.io", flush=True)
    return sources.fetch(path, "https://ghcr.io/v2/homebrew/core/llvm/blobs/sha256:" + LLVM_SHA,
                         LLVM_SHA, headers=["Authorization: Bearer " + llvm_token()])


def sdk_payload(stream):
    """Read the pinned SDK one PBZX chunk at a time, including on Windows."""
    block = 16 << 20
    if stream.read(12) != struct.pack(">4sQ", b"pbzx", block):
        raise ValueError("Expected the macOS SDK PBZX payload")
    while header := stream.read(16):
        if len(header) != 16:
            raise ValueError("Truncated SDK chunk header")
        size, length = struct.unpack(">QQ", header)
        if not 0 < size <= block or not 0 < length <= block:
            raise ValueError("Invalid SDK chunk")
        data = stream.read(length)
        if len(data) != length:
            raise ValueError("Truncated SDK chunk")
        if data.startswith(b"\xfd7zXZ"):
            decoder = lzma.LZMADecompressor(format=lzma.FORMAT_XZ)
            data = decoder.decompress(data, max_length=size + 1)
            if not decoder.eof or decoder.unused_data:
                raise ValueError("Bad SDK XZ stream")
        if len(data) != size:
            raise ValueError("Truncated SDK chunk")
        yield data


def sdk_chunks(archive, tar):
    # Read just the PBZX payload of the pinned XAR, never run package scripts.
    with subprocess.Popen([tar, "-xOf", archive, "Payload"], stdout=subprocess.PIPE) as process:
        with process.stdout:
            yield from sdk_payload(process.stdout)
        if process.wait():
            raise ValueError("Unable to read the macOS SDK payload")


def unpack_sdk(archive, work):
    with subprocess.Popen(["bsdtar", "-xf", "-", "-C", work], stdin=subprocess.PIPE) as tar:
        with tar.stdin:
            for data in sdk_chunks(archive, "bsdtar"):
                tar.stdin.write(data)
        if tar.wait():
            raise ValueError("Unable to extract the macOS SDK")
    return work / "Library/Developer/CommandLineTools/SDKs/MacOSX15.5.sdk"


SOURCE_TREES = ("graphics", "media/hevc", "third_party/mesa", "third_party/licenses",
                "kernel/runtime", "drivers", "platform/bcm2712")


def stage_sources(tree):
    tree.mkdir()
    shutil.copytree(Path(__file__).resolve().parents[1] / "native", tree / "imager-native",
                    ignore=shutil.ignore_patterns("__pycache__"))
    shutil.copyfile(payload.PROJECT / "LICENSE", tree / "LICENSE")
    for name in SOURCE_TREES:
        shutil.copytree(payload.PROJECT / name, tree / name,
                        ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))


def verify_darwin_link(binary, env=None):
    """Check the expected Darwin frameworks and sole exported principal class."""
    frameworks = ("CoreFoundation", "Foundation", "IOSurface", "Metal", "IOKit")
    libraries = ["libobjc.A.dylib", *frameworks, "libexpat.1.dylib", "libz.1.dylib",
                 "libc++.1.dylib", "libSystem.B.dylib"]
    for arch in ("arm64", "arm64e"):
        def inspect(path, flag):
            return subprocess.check_output(["llvm-objdump", "--macho", "--arch=" + arch, flag, path],
                                           text=True, env=env).splitlines()[1:]

        deps = [line.split()[0] for line in inspect(binary, "--dylibs-used") if line.strip()]
        require([Path(name).name for name in deps] == libraries and
                all(name.startswith(("/usr/lib/", "/System/Library/Frameworks/")) for name in deps),
                f"Unexpected {arch} dependencies")
        exports = [s.split()[1:] for s in inspect(binary, "--exports-trie") if s.startswith("0x")]
        require(exports == [["_OBJC_CLASS_$_PectinV3DDevice"]], f"Unexpected {arch} exports")


def stage_graphics(cache, inputs):
    """Link only the selected Mesa archive and WebKit headers into the job."""
    mesa, sha = sources.graphics(cache)
    for path in (mesa, cache / "webkit"):
        (inputs / path.name).symlink_to(path)
    return {"PECTIN_MESA_ARCHIVE": mesa.name, "PECTIN_MESA_SHA256": sha}


def build(cache, work, runtime):
    cache = cache.resolve()
    bindir = subprocess.check_output(["llvm-config", "--bindir"], text=True).strip()
    env = dict(os.environ, PATH=bindir + os.pathsep + os.environ["PATH"])
    for tool in ("llvm-lipo", "llvm-ar", "llvm-objdump", "clang++", "ld64.lld", "bsdtar", "meson", "ninja", "pkg-config"):
        if not shutil.which(tool, path=env["PATH"]):
            raise ValueError(f"Missing Linux graphics build tool: {tool}")
    subprocess.run(["pkg-config", "--atleast-version=2.4.109", "libdrm"], check=True)
    tree = work / "source"
    stage_sources(tree)
    archive = sources.fetch(cache / "082-41241.pkg", SDK_URL, SDK_SHA)
    bottle = llvm_bottle(cache)
    sdk = unpack_sdk(archive, work)
    subprocess.run(["tar", "-xzf", bottle, "-C", work, "--wildcards", "llvm/23.1.7/include/*",
                    "llvm/23.1.7/lib/libLLVM*.a", "llvm/23.1.7/lib/clang/23/lib/darwin/libclang_rt.osx.a"],
                   check=True)
    inputs = work / "inputs"
    env.update(stage_graphics(cache, inputs))
    env.update(PECTIN_INPUTS=str(inputs), PECTIN_OUTPUT=str(runtime), SDKROOT=str(sdk),
               PECTIN_DARWIN_LLVM=str(work / "llvm/23.1.7"), PECTIN_GRAPHICS_DIAGNOSTICS="0")
    for key in ("PECTIN_CLANG", "PECTIN_LD64_LLD", "LLVM_CONFIG"):
        env.pop(key, None)
    for cmd in (["bash", "imager-native/mesa.sh", "host"],
                ["bash", "imager-native/mesa.sh"], ["bash", "imager-native/graphics.sh"],
                [sys.executable, "-B", "imager-native/metal.py"]):
        subprocess.run(cmd, cwd=tree, env=env, check=True)
    binary = runtime / payload.DRIVER
    verify_darwin_link(binary, env)
    sign_slices(binary.read_bytes(), (runtime / payload.INFO).read_bytes(),
                (runtime / payload.RESOURCES).read_bytes(), reference=True)
