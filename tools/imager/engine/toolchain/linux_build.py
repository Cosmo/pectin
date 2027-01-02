"""Private x86-64 Ubuntu tools and Linux source builds for the Raspberry Pi 5."""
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
from tools.installer.toolchain import cross_build, metal_build

LOCK = payload.PROJECT / "third_party/linux"
PACKAGES = LOCK / "ubuntu-24.04.json"
DRIVER_PACKAGES = LOCK / "driver-lld.json"
WHEELS = LOCK / "requirements.txt"
UBUNTU = "https://archive.ubuntu.com/ubuntu/"
PREFIX = "aarch64-linux-gnu-"


def fingerprint():
    digest = hashlib.sha256(sources.LZFSE_SHA.encode())
    for path in (PACKAGES, WHEELS):
        digest.update(path.read_bytes().replace(b"\r\n", b"\n"))
    return digest.hexdigest()


def driver_root(tools):
    # Keep the existing Clang/Metal toolchain usable across ELF linker upgrades.
    lock = DRIVER_PACKAGES.read_bytes().replace(b"\r\n", b"\n")
    return tools / ("driver-lld-" + hashlib.sha256(lock).hexdigest()[:16])


def check_host():
    require(sys.platform == "linux" and platform.machine() == "x86_64", "Expected x86-64 Linux")
    required = ("git", "curl", "tar", "gzip", "xz", "dpkg-deb", "make", "gmake", "shasum", "patch",
                "g++", "pkg-config", "bsdtar", "flex", "bison", "m4")
    missing = [name for name in required if not shutil.which(name)]
    require(not missing, "Missing Linux prerequisites: " + ", ".join(missing))
    for package in ("expat", "zlib"):
        subprocess.run(["pkg-config", "--exists", "--print-errors", package], check=True)


@contextmanager
def environment(tools):
    """Keep private library paths and build settings scoped to this command."""
    prefix = tools / "usr"
    libs = prefix / "lib/x86_64-linux-gnu"
    driver = driver_root(tools)
    paths = [driver / "bin", tools / "venv/bin", prefix / "lib/llvm-18/bin", prefix / "bin", "/usr/bin", "/bin"]
    settings = {
        "PATH": os.pathsep.join(map(str, paths)),
        "LD_LIBRARY_PATH": os.pathsep.join(map(str, (libs, driver / "usr/lib/x86_64-linux-gnu"))),
        "PKG_CONFIG_PATH": str(libs / "pkgconfig"), "PYTHONNOUSERSITE": "1",
    }
    clear = ("PYTHONPATH", "PYTHONHOME", "SDKROOT", "BASH_ENV", "LLVM_CONFIG", "CC", "CXX",
             "LDFLAGS", "CFLAGS", "CXXFLAGS", "PKG_CONFIG_SYSROOT_DIR", "PKG_CONFIG_LIBDIR")
    previous = {key: os.environ.get(key) for key in (*settings, *clear)}
    try:
        for key in clear:
            os.environ.pop(key, None)
        os.environ.update(settings)
        yield
    finally:
        for key, value in previous.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


def verify_driver_linker(tools):
    root = driver_root(tools)
    linker = shutil.which("ld.lld")
    require(linker and not root.is_symlink() and Path(linker).resolve().is_relative_to(root),
            "Missing private Linux driver linker")
    # Check the actual ELF interface before starting a long build.
    subprocess.run([linker, "-m", "aarch64elf", "--enable-non-contiguous-regions", "--version"],
                   check=True, stdout=subprocess.DEVNULL)


def verify_tools(tools):
    verify_driver_linker(tools)
    for name in ("clang", "clang++", "ld64.lld", "llvm-lipo", "llvm-config", "llvm-objdump",
                 "llvm-ar", "llvm-nm", "llvm-objcopy", "meson", "ninja",
                 *(PREFIX + cmd for cmd in ("gcc", "ld", "nm", "ar", "as", "objcopy", "objdump"))):
        path = shutil.which(name)
        require(path and Path(path).resolve().is_relative_to(tools), f"Missing private Linux tool {name}")
    cross_build.check_tools()
    # GCC --version does not load the assembler or its binutils libraries.
    for tool in ("as", "ld", "objcopy"):
        subprocess.run([PREFIX + tool, "--version"], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["pkg-config", "--atleast-version=2.4.109", "libdrm"], check=True)
    for tool in ("meson", "ninja"):
        subprocess.run([tool, "--version"], check=True)


