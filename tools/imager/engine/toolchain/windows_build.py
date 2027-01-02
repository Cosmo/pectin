"""Select the private Windows compiler and native LZFSE decoder for this worker."""
from contextlib import contextmanager

from tools.installer.toolchain import windows_metal, windows_tools


@contextmanager
def host(tools):
    windows_tools.activate(tools)
    yield "aarch64-none-elf-", tools / "lzfse.dll", windows_metal.build
