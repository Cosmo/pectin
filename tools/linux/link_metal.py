"""Cross-link the Pectin Metal and HEVC plug-in using the upstream ABI and resources."""

import hashlib
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

from projects import PECTIN, WORK

X = WORK / "cross"
SDK = X / "MacOSX15.5.sdk"
G = PECTIN / "graphics"
H = PECTIN / "media/hevc"
M = G / "metal"
T = X / "plugin"
BINARY = T / "device.arm64"
os.environ["PECTIN_OUTPUT"] = str(T)
sys.path.insert(0, str(M))
spec = importlib.util.spec_from_file_location("metal_recipe", M / "build.py")
recipe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(recipe)
TARGET = ["-target", "arm64-apple-macos15.0", "-mcpu=cortex-a76", "-O2", "-fno-stack-protector"]
LLVM = [
    "Analysis",
    "AsmParser",
    "BinaryFormat",
    "BitReader",
    "BitstreamReader",
    "Core",
    "DebugInfoDWARF",
    "DebugInfoDWARFLowLevel",
    "Demangle",
    "InstCombine",
    "MC",
    "MCParser",
    "Object",
    "ProfileData",
    "Remarks",
    "Support",
    "Target",
    "TargetParser",
    "TextAPI",
    "TransformUtils",
    "IRReader",
    "Linker",
    "ipo",
    "ScalarOpts",
]


def run(*cmd):
    subprocess.run(cmd, check=True)


def compile_plugin():
    for line in (H / "spi/HEADERS.sha").read_text().splitlines():
        expected, name = line.split()
        if hashlib.sha256((X / "webkit" / name).read_bytes()).hexdigest() != expected:
            raise ValueError(f"Bad WebKit header: {name}")
    inc = T / "inc"
    inc.mkdir(parents=True, exist_ok=True)
    (inc / "math.h").write_text(recipe.MATH_H)
    (inc / "stdio.h").write_text("#pragma once\n")
    (inc / "string.h").write_text("""#pragma once
#include <stddef.h>
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);
size_t strlen(const char *);
""")
    for name, body in recipe.TBDS.items():
        (T / name).write_text(body)
    mesa, mesa_build = map(Path, (X / "mesa.paths").read_text().splitlines())
    res = Path(subprocess.check_output(["clang", "-print-resource-dir"], text=True).strip())
    # The LLVM 22+ selector-stub flags don't exist in Ubuntu's clang 21.
    run(
        "clang",
        *TARGET,
        "-x",
        "objective-c",
        "-nostdinc",
        "-I",
        inc,
        "-I",
        M,
        "-isystem",
        res / "include",
        "-I",
        M / "freestanding",
        "-I",
        WORK,
        "-I",
        mesa_build / "src/broadcom/cle",
        "-I",
        mesa,
        "-fno-builtin",
        "-DPECTIN_GRAPHICS_DIAGNOSTICS=0",
        "-fobjc-runtime=macosx-15.0",
        "-fno-objc-arc",
        "-fobjc-weak",
        "-I",
        G / "compositor",
        "-I",
        G / "compiler",
        "-c",
        M / "device.m",
        "-o",
        T / "device.o",
    )
    files = [
        PECTIN / "drivers/video/hevc_layout.c",
        H / "plugin/hook.c",
        *(H / "src" / f"{n}.c" for n in ("provider", "engine", "pace", "kept", "software", "kern_v3d")),
        *(H / "lib" / f"{n}.c" for n in ("params", "slice", "decoder", "emit")),
    ]
    for src in files:
        run(
            "clang",
            *TARGET,
            "-isysroot",
            SDK,
            "-std=gnu11",
            "-I",
            X / "webkit",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fvisibility=hidden",
            "-c",
            src,
            "-o",
            T / f"{src.stem}.o",
        )


def link():
    libs = [X / "llvm/lib" / f"libLLVM{n}.a" for n in LLVM]
    run(
        "ld64.lld-20",
        "-arch",
        "arm64",
        "-platform_version",
        "macos",
        "15.0",
        "15.5",
        "-fixup_chains",
        "-bundle",
        "-adhoc_codesign",
        "-exported_symbol",
        f"_OBJC_CLASS_$_{recipe.PRINCIPAL}",
        *sorted(T.glob("*.o")),
        *sorted((X / "obj").glob("*.o")),
        *libs,
        *(X / "mesa.libs").read_text().splitlines(),
        *(T / name for name in recipe.TBDS),
        "-syslibroot",
        SDK,
        "-framework",
        "IOKit",
        "-lexpat",
        "-lz",
        "-lc++",
        "-lSystem",
        X / "llvm/lib/clang/23/lib/darwin/libclang_rt.osx.a",
        "-framework",
        "CoreFoundation",
        "-o",
        BINARY,
    )


if __name__ == "__main__":
    compile_plugin()
    link()