def extract_packages(lock, tools, cache):
    def download(item):
        name, sha = item
        return sources.fetch(cache / Path(name).name, UBUNTU + name, sha)

    with ThreadPoolExecutor(max_workers=3) as pool:
        for archive in pool.map(download, json.loads(lock.read_text()).items()):
            # Extract data only. No apt state, maintainer scripts or root privileges.
            subprocess.run(["dpkg-deb", "--extract", archive, tools], check=True)
    # dpkg-deb also extracts the permissions of its top-level directory.
    tools.chmod(0o700)


def install_driver_linker(tools, cache):
    destination = driver_root(tools)
    if destination.exists():
        return
    workspace.check_space((tools, 192 << 20), (cache, 32 << 20))
    with tempfile.TemporaryDirectory(dir=tools, prefix=".driver-") as tmp:
        stage = Path(tmp) / "linker"
        stage.mkdir()
        extract_packages(DRIVER_PACKAGES, stage, cache)
        # Expose only the ELF frontend. Metal still needs the LLVM 18 tools.
        (stage / "bin").mkdir()
        (stage / "bin/ld.lld").symlink_to("../usr/lib/llvm-20/bin/ld.lld")
        stage.rename(destination)


def install(tools, cache):
    extract_packages(PACKAGES, tools, cache)
    install_driver_linker(tools, cache)
    (tools / "usr/bin" / (PREFIX + "gcc")).symlink_to(PREFIX + "gcc-13")
    pc = tools / "usr/lib/x86_64-linux-gnu/pkgconfig/libdrm.pc"
    pc.write_text(pc.read_text().replace("prefix=/usr\n", "prefix=${pcfiledir}/../../..\n"))
    subprocess.run([sys.executable, "-I", "-m", "venv", tools / "venv"], check=True)
    subprocess.run([tools / "venv/bin/python", "-I", "-m", "pip", "--isolated", "install",
                    "--cache-dir", cache / "pip", "--disable-pip-version-check",
                    "--require-hashes", "--only-binary=:all:", "-r", WHEELS], check=True)
    archive = sources.fetch(cache / "lzfse.tar.gz", sources.LZFSE, sources.LZFSE_SHA)
    subprocess.run(["tar", "-xf", archive, "-C", tools], check=True)
    decoder = tools / "lzfse-lzfse-1.0/src"
    files = [decoder / name for name in ("lzfse_decode.c", "lzfse_decode_base.c", "lzfse_fse.c", "lzvn_decode_base.c")]
    with environment(tools):
        verify_tools(tools)
        subprocess.run(["clang", "-O2", "-fPIC", "-shared", *files, "-o", tools / "liblzfse.so"], check=True)
    (tools / "pectin.sha256").write_text(fingerprint())


def setup(tools, cache):
    check_host()
    tools, cache = tools.resolve(), cache.resolve()
    require(not any(c.isspace() or c in ",:" for c in str(tools).removeprefix(tools.anchor)),
            "Choose a short Linux tool path without spaces, commas or colons")
    require(not cache.is_relative_to(tools), "Keep the package cache outside the toolchain")
    if tools.exists():
        check_lock(tools)
        install_driver_linker(tools, cache)
        with environment(tools):
            verify_tools(tools)
        return
    workspace.check_space((tools, 1 << 30), (cache, 256 << 20))
    cache.mkdir(parents=True, exist_ok=True)
    tools.mkdir(mode=0o700, parents=True)
    try:
        install(tools, cache)
    except BaseException:
        shutil.rmtree(tools)
        raise
    print(f"Ready: {tools}")


def check_lock(tools):
    marker = tools / "pectin.sha256"
    require(marker.is_file() and marker.read_text() == fingerprint() and (tools / "liblzfse.so").is_file(),
            "Incomplete Linux tools or changed lock. Choose a new toolchain directory.")


@contextmanager
def host(tools):
    check_host()
    check_lock(tools)
    with environment(tools):
        verify_tools(tools)
        yield PREFIX, tools / "liblzfse.so", metal_build.build
