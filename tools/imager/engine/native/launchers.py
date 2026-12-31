"""Expose upstream command names only inside the isolated build worker."""
from contextlib import contextmanager
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

from kernel.translation.toolchain import FIRMWARE_FLAGS, gnu


def executable(name):
    found = shutil.which(name)
    if not found:
        raise ValueError(f"Missing {name} in the private compiler environment")
    return str(Path(found).absolute())


def firmware_tools(work, cache, prefix):
    """Map the host's command names to the ones used by third_party/tf-a."""
    env = dict(os.environ, PECTIN_INPUTS=cache.as_posix(), PECTIN_SETUP="1")
    aliases = work / "firmware-tools"
    aliases.mkdir()
    if prefix != "aarch64-elf-":
        for tool in ("gcc", "ar", "as", "ld", "nm", "objcopy", "objdump"):
            target = executable(prefix + tool)
            alias = aliases / ("aarch64-elf-" + tool)
            if sys.platform == "win32":
                alias.write_text(f'#!/bin/sh\nexec {prefix}{tool} "$@"\n', newline="\n")
            else:
                alias.symlink_to(target)
    if sys.platform == "win32":
        # Git for Windows supplies GNU patch, tar and sha256sum. The private
        # MSYS2 Make and coreutils use different names from their Mac peers.
        (aliases / "shasum").write_text('#!/bin/sh\n[ "$1" = -a256 ] || exit 2\nshift\nexec sha256sum "$@"\n',
                                        newline="\n")
        (aliases / "gmake").write_text('#!/bin/sh\nexec make "$@"\n', newline="\n")
        # GNU tar treats a drive letter followed by a colon as a remote host.
        env["PECTIN_INPUTS"] = subprocess.check_output(["cygpath.exe", "-u", cache], text=True).strip()
        env.update(SHELL=executable("bash.exe"), MSYS2_ARG_CONV_EXCL="-D")
    env["PATH"] = str(aliases) + os.pathsep + env["PATH"]
    return env


def windows(folder, kernel):
    aliases = {"xcrun": executable("clang"), "python3": sys.executable, "ld.lld": executable("ld.lld")}
    for name in ("gcc", "ld", "nm", "objcopy"):
        aliases["aarch64-elf-" + name] = executable(gnu(name))
    launcher = folder / "alias.exe"
    subprocess.run(["clang", "-municode", "-O2", Path(__file__).with_name("tool_alias.c"),
                    "-o", launcher], check=True)
    env = {"PECTIN_STDIO_HEADER": str(kernel / "translation/stdio_main.h")}
    for alias, target in aliases.items():
        shutil.copyfile(launcher, folder / (alias + ".exe"))
        env["PECTIN_TOOL_" + alias + ".exe"] = target
        if alias == "ld.lld":
            # CreateProcess treats ".lld" as an extension, whereas which()
            # resolves ld.lld.exe using PATHEXT. Upstream uses both forms.
            shutil.copyfile(launcher, folder / alias)
            env["PECTIN_TOOL_" + alias] = target
    return env


def linux_driver_compiler(folder):
    # Clang 18 exceeds the fixed RX region on ef493f5 with upstream -Os.
    # Only tighten the size budget where the driver build requested it.
    compiler = folder / "clang++"
    compiler.write_text(f"""#!/bin/sh
target=
opt=
for arg do
    case "$arg" in
        --target=*) target=$arg ;;
        -O*) opt=$arg ;;
    esac
done
if [ "$target" = --target=aarch64-none-elf ] && [ "$opt" = -Os ]; then
    set -- "$@" -Oz
fi
exec {shlex.quote(executable("clang++"))} "$@"
""")
    compiler.chmod(0o755)


def linux(folder, kernel):
    linux_driver_compiler(folder)
    for name in ("ld", "nm", "objcopy"):
        (folder / ("aarch64-elf-" + name)).symlink_to(executable(gnu(name)))
    xcrun = folder / "xcrun"
    xcrun.write_text('#!/bin/sh\n[ "$1" = clang ] || exit 2\nexec "$@"\n')
    xcrun.chmod(0o755)
    gcc = folder / "aarch64-elf-gcc"
    gcc.write_text('#!/bin/sh\nexec ' + shlex.join([executable(gnu("gcc")), *FIRMWARE_FLAGS]) + ' "$@"\n')
    gcc.chmod(0o755)
    # Only a freestanding driver link with an unresolved memmove needs the
    # Clang 18 support object. Do not alter the upstream driver list.
    linker = folder / "ld.lld"
    linker.write_text(f"""#!/bin/sh
set -eu
if llvm-nm --extern-only --format=posix ./*.o | awk '$1=="memmove" {{ if ($2=="U") u=1; else d=1 }} END {{exit !(u && !d)}}'; then
    clang++ --target=aarch64-none-elf -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -Os -c {shlex.quote(str(kernel / 'interfaces/linux_memmove.cpp'))} -o linux_memmove.o
    test -z "$(llvm-nm --undefined-only linux_memmove.o)"
    set -- "$@" linux_memmove.o
fi
exec {shlex.quote(executable("ld.lld"))} -m aarch64elf "$@"
""")
    linker.chmod(0o755)
    return {}


@contextmanager
def host_tools(work, kernel):
    if sys.platform == "darwin":
        yield
        return
    folder = work / "host-tools"
    folder.mkdir()
    env = windows(folder, kernel) if sys.platform == "win32" else linux(folder, kernel)
    env["PATH"] = str(folder) + os.pathsep + os.environ["PATH"]
    previous = {key: os.getenv(key) for key in env}
    os.environ.update(env)
    try:
        yield
    finally:
        for name, value in previous.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value
