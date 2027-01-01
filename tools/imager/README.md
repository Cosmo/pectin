# Pectin Imager

Build **macOS 27.2.1 (26B131)** for the **Raspberry Pi 5 family** on Windows x64, Ubuntu x86-64 or macOS. The desktop app can also flash and verify a drive. Windows runs natively without WSL.

**Experimental.** Images built on Windows and Ubuntu both booted successfully on a physical Raspberry Pi after flashing. See [test results and limitations](docs/compatibility.md#test-results).

[Install](#install) · [Build](#build-a-disk-image) · [Flash](#flash-and-verify) · [Update](#update-a-drive) · [CLI](#command-line) · [Storage](#downloads-and-storage)

<p align="center"><img src="docs/images/welcome.png" width="540" alt="Create an image, flash an existing image or update a drive"></p>

## Before you start

- Use a spare microSD card, USB SSD or external NVMe drive with 512-byte logical sectors. **64 GB** is a good starting point. See [tested boards](../../README.md#tested-boards).
- Budget **100 GB free on the build computer** for the first build. Allow another 26 GB if you keep a full IPSW. Use a workspace on NTFS, ext4 or APFS for sparse temporary files.
- Use a regular account, an internet connection and a short project path without spaces or commas. Keep the project, workspace and image on a different drive from the flash target.

## Install

Choose your build computer. For terminal-only use, stop after `doctor` and follow the [CLI examples](#command-line).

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

1. Choose **Create a disk image**, then **Raspberry Pi 5** and **macOS 27.2.1**. The default **Local checkout** includes saved edits. Only build code you trust. [Use a fork, commit or PR](docs/custom-source.md).
2. In **Output**, keep `Pectin-26B131.img.xz` or enter a different name. Optionally change the folder or supply a local IPSW. The image includes [Pectin Manager](../manager/README.md) by default. Keep **Latest from GitHub**, select **Local ZIP** with its matching `.zip.sha256` beside it, or choose **Skip**.
3. For a local build, choose **Skip customisation** to use Setup Assistant with SSH off. To personalise the image, enter a username and password in [**User**](docs/images/user-ssh.png), then choose **Next**. In [**Remote access**](docs/images/remote-access.png), you can enable SSH and choose a public key. Keep personalised images private.
4. Review your settings and choose **Build**. Leave the drive disconnected until you are ready to flash.

<p align="center"><img src="docs/images/output.png" width="620" alt="Choosing a file name and output folder"></p>

Check the application on the review screen. The build worker selects the highest stable `manager-vX.Y.Z` release with both ARM64 assets from [the fork](https://github.com/vietnhatthai/pectin/releases). It verifies the GitHub asset digests, ZIP checksum and version. A failed download stops the build. Use a local ZIP for offline or reproducible builds, or explicitly skip Manager. Imager checks the ZIP digest, ARM64 executable and bundle layout, then verifies the app files and executable permissions on the new APFS Data volume. The macOS packaging step verifies the signature. Imager saves a private paired ZIP in `build/baselines/<kernel SHA-256>.boot.zip` under the Imager home for future OTA signing. Preserve the file matching the kernel hash in the build log. A fresh kernel includes a new device-tree seed, even when rebuilding the same commit. Never redistribute these archives. On first boot, open Pectin Manager from Applications. To add it to an existing installation, copy the app there on the Pi without flashing.

[Device picker](docs/images/device.png) · [App options](docs/images/options.png) · [Review screen](docs/images/review.png)

Keep the image and its `.sha256` together in `build/output/`. TF-A is included in the image. Rebuilding with the same name replaces the previous pair after verification. Choose another name to keep both builds.

## Flash and verify

One image fits multiple drive sizes. **Sparse Flash** sizes APFS to the drive before writing. Use Pectin Imager for this step. A generic XZ writer cannot expand the installation.

> [!WARNING]
> Flashing replaces **all partitions**. Back up the drive first. Data in skipped space may remain recoverable. Only flash images you trust. Imager verifies builds and written ranges but skips a full source checksum before flashing.

1. Connect an external drive with at least **31,000,000,000 bytes** and 512-byte logical sectors. Keep the verified filesystem tools in the build cache.
2. Choose **Flash and verify** or **Flash existing image**. Select the drive and choose **Next**.
3. Check the device name and capacity. Type `ERASE`, choose **Erase and flash** and approve the system prompt.
4. Wait for **Drive verified**, eject safely and connect the drive to the powered-off Pi. Turn it on and complete [first startup](../prepare/README.md#first-startup).

[Flash dialog](docs/images/flash.png) · [Platform requirements and checks](docs/flashing.md)

## Command line

Run from `tools/imager`. Use `python3` on Ubuntu or `python3.13` on macOS. Run `python -B pectin-imager menu` for a guided build or choose one command below.

```sh
# Reuse the default name
python -B pectin-imager build-image

# Latest from GitHub (default), a pinned local release, or a build without the app
python -B pectin-imager build-image --manager latest
python -B pectin-imager build-image --manager ../manager/build/arm64/PectinManager-0.2.0-arm64.zip
python -B pectin-imager build-image --no-manager

# Optional new administrator and Remote Login. Enter the password at the prompt.
python -B pectin-imager build-image --account piuser --ssh --ssh-key PATH_TO_KEY.pub

# Keep a separate copy
python -B pectin-imager build-image -o build/output/pi5.img.xz
```

## Downloads and storage

Imager reuses verified inputs and downloads missing IPSW components. Use `--ipsw /path/to/file.ipsw` for a local archive or `python -B pectin-imager download` to keep the full IPSW.

The default workspace is `tools/imager/build/`. Set `PECTIN_HOME` before launch to choose a different folder, or change individual paths in **App Options → Tools and storage → Edit**.

| PowerShell | Linux or macOS |
| --- | --- |
| `$env:PECTIN_HOME = 'D:\Pectin\build'` | `export PECTIN_HOME="$HOME/pectin-build"` |

If a build stops, choose **Open log** or check `logs/` in the workspace. [Cache and cleanup](docs/build-cache.md) · [Report a problem](docs/compatibility.md#reporting-a-problem)

## Update a drive

On **Windows or Ubuntu**, choose **Update a drive**, select the disk, pick a trusted `.boot.zip` or **Build new**, then **Check**. Imager backs up the current files on this computer.

- **Apply** updates BOOT directly when Metal matches.
- **Stage** copies both kernel and Metal versions to BOOT. Save the comparison code and computer backup. Use [Pectin Manager or Terminal on the Pi](docs/boot-updates.md#finish-a-staged-update-on-the-pi) to check, install or restore the pair.
- **View files** lists BOOT even when Explorer denies access. **Edit** opens a temporary copy of `config.txt` or `cmdline.txt`. [Saving in the editor writes the change to BOOT](docs/boot-updates.md#edit-boot-settings).

[Instructions, CLI and recovery](docs/boot-updates.md)

## How it works

The desktop and CLI build from a temporary copy of your checkout. Imager reuses Pectin Prepare’s restore and layout code, runs `make timebase` for firmware and calls Pectin’s kernel builder. [Architecture and compatibility](docs/compatibility.md#how-imager-builds-an-image)

## Testing

[Build and hardware results](docs/compatibility.md#test-results) · [Run the tests](docs/compatibility.md#run-the-tests)

Thanks to Cam396 for [Project Malum](https://github.com/Cam396/ProjectMalum) and Raspberry Pi Ltd for [Raspberry Pi Imager](https://github.com/raspberrypi/rpi-imager). Review [credits and licenses](ACKNOWLEDGMENTS.md) and [distribution notes](../../docs/runtime.md#runtime-distribution) before sharing generated files.
