"""Host compiler and linker for the original Pectin Metal sources and bundle metadata."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path.cwd() / "graphics/metal"))
from build import (BUNDLE, GRAPHICS, IDENTIFIER, INC, INFO_PLIST, INTEL, MATH_H, NAME,
                   OUT, PRINCIPAL, PROJECT, SCRATCH, SRC_M, TBD, TBDS, WORK, bundle_cdhash)
from notices import RESOURCE, runtime_notices

CROSS = sys.platform in ("linux", "win32")
CLANG = os.environ.get("PECTIN_CLANG", "clang" if CROSS else "/opt/homebrew/opt/llvm/bin/clang")
LD64_LLD = os.environ.get("PECTIN_LD64_LLD", "ld64.lld.exe" if sys.platform == "win32" else "ld64.lld" if CROSS else "/opt/homebrew/opt/lld/bin/ld64.lld")
LLVM_CONFIG = os.environ.get("LLVM_CONFIG", "llvm-config" if CROSS else "/opt/homebrew/opt/llvm/bin/llvm-config")

def build_slices(slices: list, binary: Path) -> None:
    # Each input comes from this build. Only the universal bundle is installed.
    adapter = WORK / ("prepare-slice.exe" if sys.platform == "win32" else "prepare-slice")
    source = SRC_M.parent / "packaging/slice.cpp"
    arm64, arm64e = slices[0], WORK / "device.arm64e"
    compiler = ["clang++"] if CROSS else ["xcrun", "clang++"]
    flags = []
    if sys.platform == "win32":
        # Mixing the full Darwin include tree with MinGW breaks libc++ headers.
        # The adapter only needs this one SDK header. LLVM is in the host prefix.
        name = "mach-o/fixup-chains.h"
        dest = WORK / "host" / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(Path(os.environ["SDKROOT"]) / "usr/include" / name, dest)
        flags = ["-isystem", WORK / "host", "-isystem", SRC_M.parent / "host"]
        flags += subprocess.check_output([LLVM_CONFIG, "--libs", "support"], text=True).split()
    elif CROSS:
        include = subprocess.check_output([LLVM_CONFIG, "--includedir"], text=True).strip()
        flags = ["-isystem", SRC_M.parent / "host", "-isystem", include, "-idirafter", os.environ["SDKROOT"] + "/usr/include"]
        flags += subprocess.check_output([LLVM_CONFIG, "--ldflags", "--libs", "support"], text=True).split()
    subprocess.run([*compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                    source, *flags, "-o", adapter], check=True)
    subprocess.run([adapter, arm64, arm64e], check=True)
    lipo = ["llvm-lipo"] if CROSS else ["xcrun", "lipo"]
    subprocess.run([*lipo, "-create", *slices, arm64e, "-output", binary], check=True)
    arches = subprocess.check_output([*lipo, "-archs", binary], text=True)
    if sorted(arches.split()) != ["arm64", "arm64e"] + ["x86_64"] * INTEL:
        raise ValueError(f"Unexpected Metal architectures: {arches.strip()}")


def link(arch: str, webkit: Path) -> Path:
    """Build the plug-in for one architecture."""
    hevc = PROJECT / "media/hevc"
    out = OUT if arch == "arm64" else OUT.with_name(arch)
    cpu = ["-mcpu=cortex-a76"] if arch == "arm64" else []
    mfws_libs = [out / "lib/libmfv3d.a", out / "lib/libpectin_mesa.a"]
    res_dir = subprocess.check_output([CLANG, "-print-resource-dir"], text=True).strip()
    res_inc = f"{res_dir}/include"

    stubs = ["-fno-objc-msgsend-selector-stubs", "-fno-objc-msgsend-class-selector-stubs"]
    if CROSS:
        version = int(subprocess.check_output([CLANG, "-dumpversion"], text=True).split(".")[0])
        if version < 22:
            stubs = []
    obj = WORK / f"device.{arch}.o"
    binary = WORK / f"device.{arch}"

    subprocess.run([
        CLANG, "-target", arch + "-apple-macos15.0", *cpu, "-x", "objective-c",
        "-nostdinc", "-I", str(INC), "-I", str(SRC_M.parent), "-isystem", res_inc,
        "-I", str(SRC_M.parent / "freestanding"),
        "-I", str(OUT / "generated"),
        "-I", str(OUT / "mesa-build/src/broadcom/cle"),
        "-I", str(OUT.parent / "mesa/src"),
        "-O2", "-fno-stack-protector", "-fno-builtin",
        "-DPECTIN_GRAPHICS_DIAGNOSTICS=" + os.environ.get("PECTIN_GRAPHICS_DIAGNOSTICS", "0"),
        "-fobjc-runtime=macosx-15.0", "-fno-objc-arc", "-fobjc-weak",
        # LLVM 22+ emits objc_msgSend$sel / objc_msgSendClass$sel$cls stubs; lld can't
        # synthesize the class variant. Disable both to get plain objc_msgSend calls.
        *stubs,
        "-I", str(GRAPHICS / "compositor"), "-I", str(GRAPHICS / "compiler"),
        "-c", str(SRC_M), "-o", str(obj),
    ], check=True)
    # Compile the same surface and buffer planner as the kernel driver.
    hevc_objs = []
    sources = [] if arch != "arm64" else [PROJECT / "drivers/video/hevc_layout.c",
              hevc / "plugin" / "hook.c", *(hevc / "src" / (n + ".c") for n in ("provider", "engine", "pace", "kept", "software", "kern_v3d")),
              *(hevc / "lib" / (n + ".c") for n in ("params", "slice", "decoder", "emit"))]
    hevc_cc = [CLANG, "-isysroot", os.environ["SDKROOT"]] if CROSS else ["xcrun", "clang"]
    for c in sources:
        o = WORK / f"hevc_{c.stem}.arm64.o"
        subprocess.run([*hevc_cc, "-std=gnu11", "-target", "arm64-apple-macos15.0", "-mcpu=cortex-a76", "-O2",
            "-I", str(webkit),
            "-Wall", "-Wextra", "-Werror", "-fvisibility=hidden", "-fno-stack-protector", "-c", str(c), "-o", str(o)], check=True)
        hevc_objs.append(str(o))
    # Mesa uses the SDK's libSystem and IOKit. Only emit stubs for the other dependencies.
    link_libs = [str(TBD / name) for name in TBDS]
    lib_mtime = mfws_libs[0].stat().st_mtime
    mfws_srcs = [GRAPHICS / "compositor" / name for name in ("mfws.h", "mfws.c", "stream.h", "stream.c")]
    stale = [p for p in mfws_srcs if p.exists() and p.stat().st_mtime > lib_mtime]
    if stale:
        raise RuntimeError(
            "libmfv3d.a is older than "
            + ", ".join(p.name for p in stale)
            + " — run make graphics first to avoid struct mfws_draw ABI mismatch"
        )
    if CROSS or "PECTIN_DARWIN_LLVM" in os.environ:
        sdk = os.environ["SDKROOT"]
        prefix = Path(os.environ["PECTIN_DARWIN_LLVM"])
        llvm_libdir = str(prefix / "lib")
        rt = prefix / "lib/clang/23"
    else:
        sdk = subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-path"], text=True).strip()
        rt = Path(subprocess.check_output(["xcrun", "clang", "-print-resource-dir"], text=True).strip())
        llvm_libdir = subprocess.check_output([LLVM_CONFIG, "--libdir"], text=True).strip()
    mfcs_libs = [str(out / "lib/libair2nir.a"), str(out / "obj/mfcs_zstd_stubs.o"), "-L" + llvm_libdir] + (
        out / "llvm-static.libs").read_text().split()
    print(f"[METAL] linking the AIR compute back end (mfcs, static LLVM) for {arch}")
    link_libs = mfcs_libs + [str(p) for p in mfws_libs] + link_libs + [
        "-syslibroot", sdk, "-framework", "IOKit", "-lexpat", "-lz", "-lc++", "-lSystem",
        str(rt / "lib" / "darwin" / "libclang_rt.osx.a")]
    print(f"[METAL] linking the V3D back end from {GRAPHICS}")
    args = [
        "-arch", arch, "-platform_version", "macos", "15.0", "15.0",
        "-fixup_chains", "-bundle", "-adhoc_codesign", *(["-S"] if CROSS else []),
        # Metal only looks up this class. If the C++ symbols were exported as well, dyld would merge the
        # weak ones with those of an app that has its own LLVM, and the two versions would share data.
        "-exported_symbol", f"_OBJC_CLASS_$_{PRINCIPAL}",
        str(obj), *hevc_objs,
        *link_libs, "-framework", "CoreFoundation",
        "-o", str(binary),
    ]
    if sys.platform == "win32":
        # The full paths to LLVM archives can exceed CreateProcess's 32K limit.
        # Use forward slashes so the response parser preserves path separators.
        response = WORK / f"link-{arch}.rsp"
        response.write_text(subprocess.list2cmdline([str(arg).replace("\\", "/") for arg in args]),
                            encoding="utf-8")
        args = ["@" + str(response)]
    subprocess.run([LD64_LLD, *args], check=True)
    return binary


def main() -> None:
    hevc = PROJECT / "media/hevc"
    webkit = Path(os.environ["PECTIN_INPUTS"]) / "webkit"
    for line in (hevc / "spi/HEADERS.sha").read_text().splitlines():
        expected, name = line.split()
        header = webkit / name
        if not header.is_file() or hashlib.sha256(header.read_bytes()).hexdigest() != expected:
            raise SystemExit(f"Missing or mismatched {header}. See docs/runtime.md for the pinned WebKit headers.")

    if CROSS and (INTEL or BUNDLE.exists()):
        raise ValueError("The cross-platform Metal build needs a new, non-Intel output directory")
    SCRATCH.mkdir(parents=True, exist_ok=True)
    INC.mkdir(parents=True, exist_ok=True)
    TBD.mkdir(parents=True, exist_ok=True)
    (INC / "math.h").write_text(MATH_H)
    (INC / "string.h").write_text("""#pragma once
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
size_t strlen(const char *s);
""")
    (INC / "stdio.h").write_text("#pragma once\n")
    for name, body in TBDS.items():
        (TBD / name).write_text(body)

    binaries = [link(arch, webkit) for arch in ["arm64"] + ["x86_64"] * INTEL]

    # Seal the final universal bundle, including Info.plist. A thin linker
    # signature does not cover bundle metadata. Export only the signed bytes.
    macos_dir = BUNDLE / "Contents" / "MacOS"
    macos_dir.mkdir(parents=True, exist_ok=True)
    (BUNDLE / "Contents" / "Info.plist").write_bytes(INFO_PLIST.encode())
    notices = BUNDLE / RESOURCE
    notices.parent.mkdir(exist_ok=True)
    notices.write_bytes(runtime_notices())
    exe = macos_dir / NAME
    if CROSS:
        from adhoc import sign_bundle
        unsigned = WORK / "universal"
        build_slices(binaries, unsigned)
        sign_bundle(unsigned, BUNDLE)
        return
    build_slices(binaries, exe)
    exe.chmod(0o755)
    subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", "--timestamp=none",
                    str(BUNDLE)], check=True)
    subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "--all-architectures",
                    str(BUNDLE)], check=True)
    hashes = {arch: bundle_cdhash(arch) for arch in ["arm64", "arm64e"] + ["x86_64"] * INTEL}
    raw = exe.read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    (SCRATCH / "CDHASHES.txt").write_text("".join(f"{arch:6} {value}\n" for arch, value in hashes.items()))
    print(f"BUNDLE={BUNDLE}")
    print(f"OUT_SIZE={len(raw)}")
    print(f"OUT_SHA256={sha}")
    for arch, value in hashes.items():
        print(f"CDHASH_{arch.upper()}={value}")


if __name__ == "__main__":
    main()
