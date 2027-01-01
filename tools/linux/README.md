# Prepare a drive on Linux

**Experimental. A drive made with an earlier version of these scripts started a Pi 5 and reached Setup Assistant.** This builds the runtime and a complete drive image on an x86-64 Linux PC, without a Mac. It supports macOS 27.2.1 (26B131) only.

[pectin-prepare](../prepare/README.md) on an Apple silicon Mac remains the supported way to prepare a drive.

## Requirements

Tested on Ubuntu 26.04 with Clang and LLVM 21 and LLD 20. Allow about 50 GB of free space and use a checkout path without spaces, commas or single quotes.

```sh
sudo apt install clang llvm llvm-21-dev lld-20 make patch git curl openssl libssl-dev \
    meson ninja-build pkg-config bison flex device-tree-compiler dosfstools mtools gdisk fdisk \
    unzip xz-utils zstd python3-mako python3-yaml python3-packaging \
    libdrm-dev zlib1g-dev libexpat1-dev libelf-dev
```

The PC used for testing already had other development packages, so this list may be incomplete.

## Build the image

Run these from the project root as a regular user. Everything is written to `build/linux`.

```sh
tools/linux/build.sh
python3 -B tools/linux/fetch_system.py
DRIVE=/dev/disk/by-id/YOUR_DRIVE
python3 -B tools/linux/pectin_image.py --runtime build/linux/runtime \
    --bytes "$(lsblk -bdno SIZE "$DRIVE")" build/linux/pectin.img
```

1. `build.sh` builds the startup firmware, PectinMetal and the kernel image. It reads only the boot files and a Mac's kernel from Apple's restore file.
2. `fetch_system.py` downloads the three macOS images from Apple, about 17 GB, and verifies them. Run it again if the download stops.
3. `pectin_image.py` creates the partitions, both APFS containers and the volume group in a new sparse file and reads them back. It never opens a drive.

The image uses Setup Assistant and verbose HDMI startup. Accounts, SSH, automatic login and Rosetta are not supported here yet.

## Write the drive

> **This erases the entire drive.** Unmount its partitions first. The script shows the drive and asks for its serial number before it writes.

```sh
sudo python3 -I tools/linux/write_drive.py build/linux/pectin.img "$DRIVE"
```

It writes the partition table last and then compares the whole drive with the image.

## How it works

| Part | On Linux |
| --- | --- |
| Kernel | [kernel/build.py](../../kernel/build.py) and [tests/runtime.py](../../tests/runtime.py) run unchanged with Arm's bare-metal GCC. Small stand-ins in `build/linux/kernel/bin` replace the Homebrew and Xcode commands. |
| PectinMetal | Clang and `ld64.lld` cross-compile it against a macOS 15.5 SDK and Darwin builds of LLVM. The identity, notices and link stubs come from [graphics/metal/build.py](../../graphics/metal/build.py). There is no slice for Intel apps. |
| Signature | `rcodesign` signs the bundle ad hoc. `check_metal.py` recomputes every page hash and both CDHashes. `linux_codesign.py` answers the two `codesign` queries in the kernel build from that check. |
| APFS | Project Malum's Linux tools read Apple's images and write the volumes. |

The stand-in checks hashes, not Apple's trust policy. After changing the plug-in, copy `build/linux/PectinMetal.tar.gz` to any Mac and run `codesign --verify --strict --all-architectures PectinMetal.bundle`.

The kernel's trust cache lists the CDHashes of the plug-in built with it. Always build and install the two together.

## External inputs

`setup.sh` and the `fetch_*.py` scripts pin each input by commit or SHA-256.

- [Project Malum](https://github.com/Cam396/ProjectMalum/tree/901a435483f1bc2ed115a8f4dda67b7a1987aa1f) for the restore file reader and APFS writer
- A [third-party copy of the macOS 15.5 SDK](https://github.com/joseluisq/macosx-sdks/releases/tag/15.5)
- LLVM and compiler-rt 23.1.7 for Darwin from conda-forge
- [apple-codesign 0.29.0](https://github.com/indygreg/apple-platform-rs/releases/tag/apple-codesign/0.29.0)
- Arm GNU Toolchain 15.2.Rel1

Keep `build/linux` private. It contains Apple software and firmware, and PectinMetal's debug entries contain the build path. See the [distribution notes](../../docs/runtime.md#runtime-distribution).
