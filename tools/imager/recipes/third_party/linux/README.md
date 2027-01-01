# Linux compiler inputs

[Linux setup](../../../engine/toolchain/linux_build.py) installs the build tools in a user-owned directory. The packages target Ubuntu 24.04 x86-64. Keep the private compiler, all archive files, SDK and Apple payloads outside Git. No Linux host libraries are copied into the Pi runtime.

## Preparing Ubuntu

Install missing host prerequisites from the Ubuntu repositories. Review the proposed changes before accepting. Run the remaining commands as your normal user from `tools/imager`.

```sh
sudo apt-get update
sudo apt-get install --no-upgrade --no-install-recommends git curl make g++ pkg-config libarchive-tools flex bison m4 libexpat1-dev zlib1g-dev python3-venv
python3 -B pectin-imager doctor
python3 -B pectin-imager setup
```

Ubuntu 26.04 ships newer library ABIs than the pinned tools require. The private lock includes libxml2 and ICU 74 for LLVM 18 and libsframe1 for AArch64 binutils. Setup checks the assembler, linker and object copier before starting a build. Keep the system libraries intact. If a previous setup reports a changed lock, choose an empty directory with `python3 -B pectin-imager config set toolchain "$HOME/pectin-tools-new"` and rerun setup. The package cache can be reused.

## Kernel driver linker

Pectin's [driver build](../../../../../kernel/interfaces/build.py) uses `--enable-non-contiguous-regions` to place functions in the next available code region. LLD 18 rejects this option. Setup and the first build automatically add [LLD 20 and libLLVM20](driver-lld.json) from Ubuntu Noble Updates to existing private tools. The download is about 32 MB and uses the same SHA-256 checks as the base packages. Keep the current toolchain and download cache.

Only the ELF linker (`ld.lld`) changes. Clang and the Mach-O linker (`ld64.lld`) stay on LLVM 18 for Metal. Setup checks the driver flag before compilation.

## Kernel driver size

On Pectin `ef493f5`, Clang 18.1.3 produced 604,444 bytes of executable driver code for a 596,016-byte region. The [Linux compiler launcher](../../../engine/native/launchers.py) applies `-Oz` when the upstream AArch64 driver build selects `-Os` as its final optimization level. The measured code size fell to 587,020 bytes. This may trade speed for space in those units. The `-O2` I/O paths retain their settings.

The launcher is local to the kernel build. [Pectin's linker and size checks](../../../../../kernel/interfaces/build.py) still enforce the original limits. Review the measured sizes when changing the compiler or driver set.

## Verified inputs

- [Ubuntu packages](ubuntu-24.04.json) are pinned by filename and SHA-256 from the Ubuntu Noble amd64 main and universe package indices. The download root is [archive.ubuntu.com/ubuntu](https://archive.ubuntu.com/ubuntu/). Use `apt-cache show <package>=<version>` on a machine with Ubuntu's authenticated package lists to review each Filename and SHA256. The private tools include LLVM, Clang and LLD 18, AArch64 GCC 13, binutils, DRM development headers and the LLVM performance monitoring library. Keep the package copyright files under `usr/share/doc`.
- [Python wheels](requirements.txt) use the PyPI release digests for CPython 3.11 through 3.14 on glibc x86-64. Meson, Ninja, Mako, MarkupSafe, PyYAML and packaging run only in the private build environment.
- [LZFSE 1.0](https://github.com/lzfse/lzfse/tree/lzfse-1.0) shares its download and archive digest with Windows in [sources.py](../../tools/imager_prepare/sources.py). The host compiles four unmodified decoder sources into a local shared library. Keep the upstream license in the extracted tree.
- [Metal](../../../engine/toolchain/metal_build.py) uses the pinned Apple SDK and LLVM ARM64 static libraries. Mesa and TF-A keep their existing upstream sources and patches.

The installer extracts package data with `dpkg-deb`, adds a local alias for the versioned cross GCC and adjusts the private libdrm pkg-config prefix. It leaves the operating system's compiler and package database alone. For pin updates, review the archive contents, package dependencies, release terms and the [runtime notices](https://github.com/Cosmo/pectin/blob/623e4d102a181a5bb1e22eec6123f4776370564e/docs/runtime.md#runtime-distribution), then repeat setup in a fresh directory and run both source builds and verification.
