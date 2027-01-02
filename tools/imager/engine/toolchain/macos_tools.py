"""Host-only tools for building Pi updates on Intel and Apple silicon Macs."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

from tools.imager_prepare import sources
from tools.installer.core import payload, workspace
from tools.installer.core.components import require

LOCK = payload.PROJECT / "third_party/macos"
PACKAGES = LOCK / "osx-64.json"
WHEELS = LOCK / "requirements.txt"
CONDA = "https://conda.anaconda.org/conda-forge/"
MAMBA = "osx-64/micromamba-2.10.0-1.tar.bz2"
MAMBA_SHA = "535116f6c9ef426f43ca9500615954951fc6f0664f98d43f0d20bc02d6ee8acf"
ARM = "arm-gnu-toolchain-13.3.rel1-darwin-x86_64-aarch64-none-elf.tar.xz"
ARM_URL = "https://developer.arm.com/-/media/Files/downloads/gnu/13.3.rel1/binrel/" + ARM
ARM_SHA = "4a373cdc735d7586225bbe2ad1c5004ec06e78c92624696efb817d83abc11714"
PREFIX = "aarch64-elf-"
SYSTEM = "/usr/bin:/bin:/usr/sbin:/sbin"
HOMEBREW = Path("/opt/homebrew")
FORMULAS = {
    "python@3.13": "opt/python@3.13/bin/python3.13", "llvm": "opt/llvm/bin/clang",
    "lld": "opt/lld/bin/ld64.lld", "make": "bin/gmake", "xz": "bin/xz",
    "aarch64-elf-gcc": "bin/aarch64-elf-gcc", "aarch64-elf-binutils": "bin/aarch64-elf-objcopy",
}


def fingerprint():
    if platform.machine() == "arm64":
        digest = hashlib.sha256(json.dumps(FORMULAS, sort_keys=True).encode())
        digest.update(WHEELS.read_bytes().replace(b"\r\n", b"\n"))
        return digest.hexdigest()
    digest = hashlib.sha256((platform.machine() + ARM_SHA + MAMBA_SHA).encode())
    for path in (PACKAGES, WHEELS):
        digest.update(path.read_bytes().replace(b"\r\n", b"\n"))
    return digest.hexdigest()


def check_host():
    host = platform.machine()
    require(sys.platform == "darwin" and host in ("arm64", "x86_64"), "Expected an Intel or Apple silicon Mac")
    if host == "x86_64":
        translated = subprocess.check_output(["/usr/sbin/sysctl", "-in", "sysctl.proc_translated"], text=True)
        require(translated.strip() != "1", "Use a native arm64 shell and Python on Apple silicon")
    subprocess.run(["/usr/bin/xcrun", "--sdk", "macosx", "--show-sdk-path"], check=True)


def install_intel(folder, cache):
    """Consume verified local archives offline, without a solver or global Conda activation."""
    def package(item):
        name, sha = item
        return sources.fetch(cache / Path(name).name, CONDA + name, sha)

    archive = package((MAMBA, MAMBA_SHA))
    with tempfile.TemporaryDirectory(dir=folder) as scratch:
        root = Path(scratch)
        subprocess.run(["/usr/bin/tar", "-xjf", archive, "-C", root, "bin/micromamba"], check=True)
        entries = json.loads(PACKAGES.read_text()).items()
        with ThreadPoolExecutor(max_workers=3) as pool:
            files = list(pool.map(package, entries))
        explicit = root / "explicit.txt"
        explicit.write_text("@EXPLICIT\n" + "".join(path.as_uri() + "\n" for path in files))
        subprocess.run([root / "bin/micromamba", "create", "--no-rc", "--offline",
                        "-y", "-q", "-p", folder / "env", "-f", explicit], check=True,
                       env=dict(os.environ, MAMBA_ROOT_PREFIX=str(root / "mamba"), PATH=SYSTEM))

    archive = sources.fetch(cache / ARM, ARM_URL, ARM_SHA)
    arm = folder / "arm"
    arm.mkdir()
    subprocess.run(["/usr/bin/tar", "-xJf", archive, "-C", arm, "--strip-components", "1"], check=True)
    for name in ("cc1", "lto1"):
        relocate_compiler(arm / "libexec/gcc/aarch64-none-elf/13.3.1" / name, folder / "env/lib/libzstd.1.dylib")
    for tool in ("gcc", "ld", "ar", "as", "nm", "objdump", "objcopy"):
        (folder / "bin" / (PREFIX + tool)).symlink_to(arm / "bin" / ("aarch64-none-elf-" + tool))
    (folder / "bin/gmake").symlink_to(folder / "env/bin/make")
    return folder / "env/bin/python3"


def relocate_compiler(compiler, target):
    # Both GCC's C frontend and TF-A's link-time optimizer expect Intel
    # Homebrew's zstd. Seal and verify only these private build-host copies.
    def libraries():
        lines = subprocess.check_output(["/usr/bin/otool", "-L", compiler], text=True).splitlines()
        return [line.strip().split(" (", 1)[0] for line in lines[1:]]

    original = "/usr/local/opt/zstd/lib/libzstd.1.dylib"
    require(target.is_file() and not compiler.is_symlink() and original in libraries(),
            "Unexpected Arm compiler zstd linkage")
    relative = "@loader_path/" + os.path.relpath(target, compiler.parent)
    subprocess.run(["/usr/bin/install_name_tool", "-change", original, relative, compiler], check=True)
    linked = libraries()
    require(relative in linked and original not in linked, "Arm compiler zstd relocation failed")
    subprocess.run(["/usr/bin/codesign", "-f", "-s", "-", "--timestamp=none", compiler], check=True)
    subprocess.run(["/usr/bin/codesign", "--verify", "--strict", compiler], check=True)


def install_arm(folder, cache):
    """Use the same Homebrew tool names as Pectin Setup on Apple silicon."""
    brew = HOMEBREW / "bin/brew"
    require(brew.is_file(), "Install native Homebrew in /opt/homebrew first")
    missing = [key for key, path in FORMULAS.items() if not (HOMEBREW / path).is_file()]
    if missing:
        subprocess.run([brew, "install", *missing], check=True,
                       env=dict(os.environ, HOMEBREW_NO_AUTO_UPDATE="1", HOMEBREW_NO_INSTALL_CLEANUP="1",
                                HOMEBREW_CACHE=str(cache / "brew")))
    for path in FORMULAS.values():
        binary = HOMEBREW / path
        require(binary.is_file() and binary.resolve().is_relative_to(HOMEBREW),
                f"Check the native Homebrew installation for {binary}")
    return HOMEBREW / FORMULAS["python@3.13"]


@contextmanager
def environment(folder):
    dirs = [folder / "venv/bin", folder / "bin", folder / "env/bin"]
    if platform.machine() == "arm64":
        dirs.extend(("/opt/homebrew/opt/llvm/bin", "/opt/homebrew/opt/lld/bin", "/opt/homebrew/bin"))
    clear = ("CC", "CXX", "CFLAGS", "CXXFLAGS", "LDFLAGS", "BASH_ENV", "SDKROOT",
             "PYTHONPATH", "PYTHONHOME", "LLVM_CONFIG", "PECTIN_CLANG", "PECTIN_LD64_LLD")
    before = {key: os.environ.get(key) for key in (*clear, "PATH", "PYTHONNOUSERSITE")}
    try:
        for name in clear:
            os.environ.pop(name, None)
        os.environ.update(PATH=os.pathsep.join(map(str, [*dirs, SYSTEM])), PYTHONNOUSERSITE="1")
        yield
    finally:
        for key, value in before.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


def verify(folder):
    names = ("python3", "clang", "clang++", "ld.lld", "ld64.lld", "llvm-nm", "llvm-objcopy", "llvm-objdump",
             "gmake", "meson", "ninja", "xz", *(PREFIX + name for name in
             ("gcc", "ld", "ar", "as", "nm", "objdump", "objcopy")))
    allowed = [folder] + ([HOMEBREW] if platform.machine() == "arm64" else [])
    for name in names:
        path = shutil.which(name)
        require(path and any(Path(path).resolve().is_relative_to(base) for base in allowed),
                f"Missing macOS build tool {name}")
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([PREFIX + "gcc", "-mcpu=cortex-a76", "-ffreestanding", "-nostdlib", "-flto",
                        "-Wl,-e,_start", "-x", "c", "-", "-o", Path(tmp) / "test.elf"],
                       input=b"void _start(void) {}\n", check=True)
    subprocess.run(["python3", "-I", "-c", "import mako, packaging, yaml"], check=True)


def bootstrap(folder, cache):
    check_host()
    folder, cache = folder.resolve(), cache.resolve()
    require(not any(c.isspace() or c in ",:" for c in str(folder).removeprefix(folder.anchor)),
            "Choose a macOS tool directory without spaces, commas or colons")
    require(not cache.is_relative_to(folder) and not folder.is_relative_to(cache),
            "Keep downloads separate from the toolchain")
    marker = folder / "pectin.sha256"
    if folder.exists():
        require(marker.is_file() and marker.read_text() == fingerprint(), "Choose a fresh macOS tool directory")
        with environment(folder):
            verify(folder)
        return
    workspace.check_space((folder, 4 * workspace.GIB), (cache, workspace.GIB))
    cache.mkdir(parents=True, exist_ok=True)
    folder.mkdir(parents=True, mode=0o700)
    try:
        (folder / "bin").mkdir()
        install = install_intel if platform.machine() == "x86_64" else install_arm
        python = install(folder, cache)
        subprocess.run([python, "-I", "-m", "venv", folder / "venv"], check=True)
        subprocess.run([folder / "venv/bin/python3", "-I", "-m", "pip", "--isolated", "install",
                        "--cache-dir", cache / "pip", "--disable-pip-version-check", "--require-hashes",
                        "--only-binary=:all:", "-r", WHEELS], check=True)
        with environment(folder):
            verify(folder)
        marker.write_text(fingerprint())
    except BaseException:
        shutil.rmtree(folder)
        raise
