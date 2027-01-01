# Pectin Imager compatibility

[User guide](../README.md) · [Test results](#test-results) · [Integration points](#what-can-break-when-pectin-changes) · [Run tests](#run-the-tests)

## Test results

The current profile targets **macOS 27.2.1 (26B131)**. The Windows build with automatic dependency discovery used `3d76001`. Earlier results cover [Pectin `ef493f5`](https://github.com/Cosmo/pectin/commit/ef493f56145f458151cb3a4cf6eac255f297df91) and the [Linux driver fix](https://github.com/vietnhatthai/pectin/commit/3874178). A successful image build checks the file on the host. Flash verification and a physical boot are separate tests.

| Environment | Evidence |
| --- | --- |
| Paired update on Windows x64, [Pectin `e12103d`](https://github.com/Cosmo/pectin/commit/e12103df630a6e206aa1a3dc1a688718a229582d) | Built a v2 package for 26B131. A Lexar E6 passed host backup and staged file read-back. The installed kernel, Metal and BOOT settings stayed unchanged. The Pi installation, macOS signature check, restart and rollback on hardware remain untested. |
| Windows x64, native · [Pectin `3d76001`](https://github.com/Cosmo/pectin/commit/3d760019509dc95bfc78ca8c2fe704bd1e426c2c) | The 32 GB raw image passed SHA-256 readback. A separate check verified both GPTs, the APFS volume group, kernel and signed Metal bundle. All eight device trees and overlays on BOOT matched Prepare, including `vc4-kms-dsi-generic.dtbo`. Flash and boot testing are pending for this revision. |
| Ubuntu x86-64, Hyper-V | The CLI produced `pi5.img.xz` and `pi5.tf-a.bin`. Writing indexed XZ blocks took **202.7 s** and reading back the compressed image took **104.6 s**. These are two stages of the build. |
| Single XZ image on Windows x64 | A 250,059,350,016-byte installer was converted to a 31,000,000,000-byte template and compressed to 15,948,912,852 bytes. The archive was decoded and checked against its raw SHA-256. [Capacity tests](flashing.md#capacity-tests) covered both GPTs, BOOT, both APFS containers, 287,310 extents and the kernel and Metal pair. |
| Sparse Flash on Windows x64 | A 64 GB raw image was written to a temporary file and read back in 14 ranges (18,119,834,112 bytes per pass). Checks covered GPT, BOOT, APFS, iBoot and the kernel and Metal pair. A tester subsequently reported a successful physical flash and recognition of the 250 GB drive with a drive-sized image. The new automatic APFS sizing still needs a hardware boot test. |
| Physical Raspberry Pi | The tester flashed two images, one built on Windows and one on Ubuntu. Both booted successfully. The report did not specify the board variant, storage device or flash verification results. |
| Windows x64, native | A 32 GB raw image built from the checkout using cached Apple inputs occupied 18.16 GB on NTFS. SHA-256 readback passed. A separate check covered both GPTs, BOOT, root PARTUUID, 32 KiB NVRAM, TF-A, kernel, APFS System/Data pairing and the signed Metal executable. |
| Ubuntu 24.04 under WSL2 | A separate driver test with Clang 18.1.3 reproduced the RX overflow. The [Linux launcher](../recipes/third_party/linux/README.md#kernel-driver-size) reduced executable code from 604,444 to 587,020 bytes within the 596,016-byte limit. This test reused a verified Windows-built Metal bundle and checked 18,897 signature records. |
| macOS | An Intel Mac built an earlier revision. This revision still needs testing on Intel and Apple silicon. |

The Ubuntu console output shows the completed build and stage timings. It does not identify the exact checkout SHA or image capacity. Raspberry Pi OS on ARM64 is not a supported build host. Intel Mac host support does not enable Intel apps on the Pi.

<details>
<summary>Earlier 32 GB raw image tests</summary>

These x86-64 guests built an image, TF-A and an update before image and update generation were separated. Readback covered SHA-256, both GPTs, BOOT, PARTUUID, APFS, iBoot, Preboot and Cryptex contents.

| Host | Revision | Build | Independent checks |
| --- | --- | ---: | ---: |
| Windows 11 Pro, Hyper-V | `d3d8138` | 7 min 18 s | 54 s |
| Ubuntu 26.04.1, Hyper-V | `d3d8138` plus the Linux fix in `e7ad655` | 11 min 41 s | 41 s |
| macOS 26.7.5, Intel WSM | `d3d8138` | 32 min 53 s | 76 s |

Times exclude initial tool installation. Windows reused verified volumes and Metal after an earlier run exhausted disk space. Ubuntu and macOS used selective downloads. The VM tests used simulated drives and a substitute writer. Native macOS `codesign` accepted the Windows and Intel Mac Metal bundles. See [repeat builds](build-cache.md#windows-measurement) for update timings.

An earlier Windows prototype built and flashed an image based on `623e4d1`.

</details>

## How Imager builds an image

1. The [CLI and desktop](../pectin_imager/service.py) share a build plan. [Source staging](../pectin_imager/source.py) copies the checkout or exports a [reviewed GitHub revision](custom-source.md) into a temporary directory. It rejects helper files that would replace Pectin files. Build scripts run with the user's permissions.
2. A [worker](../engine/worker.py) selects host tools and verifies Apple inputs. [Runtime assembly](../engine/toolchain/source_build.py) builds or rechecks Metal, compiles the kernel and drivers, and checks that the kernel trusts both signed Metal slices.
3. For a new image, [the builder](../engine/filesystem/builder.py) uses Pectin Prepare's partition map and boot settings. It creates BOOT, APFS and iBoot offline with [Project Malum modules](../engine/filesystem/volume_tools.py), then [exports and reads back](../engine/filesystem/disk_image.py) the image. Flashing needs [separate confirmation](flashing.md).

[Attached BOOT updates](boot-updates.md) compare a versioned package with the installed system. The [paired installer](../pectin_imager/boot/install-pair.sh) assumes a single APFS store on partition 3, FAT32 BOOT on partition 2 and the current CoreTypes executable link. Recheck these against [Prepare](../../prepare/install.sh) and [Pectin's BOOT utility](../../storage/boot/pectin-boot) before supporting another layout. The older [Pi-side updater](../engine/core/update.py) requires an exact 53baed0 baseline. Neither baseline is required to build a fresh image.

[Personalisation](../engine/filesystem/account.py) applies the local [Prepare account and public-key recipe](../../prepare/layout.py) and the group, home directory and Remote Login settings from [install.sh](../../prepare/install.sh) to new Data volumes. Recheck these paths and permissions whenever the macOS template changes.

## What can break when Pectin changes

Changes inside the existing kernel and TF-A build steps flow through the selected checkout. Imager also relies on Python call signatures, file paths and output formats that can change independently of the macOS build number. The [profile](../profiles/26B131.json) identifies approved inputs. Its schema version covers the profile format only.

When syncing with Pectin, start with the [integration tests](../tests/test_integration.py). They compare release and dependency pins, exercise the BOOT layout and check that image builds stay independent of the update baseline. A change to compiler output or hardware behavior still needs a build and a boot test.

| Upstream dependency | What Imager relies on | What to check after a change |
| --- | --- | --- |
| [26B131 profile](../../prepare/26B131.json), [Release.swift](../../prepare/Sources/PectinSetup/Release.swift), [restore.py](../../prepare/restore.py) | [Profile hashes](../profiles/26B131.json), [IPSW members](../engine/core/components.py) and [volume digests](../engine/filesystem/volume_inputs.py) | A new release or kernelcache can change device identities, member sizes and cache contents. Test both a fresh download and reuse of older caches. |
| [Prepare downloads](../../prepare/sources.py), [BOOT files](../../../kernel/image.py) | The [Imager adapter](../recipes/tools/imager_prepare/sources.py) reads URLs and SHA-256 hashes from the selected checkout. Image preflight checks that every entry in `DEVICE_TREES` has a download. | Run the dependency and BOOT tests if Prepare changes its download calls, directory layout or archive names. Review host build scripts when compiler inputs change. |
| [Makefile](../../../Makefile), [TF-A build script](../../../third_party/tf-a/build.sh) | [Firmware build](../engine/toolchain/source_build.py) calls `make timebase`. The checkout controls patch order. | Changes to the target, compiler names, archive layout, ELF symbols or output paths can break staging or verification. |
| [Kernel builder](../../../kernel/build.py), [driver build](../../../kernel/interfaces/build.py), [packer](../../../kernel/pack.py) | [Host adapter](../engine/native/kernel_host.py) calls `prepare_kernel` and the checkout's driver and packing tools. | Check function arguments, generated objects, memory limits and packer options on each compiler. The Mac17,7 USB serial input and the Linux RX overflow are recent examples. |
| [Graphics build](../../../graphics/build.sh), [Metal notices](../../../graphics/metal/notices.py) | [Apple silicon](../engine/toolchain/macos_build.py) uses `make graphics`. Windows, Linux and Intel Macs use [cross-build recipes](../engine/toolchain/). | Changes to source lists, SDK or LLVM requirements and sealed files affect [cache invalidation](../engine/toolchain/metal_cache.py), [signature checks](../engine/core/payload.py) and [update compatibility](../engine/core/reference.py). |
| [Prepare layout](../../prepare/layout.py), [firmware configuration](../../../config/), [install script](../../prepare/install.sh) | [BOOT and GPT creation](../engine/filesystem/builder.py), [APFS provisioning](../engine/filesystem/volumes.py) and [flash geometry checks](../recipes/tools/imager_prepare/layout.py) and [APFS sizing](../pectin_imager/flash/resize.py) | Review partition order and sizes, NVRAM, root UUID, volume roles, Metal paths and first-boot settings. Check a finished image and boot it on a Pi. |

### How Imager reads the download list

Imager runs Prepare's `runtime(..., intel=False)` once per worker in a private module with a temporary input directory. It records calls to `fetch` and marks Python dependencies as provisioned there. This keeps Prepare's package installation and Rosetta cleanup away from the real cache. The worker downloads only the inputs each step needs and verifies every file against the recorded SHA-256. Host tools, the SDK and target LLVM still use Imager's own pins.

This depends on Prepare using `fetch` and honoring `pydeps/.ready`. A future read-only download list in Prepare could replace the adapter. Custom revisions still run with your account's permissions.

## Run the tests

Use the [desktop environment](../README.md#install) from `tools/imager`. Integration tests exercise source staging, release and dependency checks, layout, cache validation and any available local artifacts. Drive tests use simulated devices. Review skipped tests before claiming host coverage.

```powershell
$env:PECTIN_INTEGRATION = '1'
.\.venv\Scripts\python.exe -B -m unittest discover -s tests -v
```

```sh
PECTIN_INTEGRATION=1 .venv/bin/python -B -m unittest discover -s tests -v
```

## Reporting a problem

Include the host OS, CPU, Python version, `git rev-parse HEAD`, any local changes, selected source, image format and size, and the failed stage. For flash or boot problems include the drive, board variant and last successful step. Remove personal paths and identifiers from logs. Keep Apple media, firmware and generated images private.
