# Pectin Imager

Build macOS 27.2.1 (26B131) for Raspberry Pi 5 from Windows x64, Linux x86-64 or macOS on Intel or Apple silicon. This experimental tool is separate from [pectin-prepare](../prepare/README.md). It does not replace the Mac workflow or install anything on the Pi during a build.

## Start

Use a normal user account with Git and Python 3.11 or later. From the Pectin repository root on Windows, run

```powershell
cd tools/imager
python -m venv .venv
.venv\Scripts\python -m pip install --require-hashes -r requirements-gui.txt
python -B pectin-imager gui
```

On Linux and macOS use `python3` and `.venv/bin/python`. Check the [Ubuntu prerequisites](recipes/third_party/linux/README.md#preparing-ubuntu) or [macOS build tools](recipes/third_party/macos/README.md) first. The launcher finds the local virtual environment. The CLI works without Qt.

## Build a disk image

```sh
python -B pectin-imager doctor
python -B pectin-imager drives
python -B pectin-imager build-image --disk DRIVE_ID
```

Replace `DRIVE_ID` with a listed identifier. This reads the drive size only. For offline sizing use `--size 63887638528` instead. The builder publishes the image, matching update, TF-A and SHA-256 files in `build/output/`. Use a spare drive and review [flashing and verification](docs/flashing.md) before writing.

The desktop follows **Device → OS → Storage → Review → Build**. Only the Raspberry Pi 5 family and macOS 27.2.1 (26B131) are selectable. Dimmed entries are placeholders. Under **Image Options**, use **Fast flash** for a local sparse `.img` or **Compressed** for portable `.img.xz`. The CLI defaults to XZ. For raw output use `--output build/output/pi.img`.

The slider starts at 32 decimal GB and ends at the exact drive capacity. Slightly smaller nominal 32 GB cards use their measured capacity. Choose **Full** to use the whole drive or lower the slider to leave space unallocated. A smaller image can also be flashed to a larger drive. Imager places the backup GPT in the last sector of the destination and keeps the original partitions unchanged. The iBoot container follows APFS, so growing the installation on first boot would require moving a live partition. No boot service or partition mover is installed.

Sparse files keep long zero ranges unallocated on supporting filesystems such as NTFS. Copying one to another filesystem can allocate its full length. A smaller image needs a temporary sparse copy for a larger drive. The writer still processes the full address range. See the [64 GB on 250 GB analysis](docs/flashing.md#smaller-images-on-larger-drives). Over 64 GB this may take several minutes. Speed and ETA are estimates based on the [writer’s whole percentage points](https://github.com/raspberrypi/rpi-imager/blob/v2.1.0/src/cli.cpp), restarted for verification. See [file and drive checks](docs/flashing.md).

## Build a Pi update

```sh
python -B pectin-imager build-update
```

In the desktop app choose **App Options → Build → Pi update → Save**. The archive targets the exact `53baed0` baseline recorded in [reference.py](engine/core/reference.py). It carries the kernel and PectinMetal. Additional firmware and BOOT settings require separate review. Extract the archive on the Pi and run `bash update.sh check` from the extracted directory before deciding whether to install.

### Repeated builds

The GUI and CLI can reuse the last locally compiled PectinMetal bundle for both image and update builds. The first local build fills the cache. Look for `Verified cached PectinMetal` in the log. Every build still compiles the kernel and its drivers and verifies the pair. Custom GitHub builds always compile from scratch.

Use `python -B pectin-imager build-update --no-build-cache` for a clean comparison. The same switch works with `build-image`. Verified downloads remain available. See [cache keys, storage and measurements](docs/build-cache.md).

## Source and host tools

**Local checkout** is the default in both interfaces. Imager reads the files in the Pectin repository that contains this tool, including saved changes and new source files. Run `python -B pectin-imager source` to check the path and Apple profile. No branch lookup, checkout, commit ID or Pectin download is needed. Changing branches or editing a driver before the next build changes its inputs. Use a trusted checkout. Build scripts run with your user permissions.

The [26B131 profile](profiles/26B131.json) checks the Apple configuration and restore manifest independently of Git history. The worker copies [build inputs](pectin_imager/source.py) to a temporary directory, excluding the Imager workspace, downloads and generated files. The private copy uses LF for text from Windows checkouts and retains the original Raspberry Pi license bytes. A missing profile or a collision with an Imager helper stops the build.

[Host tools](engine/native/) provide compiler names, target flags, Metal packaging and signing. Imager uses Pectin's existing driver generator, boot packer, firmware configuration and dependency recipes. It adds no source patches. Pectin's own Mesa and TF-A build steps still run on private dependency trees. The [preparation helpers](recipes/tools/imager_prepare/) handle offline disk geometry, downloads and restoration. See [credits and host requirements](ACKNOWLEDGMENTS.md) and [runtime distribution](../../docs/runtime.md#runtime-distribution). On Apple silicon, setup can install missing Homebrew formulas.

For a separate experiment, choose **App Options → Source → Edit** or use [an explicit GitHub source](docs/custom-source.md). This is the only mode that asks you to review a Git commit.

## Downloads and storage

The OS picker caches [installer icons](ACKNOWLEDGMENTS.md#macos-installer-icons) in `build/artwork/` when first opened. It checks their SHA-256 digests and remains usable offline.

Set `PECTIN_HOME` before launching to move the entire workspace. Or run `python -B pectin-imager config show` and `python -B pectin-imager config set cache PATH`. Choose paths without spaces or commas for tools and scratch. Reuse a local restore archive with `--ipsw PATH`. Otherwise the worker fetches required components. Use `download` for a complete IPSW, `setup` for tools and `cache list` for inventory. Preview `cache clean volumes` before adding `--apply`. Never clean shared inputs during another build.

**Windows disk space.** A 32 GB image can require considerably more working space than its final size. In a Windows 11 VM, 75.3 GB free after downloading the full IPSW was insufficient during readback. With the verified volumes already cached, the successful retry used at least 56.7 GB of additional free space. The final sparse file occupied 18.2 GB on NTFS. Allow extra space for temporary files and verification, or keep the full IPSW on a separate volume. The default selective download avoids keeping a second copy of the installer.

## Testing

Run `python -B -m unittest discover -s tests -v` here with the GUI environment. Set `PECTIN_INTEGRATION=1` to include the source sandbox and filesystem fixtures. Tests use regular files and mocked device discovery. A verified image does not certify a Pi boot.

### 26B131 validation

The following x86-64 guests each exported a 32 GB raw image, a Pi update and TF-A. Readback checked the SHA-256 sidecar, both GPTs, BOOT, the root PARTUUID, iBoot and APFS contents. Each guest also passed 16 simulated flash tests, three layout tests and 13 offscreen Qt tests.

| Guest | Download and build path |
| --- | --- |
| Windows 11 Pro, Hyper-V | Full IPSW. A retry after a disk-space error used the verified volumes and Metal from the first attempt. |
| Ubuntu 26.04.1, Hyper-V | Selective download with the private LLVM 18 and AArch64 binutils libraries. |
| macOS 26.7.5, WSM Intel | Selective download with a fresh Intel toolchain. Native `codesign` also verified the Metal bundles from the two Windows [cache measurements](docs/build-cache.md#windows-measurement). |

This run did not cover Apple silicon, real USB writes, physical readback, installation on a Pi or booting a Pi. The flash tests use a substitute writer and simulated drives.
