# Windows build inputs

[windows_tools.py](../../../engine/toolchain/windows_tools.py) downloads into a private cache and prepares an x64 Windows toolchain. Keep the installed tools and archives out of Git and source releases. These are build-host dependencies. No Windows library goes into the Pi runtime.

| Input | Source and verification | Purpose |
| --- | --- | --- |
| Arm GNU Toolchain 13.3.Rel1 | [Windows AArch64 bare-metal ZIP](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads), [SHA-256](https://developer.arm.com/-/media/Files/downloads/gnu/13.3.rel1/binrel/arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-aarch64-none-elf.zip.sha256asc) | GCC and binutils for the freestanding platform code and TF-A |
| MSYS2 | [CLANG64](https://repo.msys2.org/mingw/clang64/) and [MSYS](https://repo.msys2.org/msys/x86_64/) package databases, pinned [archive names and SHA-256](msys2.json) | Windows LLVM, MinGW headers and libraries, Make and Mesa generators. Git for Windows supplies Bash and the MSYS runtime. |
| LZFSE 1.0 | [Upstream C sources](https://github.com/lzfse/lzfse/tree/lzfse-1.0), pinned archive digest in the bootstrap | Compile the four unmodified decode units into a private DLL. Keep the upstream license alongside the extracted sources. |
| Python build tools | [Pinned wheel hashes](requirements.txt) for CPython 3.13 x64 | Private Meson, Ninja and Python packages for Mesa generation |

The package list comes from the repository databases and the wheel digests from the package index. When updating, review the dependencies and licenses, replace the corresponding pins, prepare an empty prefix and run both source builds. Keep the old archives available privately for reproducibility.

The Windows port uses Pectin's existing [Mesa sources and patches](https://github.com/Cosmo/pectin/tree/623e4d102a181a5bb1e22eec6123f4776370564e/third_party/mesa), [TF-A recipe](../../../../../third_party/tf-a/build.sh) and [Apple SDK and target LLVM pins](../../../engine/toolchain/metal_build.py). The checkout's `make timebase` target selects and applies patches under Git Bash with MSYS2 Make. The Metal build reads headers and link stubs from the Apple SDK and links ARM64 LLVM libraries for the AIR compiler. No installer script from the SDK runs on Windows. The SDK and the target LLVM archive stay outside Git. See [runtime distribution](https://github.com/Cosmo/pectin/blob/623e4d102a181a5bb1e22eec6123f4776370564e/docs/runtime.md#runtime-distribution).
