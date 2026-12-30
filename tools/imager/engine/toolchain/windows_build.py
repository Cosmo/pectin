"""Build a new Pi 5 update or the independent TF-A boot stub on Windows."""
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

import sources
from tools.installer.core import update
from tools.installer.core.temporary import build_directory
from tools.installer.core.artifact import publish
from tools.installer.core.components import require
from tools.installer.toolchain import source_build, windows_tools


def firmware(cache, work, staged):
    sources.tf_a(cache)
    tree = work / "tf-a"
    tree.mkdir()
    with tarfile.open(cache / "tf-a-2.16.0.tar.gz") as archive:
        for member in archive:
            if member.isfile():
                member.name = member.name.split("/", 1)[1]
                archive.extract(member, tree, filter="data")
    patch = (update.PROJECT / "third_party/tf-a/timebase.patch").read_bytes().replace(b"\r\n", b"\n")
    subprocess.run(["git.exe", "apply", "--whitespace=nowarn", "-p1", "-"],
                   input=patch, cwd=tree, env=dict(os.environ, GIT_CEILING_DIRECTORIES=str(work)), check=True)
    prefix = "aarch64-none-elf-"
    env = dict(os.environ, SHELL=shutil.which("bash.exe"), MSYS2_ARG_CONV_EXCL="-D")
    subprocess.run(["make.exe", "-j6", "PLAT=rpi5", "CROSS_COMPILE=" + prefix, "BUILD_STRING=v2.16.0-dirty",
                    "AR=" + prefix + "ar", "OC=" + prefix + "objcopy", "OD=" + prefix + "objdump"],
                   cwd=tree, env=env, check=True)
    release = tree / "build/rpi5/release"
    elf = release / "bl31/bl31.elf"
    symbols = subprocess.check_output([prefix + "nm", elf], text=True)
    require("0000000000001000 T bl31_entrypoint" in symbols and " rpi5_measured_ticks" in symbols,
            "Missing Pi 5 entry point or timebase patch")
    subprocess.run([prefix + "objcopy", "-O", "binary", elf, staged], check=True)
    data = staged.read_bytes()
    require(data == (release / "bl31.bin").read_bytes() and data[240:244] == b"\x0b\x57\xfe\x5a"
            and b"rpi5: counter %u Hz" in data, "Invalid Pi 5 TF-A boot image")
    print(f"Verified TF-A entry point, stub header, counter patch and {len(data):,} bytes")


def assemble(cache, work, tools, compiled):
    from tools.installer.toolchain import windows_metal

    return source_build.assemble(cache, work, tools / "lzfse.dll", windows_metal.build, compiled=compiled)


def build(action, tools, cache, output, work_dir, *, compiled=None):
    windows_tools.activate(tools)
    cache = cache.resolve()
    cache.mkdir(parents=True, exist_ok=True)
    stub = action == "build-tfa"
    with publish(output.resolve(), ".bin" if stub else ".tar.gz") as staged:
        with build_directory(dir=work_dir, prefix="pectin-") as scratch:
            work = Path(scratch).resolve()
            require(not any(c.isspace() or c == "," for c in str(work)),
                    "Choose --work-dir without spaces or commas")
            if stub:
                firmware(cache, work, staged)
            else:
                package = assemble(cache, work, tools.resolve(), compiled)
                update.write_archive(staged, package)
                del package
    if not stub:
        update.verify(output)
