# Pectin Imager

Build **macOS 27.2.1 (26B131)** for the **Raspberry Pi 5 family** on Windows x64, Ubuntu x86-64 or macOS. The desktop app can also flash and verify a drive. Windows runs natively without WSL.

**Experimental.** Images built on Windows and Ubuntu both booted successfully on a physical Raspberry Pi after flashing. See [test results and limitations](docs/compatibility.md#test-results).

[Install](#install) · [Build](#build-a-disk-image) · [Flash](#flash-and-verify) · [CLI](#command-line) · [Storage](#downloads-and-storage)

## Before you start

- Use a spare microSD card, USB SSD or external NVMe drive with 512-byte logical sectors. **64 GB** is a good starting point. See [tested boards](../../README.md#tested-boards).
- Budget **100 GB free on the build computer** for a first 32 GB image. Allow another 26 GB if you keep a full IPSW. Larger images and flashing can require more space.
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

1. Select **Raspberry Pi 5** and **macOS 27.2.1**. The default **Local checkout** includes saved edits. Only build code you trust. [Use a fork, commit or PR](docs/custom-source.md).
2. In **Storage**, select a drive. This reads its capacity without writing to it. Keep **Full** to use all available space, or choose **Enter size** to build without a drive attached.
3. In **Image Options**, choose **Fast flash (.img)** for local use or **Compressed (.img.xz)** for a smaller file. You can also select a local 26B131 IPSW and output path.
4. Choose **Next**, review the size and destination, then **Build**. Imager sets up the toolchain and fetches missing inputs. At **Done**, select **Open folder** or continue to flashing.

<p align="center"><img src="docs/images/storage.png" width="620" alt="Choosing the full capacity of a 63.89 GB SD card and the output format"></p>

[Device picker](docs/images/device.png) · [App options](docs/images/options.png) · [Review screen](docs/images/review.png)

The default output is `build/output/`. Keep the image and its `.sha256` together. The image already includes TF-A. You can leave the separate `.tf-a.bin` in the output folder.

## Flash and verify

> [!WARNING]
> Flashing replaces **all partitions**. Back up the drive first. Sparse Flash can leave old data in skipped space. A smaller image leaves extra space unallocated. [How sizing works](docs/flashing.md#smaller-images-on-larger-drives)

1. For **Standard** (default), [prepare Raspberry Pi Imager 2.1.0](docs/flashing.md#prepare-the-writer). Windows also offers experimental [Sparse Flash](docs/flashing.md#sparse-flash-on-windows) using the existing build cache.
2. Choose **Flash and verify** or **App Options → Flash existing image → Open**. Select the drive, choose a flash mode on Windows and choose **Check image**.
3. Confirm the device path, model and capacity. Type `ERASE`, choose **Erase and flash** and approve the system prompt.
4. Wait for **Drive verified**, eject safely and connect the drive to the powered-off Pi. Turn it on and complete [first startup](../prepare/README.md#first-startup). Remote Login starts off.

[Flash dialog](docs/images/flash.png) · [Writer checks and recovery](docs/flashing.md#checks-and-limitations)

## Command line

Run from `tools/imager`. Use `python3` on Ubuntu and `python3.13` on macOS. The CLI builds files only. Run `python -B pectin-imager menu` for a guided build, or choose **one** example below.

```sh
# Match the only connected external drive and export .img.xz
python -B pectin-imager build-image --detect-size
```

```sh
# List drives, then replace 3 with the ID of your target
python -B pectin-imager drives
python -B pectin-imager build-image --disk 3 -o build/output/pi5.img
```

```sh
# Build a 32 GB image without a connected drive
python -B pectin-imager build-image --size 32000000000 -o build/output/pi5-32.img.xz
```

Manual sizes are bytes, at least 31,000,000,000 and divisible by 512. Check the actual capacity of a nominal 32 GB card. Omit `-o` to choose an unused name automatically.

## Downloads and storage

Imager reuses verified inputs and downloads missing IPSW components. Use `--ipsw /path/to/file.ipsw` for a local archive or `python -B pectin-imager download` to keep the full IPSW.

The default workspace is `tools/imager/build/`. Set `PECTIN_HOME` before launch to choose a different folder, or change individual paths in **App Options → Tools and storage → Edit**.

| PowerShell | Linux or macOS |
| --- | --- |
| `$env:PECTIN_HOME = 'D:\Pectin\build'` | `export PECTIN_HOME="$HOME/pectin-build"` |

If a build stops, choose **Open log** or check `logs/` in the workspace. [Cache and cleanup](docs/build-cache.md) · [Report a problem](docs/compatibility.md#reporting-a-problem)

## Build a Pi update

**Use a disk image for Pectin `ef493f5`.** The signed Metal resources changed. `build-update` creates a package that can replace only the kernel and Metal executable on an exact [53baed0 baseline](engine/core/reference.py). For a [compatible earlier source](docs/custom-source.md#command-line), extract the package on the Pi and run `bash update.sh check` before installing. Stop if the check fails.

## How it works

The desktop and CLI build from a temporary copy of your checkout. Imager reuses Pectin Prepare’s restore and layout code, runs `make timebase` for firmware and calls Pectin’s kernel builder. [Architecture and compatibility](docs/compatibility.md#how-imager-builds-an-image)

## Testing

[Build and hardware results](docs/compatibility.md#test-results) · [Run the tests](docs/compatibility.md#run-the-tests)

Thanks to Cam396 for [Project Malum](https://github.com/Cam396/ProjectMalum) and Raspberry Pi Ltd for [Raspberry Pi Imager](https://github.com/raspberrypi/rpi-imager). Review [credits and licenses](ACKNOWLEDGMENTS.md) and [distribution notes](../../docs/runtime.md#runtime-distribution) before sharing generated files.
