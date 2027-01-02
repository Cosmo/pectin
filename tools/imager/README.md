# Pectin Imager

Build **macOS 27.2.1 (26B131)** images for the **Raspberry Pi 5 family**, write and verify a drive, or maintain a Pectin installation. The Windows app runs natively. See [supported hosts and hardware results](docs/compatibility.md#test-results) for the limits of this experimental release.

| I want to… | Start here |
| --- | --- |
| Prepare a new installation | [Install](#install) → [Create a disk image](#build-a-disk-image) → [Flash and verify](#flash-and-verify) |
| Write a previously built image to a spare drive | [Flash existing image](#flash-and-verify) |
| Keep my current installation and update BOOT on a computer | [Update a drive](#update-a-drive) on Windows or Ubuntu |
| Update from the Pi without removing the drive | [Pectin Manager](../manager/README.md#update-over-the-network) |
| Put Manager on an existing Desktop | [Create a Finder alias](../manager/README.md#try-it-on-an-existing-pi) |

> [!WARNING]
> Flashing replaces **all partitions** on the selected drive. Back up important data first. To update an existing Pi, choose **Update a drive** or open Manager on the Pi.

<p align="center"><img src="docs/images/welcome.png" width="540" alt="Pectin Imager start screen"></p>

## Before you start

- Use a spare microSD card, USB SSD or external NVMe drive with 512-byte logical sectors. The minimum capacity is **31,000,000,000 bytes**. A 64 GB drive gives macOS more room. Check [tested boards](../../README.md#tested-boards).
- Allow **100 GB free on the build computer** for the first build and another 26 GB if keeping the full IPSW. Use NTFS, ext4 or APFS for sparse files. Keep the project, workspace and image off the destination drive.
- Use a regular account, a short checkout path without spaces or commas, and internet access for the first build. Only build sources and flash files you trust.

## Install

Use this checkout if you already have it. Otherwise clone the branch in the instructions for your computer. For terminal-only use, stop after `doctor` and follow the [CLI examples](#command-line).

<details>
<summary><strong>Windows x64</strong> · PowerShell</summary>

Install [Git for Windows](https://gitforwindows.org/) and [Python 3.13 x64](https://www.python.org/downloads/windows/). Add Python to PATH and open a new PowerShell window.

```powershell
git clone --branch pectin-imager --single-branch https://github.com/vietnhatthai/pectin.git pectin-imager
cd pectin-imager\tools\imager
python -B pectin-imager doctor
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install --require-hashes -r requirements-gui.txt
python -B pectin-imager gui
```

If `python` selects another version, use `py -3.13`. [Windows toolchain](recipes/third_party/windows/README.md)

</details>

<details>
<summary><strong>Ubuntu x86-64</strong> · Python 3.11–3.14</summary>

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

Only the package setup commands need `sudo`. [Ubuntu toolchain](recipes/third_party/linux/README.md)

</details>

<details>
<summary><strong>macOS</strong> · Intel or Apple silicon</summary>

Install the Xcode Command Line Tools with `xcode-select --install` and [native Python 3.13](https://www.python.org/downloads/macos/). Intel uses a private toolchain. Apple silicon requires [Homebrew](https://brew.sh/) in `/opt/homebrew` and a native arm64 terminal. Setup can install missing formulas. Apple silicon builds still need testing.

```sh
git clone --branch pectin-imager --single-branch https://github.com/vietnhatthai/pectin.git pectin-imager
cd pectin-imager/tools/imager
python3.13 -B pectin-imager doctor
python3.13 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements-gui.txt
python3.13 -B pectin-imager gui
```

[macOS toolchain](recipes/third_party/macos/README.md) · [Original Pectin Prepare workflow](../prepare/README.md)

</details>

Check **Workspace** and **Free** in the `doctor` output. [Choose another workspace](#downloads-and-storage) before the first build if needed. To reopen the app later, repeat only the `gui` command in `tools/imager`.

## Build a disk image

1. Choose **Create a disk image → Raspberry Pi 5 → macOS 27.2.1**. **Local checkout** includes your saved edits. You can also [select a fork, commit or PR](docs/custom-source.md).
2. In **Output**, choose a folder and filename, then review **Pectin Manager**. Use a new name to retain an earlier image. Optionally select an existing IPSW.
3. For a local build, choose **Skip customisation** for Setup Assistant with SSH off, or set up an administrator in [User](docs/images/user-ssh.png) and optionally add an SSH public key in [Remote access](docs/images/remote-access.png). Keep personalized images private.
4. Review the source, output name and app selection. Choose **Build**. Wait for the compressed image to pass read-back verification.

<p align="center"><img src="docs/images/output.png" width="620" alt="Selecting the image name and output folder"></p>

### Include Pectin Manager

| Selection | What happens during the build |
| --- | --- |
| **Latest from GitHub** (default) | Selects the highest stable `manager-vX.Y.Z` release with both ARM64 assets from [the fork](https://github.com/vietnhatthai/pectin/releases). Checks the release digests, ZIP checksum and version. A failed download stops the build. |
| **Local ZIP** | Uses the ARM64 ZIP and adjacent `.zip.sha256` from the same release. Useful for pinning the app version or reusing a download offline. |
| **Skip** | Omits the app and Desktop shortcut. |

With Manager selected, Imager checks the executable and bundle layout, writes `/Applications/PectinManager.app` to APFS Data and adds a Desktop link in the macOS user template. A preconfigured user's Desktop also gets the link. Imager reads back the files, permissions and link target. The macOS packaging step checks the app signature.

Keep the image, its checksum and the **private OTA baseline** recorded in the build log. Rebuilding the same commit produces a different kernel because the device-tree seed changes. To [prepare a signed private feed](../manager/README.md#prepare-a-private-feed) you need the exact baseline for the image you flashed.

[Device picker](docs/images/device.png) · [App options](docs/images/options.png) · [Review screen](docs/images/review.png)

## Flash and verify

Use **Flash and verify** after building or **Flash existing image** for an existing `.img.xz` or `.img`. Flashing an older file preserves its original contents, including its original app selection. Selecting an image never downloads a newer Manager.

1. Keep the verified filesystem tools in the build cache. For an image copied from elsewhere, check its SHA-256 against a trusted digest first. Imager skips a separate full source hash before flashing.
2. Connect the destination. Check the device name and capacity, select it and choose **Next**. Disconnect unrelated drives if identification is uncertain.
3. To replace all partitions, type `ERASE`, choose **Erase and flash** and authorize the system prompt. Sparse Flash expands the installation to the drive size, writes the selected ranges and reads them back. Skipped space can retain old data.
4. Wait for **Drive verified**. Eject safely, connect the drive to the powered-off Pi, then [start the Pi](../prepare/README.md#first-startup). Complete setup or sign in. Open **Pectin Manager** on the Desktop or in Applications.

A generic XZ writer cannot expand APFS for you. WSL can build images and run file-based tests. Use native Windows for a drive managed by Windows.

[Flash dialog](docs/images/flash.png) · [Platform requirements and checks](docs/flashing.md)

## Update a drive

For a working Pi, [Manager OTA](../manager/README.md#update-over-the-network) keeps the drive connected. For offline maintenance, shut down the Pi and connect its drive to a Windows or Ubuntu computer.

Choose **Update a drive → Update Pectin**, select a verified `.boot.zip` or **Build new**, and choose **Check**. Imager reads the installed APFS volume and saves a local recovery archive before writing BOOT.

- **Apply** writes and selects a new kernel when Metal and firmware match.
- **Stage** backs up the installation and copies both versions to BOOT when Metal or firmware changes. [Pectin BOOT v3](docs/boot-updates.md#pectin-boot-v3) carries TF-A, device trees and overlays. Use Manager 0.3.0 or later on the Pi. Save the comparison code. [Install or restore on the Pi](docs/boot-updates.md#finish-a-staged-update-on-the-pi).
- **View files** lists BOOT. **Edit** opens a temporary copy of a startup file. [Saving in the editor writes to BOOT](docs/boot-updates.md#edit-boot-settings).
- **Restore backup** checks a host recovery ZIP against the current installation. [Read the recovery steps](docs/boot-updates.md#recovery) before changing a mixed pair.

This mode cannot add an app or shortcut to an existing account. [Install or link Manager in Finder](../manager/README.md#try-it-on-an-existing-pi) for that task.

## Command line

Run from `tools/imager`. Use `python3` on Ubuntu or `python3.13` on macOS. Run `python -B pectin-imager menu` for a guided build. Each image command below is an independent example.

```sh
# Include the latest stable Manager and keep a separate output file
python -B pectin-imager build-image --manager latest -o build/output/pi5.img.xz

# Pin the Manager archive or omit the app
python -B pectin-imager build-image --manager ../manager/build/arm64/PectinManager-0.2.0-arm64.zip
python -B pectin-imager build-image --no-manager

# Configure an administrator and Remote Login. Enter the password at the prompt.
python -B pectin-imager build-image --account piuser --ssh --ssh-key PATH_TO_KEY.pub

# Build a BOOT package and list drives for review
python -B pectin-imager build-boot
python -B pectin-imager drives
```

See the [BOOT CLI](docs/boot-updates.md#cli) for inspection, review, confirmation and restore commands.

## Downloads and storage

Imager reuses verified inputs and downloads missing IPSW components. Supply `--ipsw /path/to/file.ipsw` to use a local archive or run `python -B pectin-imager download` to keep a full IPSW. The default workspace is `tools/imager/build/`.

| Location in the workspace | What to keep |
| --- | --- |
| `output/` | Verified `.img.xz` and `.boot.zip` files with their adjacent `.sha256` files. TF-A is included in the image. |
| `baselines/` | Private `<kernel SHA-256>.boot.zip` and checksum for each image built with Manager. |
| `recovery/` | Original `.recovery.zip` filenames for attached-drive recovery. |
| `logs/` | Build records, source revision and verification results. Use **Open log** after a failed build. |
| `cache/` | Verified inputs and filesystem tools needed for flash and drive inspection. |

Set `PECTIN_HOME` before launch or choose **App Options → Tools and storage → Edit** to change individual paths.

| PowerShell | Linux or macOS |
| --- | --- |
| `$env:PECTIN_HOME = 'D:\Pectin\build'` | `export PECTIN_HOME="$HOME/pectin-build"` |

[Cache and cleanup](docs/build-cache.md) · [Report a problem](docs/compatibility.md#reporting-a-problem)

## How it works

The desktop and CLI use a temporary source copy. Imager reuses Pectin Prepare's restore and layout code, runs `make timebase` for firmware and calls Pectin's kernel builder. [Architecture and compatibility](docs/compatibility.md#how-imager-builds-an-image)

## Testing

See [how to run the tests](docs/compatibility.md#run-the-tests) and [hardware results](docs/compatibility.md#test-results). Verify first login, Desktop launch and restart on a physical Pi after changing the image.

Thanks to Cam396 for [Project Malum](https://github.com/Cam396/ProjectMalum) and Raspberry Pi Ltd for [Raspberry Pi Imager](https://github.com/raspberrypi/rpi-imager). Review [credits and licenses](ACKNOWLEDGMENTS.md) and [distribution notes](../../docs/runtime.md#runtime-distribution) before sharing generated files.
