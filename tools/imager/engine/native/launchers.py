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


def windows(folder):
    aliases = {"python3": sys.executable, "ld.lld": executable("ld.lld")}
    for name in ("gcc", "ld", "nm", "objcopy"):
        aliases["aarch64-elf-" + name] = executable(gnu(name))
    launcher = folder / "alias.exe"
    subprocess.run(["clang", "-municode", "-O2", Path(__file__).with_name("tool_alias.c"),
                    "-o", launcher], check=True)
    env = {}
    for alias, target in aliases.items():
        shutil.copyfile(launcher, folder / (alias + ".exe"))
        env["PECTIN_TOOL_" + alias + ".exe"] = target
        if alias == "ld.lld":
            # CreateProcess treats ".lld" as an extension, whereas which()
            # resolves ld.lld.exe using PATHEXT. Upstream uses both forms.
            shutil.copyfile(launcher, folder / alias)
            env["PECTIN_TOOL_" + alias] = target
    return env


def linux(folder, kernel):
    for name in ("ld", "nm", "objcopy"):
        (folder / ("aarch64-elf-" + name)).symlink_to(executable(gnu(name)))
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
    env = windows(folder) if sys.platform == "win32" else linux(folder, kernel)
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
