"""Prepare a private Windows x64 cross toolchain. No global installs or PATH changes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
LOCK = ROOT / "third_party/windows"
if __name__ == "__main__":
    sys.path[:0] = [str(ROOT), str(ROOT / "tools/imager_prepare"), str(ROOT / "tools/prepare")]

import sources

ARM = "arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-aarch64-none-elf.zip"
ARM_URL = "https://developer.arm.com/-/media/Files/downloads/gnu/13.3.rel1/binrel/" + ARM
ARM_SHA = "c7b14079f405b20b47eaf5fd0121209a27481cf77db2a0cabbb586871f917049"


def check_host():
    if sys.platform != "win32" or platform.machine().lower() not in ("x86_64", "amd64"):
        raise ValueError("Expected Windows x64")
    if sys.version_info[:2] != (3, 13) or sys.maxsize <= 2**32:
        raise ValueError("The Windows compiler uses CPython 3.13 x64 wheels")


def fingerprint():
    digest = hashlib.sha256((ARM_SHA + sources.LZFSE_SHA).encode())
    for name in ("requirements.txt", "msys2.json"):
        digest.update((LOCK / name).read_bytes().replace(b"\r\n", b"\n"))
    return digest.hexdigest()


def environment(folder):
    """Expose only the private compilers, Git for Windows and system programs to builds."""
    check_host()
    folder = folder.resolve()
    git = shutil.which("git.exe")
    if not git:
        raise ValueError("Install Git for Windows first")
    base = Path(git).parents[1]
    shell = base / "usr/bin"
    if not (shell / "bash.exe").is_file():
        raise ValueError("Expected Git for Windows on PATH")
    windows = Path(os.environ["SystemRoot"])
    dirs = [folder / "clang64/bin", folder / "arm/bin", folder / "venv/Scripts",
            folder / "usr/bin", shell, base / "cmd", windows / "System32", windows, base / "mingw64/bin"]
    env = dict(os.environ, PATH=os.pathsep.join(map(str, dirs)), PYTHONUTF8="1",
               PYTHONPATH=str(folder / "venv/Lib/site-packages"), PYTHONNOUSERSITE="1",
               BISON_PKGDATADIR=(folder / "usr/share/bison").as_posix(), M4="m4.exe")
    for name in ("SDKROOT", "LLVM_CONFIG", "CC", "CXX", "CFLAGS", "LDFLAGS", "CXXFLAGS",
                 "BASH_ENV", "PYTHONHOME", "PECTIN_LD64_LLD", "PECTIN_CLANG"):
        env.pop(name, None)
    return env


def bootstrap(folder, cache):
    check_host()
    folder, cache = folder.resolve(), cache.resolve()
    env = environment(folder)
    if folder.exists():
        raise FileExistsError(f"Choose a new toolchain directory: {folder}")
    folder.mkdir(parents=True)
    try:
        install(folder, cache, env)
    except BaseException:
        shutil.rmtree(folder)
        raise


def install(folder, cache, env):
    archive = sources.fetch(cache / "arm.zip", ARM_URL, ARM_SHA)
    (folder / "arm").mkdir()
    subprocess.run(["tar.exe", "-xf", archive, "-C", folder / "arm", "--strip-components", "1"], check=True)
    for name, digest in json.loads((LOCK / "msys2.json").read_bytes()).items():
        package = sources.fetch(cache / Path(name).name, "https://repo.msys2.org/" + name, digest)
        subprocess.run(["tar.exe", "-xf", package, "-C", folder, "--exclude=.MTREE", "--exclude=.PKGINFO",
                        "--exclude=.BUILDINFO", "--exclude=.INSTALL"], check=True)
    subprocess.run([sys.executable, "-I", "-m", "venv", folder / "venv"], check=True)
    python = folder / "venv/Scripts/python.exe"
    subprocess.run([python, "-I", "-m", "pip", "--isolated", "install", "--disable-pip-version-check",
                    "--cache-dir", cache / "pip", "--require-hashes", "--only-binary=:all:", "-r", LOCK / "requirements.txt"], check=True)
    archive = sources.fetch(cache / "lzfse.tar.gz", sources.LZFSE, sources.LZFSE_SHA)
    subprocess.run(["tar.exe", "-xf", archive, "-C", folder], check=True)
    decoder = folder / "lzfse-lzfse-1.0/src"
    files = [decoder / name for name in ("lzfse_decode.c", "lzfse_decode_base.c", "lzfse_fse.c", "lzvn_decode_base.c")]
    subprocess.run([folder / "clang64/bin/clang.exe", "-O2", "-shared", "-Wl,--export-all-symbols",
                    *files, "-o", folder / "lzfse.dll"], env=env, check=True)
    (folder / "pectin.sha256").write_text(fingerprint())
    print(f"Ready: {folder}")


def activate(folder):
    """Only used in the source CLI process. CreateProcess searches the parent PATH."""
    env = environment(folder)
    if (folder / "pectin.sha256").read_text() != fingerprint():
        raise ValueError("The Windows toolchain lock changed. Prepare a fresh toolchain.")
    for key in os.environ.keys() - env.keys():
        del os.environ[key]
    os.environ.update({k: v for k, v in env.items() if os.environ.get(k) != v})
    for name, expected in (("clang.exe", "23.1.8"), ("aarch64-none-elf-gcc.exe", "13.3.1"),
                           ("make.exe", "4.4.1"), ("meson.exe", "1.13.1")):
        tool = shutil.which(name)
        if not tool or not Path(tool).resolve().is_relative_to(folder.resolve()):
            raise ValueError(f"Missing private Windows tool {name}")
        line = subprocess.check_output([tool, "--version"], text=True).splitlines()[0]
        if expected not in line:
            raise ValueError(f"Expected {name} {expected}, found {line}")
        print(line, flush=True)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--cache", type=Path, required=True)
    cli.add_argument("-o", "--output", type=Path, required=True)
    args = cli.parse_args()
    bootstrap(args.output, args.cache)
