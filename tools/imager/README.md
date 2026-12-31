# Pectin Imager

Build a **macOS 27.2.1 (26B131)** disk image for the **Raspberry Pi 5** from a Windows PC, Linux PC or Mac. Use the desktop wizard to write and verify a spare drive, or build the files from a terminal.

**No Mac is required** if you have an x86-64 Windows or Linux PC. Building on the Pi itself under Raspberry Pi OS (ARM64) is currently unsupported.

[Install](#install) · [Desktop](#build-a-disk-image) · [Flash](#flash-and-verify) · [CLI](#command-line) · [Storage](#downloads-and-storage) · [Test results](#testing)

<p align="center">
  <img src="docs/images/storage.png" width="720" alt="Pectin Imager on Windows with a 63.89 GB SD card selected, full capacity and raw image output">
  <br><sub>Selecting a drive reads its capacity. Writing requires a separate confirmation. Screenshots use example drives.</sub>
</p>

> [!WARNING]
> Flashing erases the **entire destination drive**, even when the image is smaller. Back up the drive first. Keep the source, workspace and image on another disk.

## Before you start

| What you need | First run |
| --- | --- |
| Raspberry Pi | Start with a Pi 5, 8 GB RAM, a suitable power supply, HDMI display, keyboard and mouse. See [tested boards](../../README.md#tested-boards). |
| Destination | A spare microSD card, USB SSD or externally connected NVMe drive. A 64 GB card is a convenient first target. Use a reader that exposes 512-byte logical sectors. |
| Build computer | For a first 32 GB image, budget **100 GB free** for automatic downloads, tools, scratch files and output. Allow another **26 GB** if keeping a full IPSW on the same volume. [How space is used](#downloads-and-storage) |
| Internet | The first build downloads tools, firmware and the required parts of Apple's restore archive (IPSW). You can supply an existing 26B131 IPSW. |

This is an experimental tool in a fork of Pectin. The original [pectin-prepare](../prepare/README.md) workflow remains available for Apple silicon Macs. Review the [runtime distribution notes](../../docs/runtime.md#runtime-distribution) before sharing any generated files.

## Install

Use a normal account and a short path without spaces or commas. Expand your build computer's instructions. If you already have this branch, skip cloning and open `tools/imager` in your checkout.

For [terminal-only use](#command-line), stop after `doctor`. The virtual environment and Qt are only needed for the desktop.

<details>
<summary><strong>Windows x64</strong> · PowerShell, Git for Windows and Python 3.13</summary>

Install [Git for Windows](https://gitforwindows.org/) and [CPython 3.13 for Windows](https://www.python.org/downloads/windows/) **64-bit**. Include Python on PATH. Open a new PowerShell window in your projects folder. Git supplies Bash. Windows builds run without WSL.

```powershell
git clone --branch pectin-imager --single-branch https://github.com/vietnhatthai/pectin.git pectin-imager
cd pectin-imager\tools\imager
python --version
python -B pectin-imager doctor
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install --require-hashes -r requirements-gui.txt
python -B pectin-imager gui
```

If `python --version` shows another version, use `py -3.13` in place of `python` if the Python launcher is installed. [Windows toolchain details](recipes/third_party/windows/README.md)

</details>

<details>
<summary><strong>Linux x86-64</strong> · Ubuntu desktop</summary>

These commands target an Ubuntu desktop with Python 3.11–3.14. Only the host package installation needs `sudo`. Review the packages before confirming.

```sh
sudo apt-get update
sudo apt-get install --no-upgrade --no-install-recommends git curl make g++ pkg-config libarchive-tools flex bison m4 libexpat1-dev zlib1g-dev python3-venv
git clone --branch pectin-imager --single-branch https://github.com/vietnhatthai/pectin.git pectin-imager
cd pectin-imager/tools/imager
python3 -B pectin-imager doctor
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements-gui.txt
python3 -B pectin-imager gui
```

The [Linux toolchain](recipes/third_party/linux/README.md) uses private copies of LLVM 18, AArch64 GCC and their pinned libraries. If an older installation reports a changed lock, choose a new toolchain folder and run setup again.

</details>

<details>
<summary><strong>macOS</strong> · Intel or Apple silicon</summary>

Install the Xcode Command Line Tools with `xcode-select --install` if needed. Wait for installation to finish. Install a native [Python 3.13](https://www.python.org/downloads/macos/) and check that `python3.13` is available.

- **Intel** uses a private, pinned conda-forge toolchain. System Python 3.9 is too old.
- **Apple silicon** needs native [Homebrew](https://brew.sh/) in `/opt/homebrew`. Use a native arm64 Terminal and Python. Setup can install missing formulas. This path still needs a hardware test.

```sh
xcrun --sdk macosx --show-sdk-path
git clone --branch pectin-imager --single-branch https://github.com/vietnhatthai/pectin.git pectin-imager
cd pectin-imager/tools/imager
python3.13 -B pectin-imager doctor
python3.13 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements-gui.txt
python3.13 -B pectin-imager gui
```

[macOS toolchain details](recipes/third_party/macos/README.md)

</details>

### First launch

1. Check the **Workspace** and **Free** lines from `doctor`. To move downloads and temporary files, [choose a workspace](#downloads-and-storage) before building.
2. The first build sets up missing tools automatically. To check the installation separately, use **App Options → Tools and storage → Edit → Set up tools**.
3. Leave **Source** on **Local checkout** to use the files in this repository, including saved edits. The builder copies them to a private job directory. It does not fetch a replacement checkout. Only build code you trust. For a public fork, commit or pull request, follow the [custom source guide](docs/custom-source.md).

On subsequent runs, open a terminal in `tools/imager` and repeat just the `gui` command. The launcher finds `.venv` automatically.

## Build a disk image

| Device picker | App Options |
| --- | --- |
| [![Device picker with the Raspberry Pi 5 family enabled](docs/images/device.png)](docs/images/device.png) | [![App Options with disk image, tool folders, local source and existing image controls](docs/images/options.png)](docs/images/options.png) |

1. Keep **Disk image** selected in **App Options**. Choose **Raspberry Pi 5**, then **macOS 27.2.1**. Dimmed entries are unavailable.
2. Under **Storage**, select the card or drive. **Full** matches its exact capacity. You can also choose **Enter size** and supply a byte count without attaching a drive.
3. Open **Image Options** to change **Save as**, choose a local IPSW or switch formats. **Fast flash (.img)** skips decompression when writing. **Compressed (.img.xz)** saves space when storing or transferring the image.
4. Select **Next** and check the source, capacity and destination folder. Choose **Build**. You can stop at **Done** and use **Open folder** to find the files.

<p align="center"><img src="docs/images/review.png" width="610" alt="Review shows a local checkout, the exact size in bytes, an automatic IPSW download and the image path"></p>

The output folder contains the image and its matching `.tf-a.bin`, each with a `.sha256` file. Keep each checksum next to its file. A fresh installation uses only the image. Build a [Pi update](#build-a-pi-update) separately for compatible revisions.

### Choosing a smaller size

A **64 GB** installation on a **250 GB** SSD leaves roughly **186 GB unallocated**. Pectin adjusts the backup GPT to the end of the physical drive before writing. Raspberry Pi Imager still writes and verifies the full 250 GB. The extra space stays outside APFS after boot. Use **Full** if you want macOS to use the drive's full capacity. [How larger drives are handled](docs/flashing.md#smaller-images-on-larger-drives)

## Flash and verify

The desktop uses the official [Raspberry Pi Imager 2.1.0](https://github.com/raspberrypi/rpi-imager/releases/tag/v2.1.0) writer. You can build files without installing it.

| Host | Before writing |
| --- | --- |
| Windows | Install that version in its default location, `%ProgramFiles%\Raspberry Pi Ltd\Imager`. |
| Linux | Use a graphical session with `lsblk`, `/usr/bin/pkexec` and a polkit authentication agent. Pectin downloads and verifies the pinned CLI AppImage on the first check. |
| macOS | Copy the official application to `/Applications/Raspberry Pi Imager.app`. |

1. Disconnect other removable drives. Click **Flash and verify** after building, or **App Options → Flash existing image → Open** to reopen an image with its adjacent checksum.
2. Select the destination and click **Check image**. Pectin checks the SHA-256 and both GPT copies. Allow time for decompression or a larger drive.
3. **Check the device path, model and exact byte count again.** To discard everything on this drive, type `ERASE`, choose **Erase and flash** and approve the system prompt if one appears.
4. Keep the drive connected until **Drive verified**. Eject it safely, connect it to the powered-off Pi and turn it on. Leave the Pi powered during [first startup](../prepare/README.md#first-startup). Complete Setup Assistant locally. Remote Login starts off.

<p align="center"><img src="docs/images/flash.png" width="610" alt="Flash and verify dialog before confirmation, showing the image and the selected SD reader's exact capacity"></p>

If verification fails, keep the Pi powered off and check **Open log**. There is no automatic rollback. See [writer checks and recovery guidance](docs/flashing.md#checks-and-limitations).

## Command line

Run these examples from `tools/imager`. Replace `python` with `python3` on Ubuntu or `python3.13` on macOS. The CLI builds and checks files. Use the [desktop](#flash-and-verify) to write a drive.

```sh
python -B pectin-imager menu
```

For a scripted build, check the host and list external drives first.

```sh
python -B pectin-imager doctor
python -B pectin-imager source
python -B pectin-imager setup
python -B pectin-imager drives
```

Choose **one** sizing method. The drive ID is the first field from `drives`, for example `3`, `sdb` or `disk4`. Replace the example ID with your own. The drive supplies the capacity. All output goes to files on the build computer.

```sh
# Match one specific drive and export an uncompressed image
python -B pectin-imager build-image --disk 3 -o build/output/pi5.img

# Read the size of the only connected external drive and export .img.xz
python -B pectin-imager build-image --detect-size

# Build a 32 GB image without a connected drive
python -B pectin-imager build-image --size 32000000000 -o build/output/pi5-32.img.xz
```

Use a size divisible by 512, at least 31,000,000,000 bytes and no larger than the target. A nominal 32 GB card may expose fewer than 32 billion bytes. Prefer the detected size. Explicit output names must be unused, including the TF-A and checksum names. Omit `-o` to let Pectin choose a free name.

### Build a Pi update

**Use a disk image for `ef493f5`.** Its signed Metal resources have changed since `53baed0`. The updater replaces only the kernel and the Metal executable. It checks the notices before downloading inputs and checks all sealed resources before packaging.

For a [compatible earlier revision](docs/custom-source.md), choose **App Options → Build → Pi update → Save** or run

```sh
python -B pectin-imager build-update
```

The package contains the kernel and PectinMetal for an installation matching the **exact [53baed0 baseline](engine/core/reference.py)**. The macOS version alone is insufficient. Extract the archive on the Pi and run `bash update.sh check` inside the extracted directory. Stop if the check fails. The build itself changes nothing on the Pi.

## Downloads and storage

The default workspace is `tools/imager/build/`. Use **App Options → Tools and storage → Edit** for individual paths. For a separate workspace, set `PECTIN_HOME` **before launching** in the same shell. The setting applies to both interfaces.

| Shell | Example |
| --- | --- |
| PowerShell | `$env:PECTIN_HOME = 'D:\Pectin\build'` |
| Linux or macOS | `export PECTIN_HOME="$HOME/pectin-build"` |

| Folder | Contents |
| --- | --- |
| `output/` | Images, updates, TF-A and checksums |
| `downloads/` | Optional full IPSW, about 25.6 GB |
| `cache/` | Verified components, extracted volumes, firmware and source archives |
| `tools/`, `packages/` | Installed toolchain and package downloads |
| `compiled/` | Verified Metal bundle for repeat builds |
| `tmp/`, `logs/` | Per-job scratch space and diagnostic logs |

**How much free space?** The [image preflight](engine/filesystem/builder.py) checks for 30 GiB of cache space when volumes are missing, 18 GiB of scratch space and 17 GiB for output. It adds reservations on the same filesystem. These are minimum checks. A 32 GB Windows test ran out of space during readback with 75.3 GB free at the start of the build. On retry with volumes cached, the final file occupied 18.2 GB on NTFS and the job consumed at least 56.7 GB at peak. Larger drives can require much more. Copying a sparse file can allocate its full logical size.

**Reusing downloads.** With **Automatic**, Pectin reuses cached inputs or an IPSW in the configured downloads folder, then requests missing components as needed. To keep a complete archive, choose **Download IPSW** under **Tools and storage** or run `download`. To use an existing file elsewhere, pass `--ipsw` to either build command.

```sh
python -B pectin-imager config show
python -B pectin-imager config set download-dir build/ipsw
# Optional full download
python -B pectin-imager download
python -B pectin-imager cache list
python -B pectin-imager cache clean volumes
```

The last command previews cleanup. Review the list while builds are idle, then add `--apply` only if you want to remove the verified volumes. They will be needed again for a future image. Keep the cache private. See [repeat builds](docs/build-cache.md) for invalidation and `--no-build-cache`.

## Testing

### Windows native on Pectin `ef493f5`

The CLI built a 32,000,000,000-byte `.img` from the local checkout with cached Apple inputs and a private Windows x64 toolchain. The sparse file occupied 18.16 GB on NTFS. The build verified the complete image SHA-256 on readback. A separate read of the finished file checked both GPT copies, BOOT, the root PARTUUID, 32 KiB NVRAM, TF-A, kernel, APFS volume groups and the signed Metal executable on Data.

The image build produced no update archive. The separate two-file updater rejected the changed Metal resources before compilation. This run covered file creation and verification on Windows. Physical flashing, Pi startup, Linux and macOS builds still need testing for this revision.

### Earlier builds

Before the image and update workflows were separated, three x86-64 guests each built a **32 GB raw image**, an update and TF-A. Each image passed independent SHA-256 readback, primary and backup GPT checks, BOOT and root PARTUUID checks, and validation of APFS, iBoot, Preboot and Cryptex contents.

| Build host | Image build | Readback and checks | Conditions |
| --- | ---: | ---: | --- |
| Windows 11 Pro, Hyper-V | 7 min 18 s | 54 s | Successful retry after freeing space. Reused verified volumes and Metal from the first attempt. |
| Ubuntu 26.04.1, Hyper-V | 11 min 41 s | 41 s | Selective download with private LLVM 18 and AArch64 binutils libraries. |
| macOS 26.7.5, Intel WSM | 32 min 53 s | 76 s | Selective download with a fresh Intel toolchain. |

The Windows and Mac tests used `d3d8138`. Ubuntu included the Linux toolchain fix in `e7ad655`. Times exclude initial tool installation. Download and cache conditions differed. On the Windows host, two [update builds](docs/build-cache.md#windows-measurement) took **340 s** and **52 s**. Native macOS `codesign` accepted both Windows Metal bundles and the Intel Mac bundle.

An earlier Windows prototype built and flashed an image based on `623e4d1`. The VM tests used simulated drives and a substitute writer. Each guest passed 16 flash tests, three layout tests and 13 offscreen Qt tests. These VM runs did not cover physical writes, USB readback, Pi startup, update installation or Apple silicon builds.

<details>
<summary>Run the tests locally</summary>

Use the GUI virtual environment from the installation steps. The tests use temporary files and mocked device detection. Enable integration checks to include source staging and local artifact verification.

```powershell
$env:PECTIN_INTEGRATION = '1'
.\.venv\Scripts\python.exe -B -m unittest discover -s tests -v
```

```sh
PECTIN_INTEGRATION=1 .venv/bin/python -B -m unittest discover -s tests -v
```

For a bug report, include the host OS, CPU, Python version, Pectin revision, image format, requested size and the failed stage. Remove personal paths and identifiers from logs. Keep Apple media, firmware and build artifacts out of issue attachments.

</details>

## How it works

The [desktop and CLI](pectin_imager/) share build plans. Each job runs in a [private copy of the checkout](pectin_imager/source.py). [Pectin Prepare](../prepare/) supplies Apple component selection, partition layout and BOOT configuration. [Integration tests](tests/test_integration.py) compare the download URLs and checksums with the Prepare release catalog and runtime dependencies. The [Makefile](../../Makefile) drives TF-A through `make timebase`, including the checkout's ordered patches. [Pectin's kernel builder](../../kernel/build.py) compiles and packs the kernel with the selected host tools.

Apple silicon uses `make graphics`. Intel Macs, Windows and Linux use cross-compilation recipes for Metal. Imager handles tool setup, verification, offline filesystem creation and export. The [build cache](docs/build-cache.md) can reuse a verified Metal bundle. A fresh image is independent of the update baseline.

Thanks to **Cam396** for [Project Malum](https://github.com/Cam396/ProjectMalum) and the filesystem tools, and to **Raspberry Pi Ltd** for [Raspberry Pi Imager](https://github.com/raspberrypi/rpi-imager). See [credits, sources and licenses](ACKNOWLEDGMENTS.md).
