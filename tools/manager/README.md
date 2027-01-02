# Pectin Manager

Pectin Manager runs on the Raspberry Pi. Use it to inspect the running Mac, mount BOOT, edit startup settings and install or restore the kernel, Metal and BOOT firmware. The current update profile targets **macOS 27.2.1 (26B131)**.

[Install](#try-it-on-an-existing-pi) · [Update](#update-over-the-network) · [Restore](#boot-configuration-and-backups) · [Private feed](#prepare-a-private-feed) · [Development](#build-and-test-on-macos)

## First launch

New [Pectin Imager builds](../imager/README.md#build-a-disk-image) include Manager by default. Open **Pectin Manager** on the Desktop or **PectinManager.app** in Applications. The Desktop item points to `/Applications/PectinManager.app`. Keeping the app at this path lets the shortcut follow a replacement.

1. Compare **Overview** and **Hardware** with your board. **Diagnostics → Copy Summary** captures the model, OS build and BOOT status.
2. Open **Boot Manager**. Check the drive and partition identifiers before making changes. Manager follows the EFI FAT32 partition on the physical drive backing the running macOS installation. Stop if the identity looks wrong.
3. Use **Mount BOOT** and **Show in Finder** when you need to inspect files. Manager follows the actual mount point, including names like `/Volumes/BOOT 1`. Close open files before **Unmount**.

macOS requests administrator approval for mounting, unmounting and writing changes. Manager installs no privileged service and leaves `sudoers` unchanged.

## Try it on an existing Pi

**BOOT v3 requires Manager 0.3.0 or later.** If the public release is older, use a trusted [local ARM64 build](#build-and-test-on-macos) with its checksum. Replacing Manager leaves BOOT and saved updates intact.

**Already have the app?** In Finder, open Applications. Hold **Option + Command** while dragging **PectinManager.app** to the Desktop to [create an alias](https://support.apple.com/guide/mac-help/create-and-remove-aliases-on-mac-mchlp1046/mac). Removing the alias leaves the app in Applications. Older home folders do not inherit changes to the new image template.

To install or replace the app without reflashing, download the latest stable `manager-vX.Y.Z` ARM64 ZIP and the matching `.sha256` file from [GitHub Releases](https://github.com/vietnhatthai/pectin/releases). Verify them in the download folder. For example, for [version 0.2.0](https://github.com/vietnhatthai/pectin/releases/tag/manager-v0.2.0) run

```sh
cd "$HOME/Downloads"
shasum -a 256 -c PectinManager-0.2.0-arm64.zip.sha256
```

Require an `OK` result. Quit Manager, unpack the ZIP with Archive Utility and move `PectinManager.app` to Applications. Open it and check **Software Update → Pectin Manager** for the installed version. The app is ad hoc signed and has no notarization. Keep macOS protections enabled.

## Update over the network

**Software Update** separates the app version from the kernel and graphics driver. Automatic checks run on launch and every six hours while Manager is open. A badge and an in-app notice announce an available update. Change automatic checks in **Settings**, or select **Check for Updates** manually. Checks never mount BOOT, install files or restart the Pi.

| Section | Source | What to do |
| --- | --- | --- |
| **Pectin Manager** | Stable `manager-vX.Y.Z` GitHub releases with both ARM64 assets | Review **Release Notes** and choose **Download for ARM64 ↗**. [Replace the app](#try-it-on-an-existing-pi) in Finder. |
| **Pectin system files** | A [private signed feed](#prepare-a-private-feed) for this installation | Download and install the verified set on the Pi. Keep the drive connected. |
| **Package on BOOT** | A pair staged by Pectin Imager | [Compare the six groups](#install-or-restore-an-imager-package-on-boot) and install or restore offline. |

App replacement stays in Finder so the running ad hoc signed app needs no separate privileged updater. **Pectin Manager is up to date** refers to the app alone.

### Install a system update

1. In **Settings → System update server**, enter your private server's base address, including the scheme and port. Choose **Save & Check**. Use a trusted network and a URL without credentials.
2. In **Software Update**, mount BOOT to compare the installed files. **Last verified** is a cached reading. **Up to date** means the on-disk hashes match the feed's target. For BOOT v3 this comparison includes firmware. Manager requires a matching source profile, OS build and NVRAM layout.
3. At **Update available**, select **Download & Review…**. Allow about 320 MB for each saved transition plus working space on Data and BOOT. Manager backs up the installed files on APFS and verifies the downloads before offering installation.
4. Close files on BOOT, confirm **Install** and approve the macOS prompt. Keep power connected. Wait for verification and unmount, then restart manually. Reopen Manager and mount BOOT to check the pair again.

Manager uses its bundled installer, checks the active physical store and Metal link, and validates the signed bundles. A verified write changes the files on disk. The running kernel changes at the next boot. Restart reminders track this account's changes during the current boot session.

> [!IMPORTANT]
> If a change leaves mixed versions, keep the Pi running and restore the saved set before restarting. Save the error if recovery fails. Keep a separate backup of personal data. Power loss between writes to FAT32 and APFS can require recovery from another machine.

## Boot Configuration and Backups

In **Boot Configuration**, edit `config.txt` or `cmdline.txt` with BOOT mounted. Keep the command line on one line. Preserve the selected kernel, load address, NVRAM mapping and root PARTUUID. Choose **Save…** to check for concurrent edits, back up the previous file, write the change and read it back. Restart after a verified save or restore. The editor cannot predict whether every firmware option will boot.

| What changed | How to undo it | What to keep |
| --- | --- | --- |
| Manager configuration | **Backups → Restore…** loads a draft. Review it in the editor and choose **Save…**. | `Backups/<BOOT partition UUID>/` |
| Manager network update | **Backups → Pectin system files → Review…** rechecks the saved pair offline. Choose **Restore** for a known target or mixed pair. | `Updates/<BOOT partition UUID>/` with both versions and the signed manifest |
| Imager stage | **Software Update → Check Imager Package… → Restore…** | Original BOOT folder, launcher and host backup |
| Imager direct edit or **Apply** | [Restore the matching backup on the computer](../imager/docs/boot-updates.md#recovery). | Host `.recovery.zip` |

Manager's local folders are under `~/Library/Application Support/Pectin Manager/`. Keep the entire update folder for offline recovery. An ordinary settings edit preserves OTA recovery. A boot layout change can require a different package.

## Install or restore an Imager package on BOOT

1. [Stage a paired package](../imager/docs/boot-updates.md#desktop) on Windows or Ubuntu. Record all six groups of the code and retain the backup. Imager uses **Apply** when both Metal and firmware already match.
2. Boot the same drive. Choose **Software Update → Mount BOOT → Check Imager Package…**. Compare all six groups with the staging computer. The code identifies the staged installer. Stop if any group differs.
3. At **Ready to install**, confirm the match and choose **Install…**. Approve the prompt. Wait until Manager verifies the pair and unmounts BOOT, then restart.
4. To undo, mount BOOT again, check the package and compare the code. At **Installed on disk**, choose **Restore…**. A known mixed pair only permits recovery. Restart after verification.

Manager validates the disk identity, settings, known templates and file hashes before using its bundled installer. Keep the original staged files and BOOT settings intact. See [Terminal and interrupted update recovery](../imager/docs/boot-updates.md#finish-a-staged-update-on-the-pi).

## Prepare a private feed

This step runs on the build computer. For [BOOT v3](../imager/docs/boot-updates.md#pectin-boot-v3), the publisher produces a signed `Pectin-OTA-2` descriptor. It binds the original and target kernel, Metal and firmware hashes. Manager checks each download against this descriptor and revalidates it during offline recovery. The source TF-A may differ only in its embedded build time when using a build package. Manager saves the actual bytes for rollback.

The original and replacement firmware sets live beside the kernels in `old/boot/` and `new/boot/` in the local backup. Restoring removes only matching overlays introduced by this transition. BOOT v3 leaves settings, NVRAM and other files in place.

Each feed describes **one exact source pair and one target pair**. A fresh build generates a new device-tree seed, even for the same commit. Keep the original files from the image you actually flashed.

| Input | Required artifact |
| --- | --- |
| `--previous` | Imager `build/baselines/<kernel SHA-256>.boot.zip`, a prior paired ZIP, a paired Imager recovery ZIP for the source, or a matching Installer `.update.tar.gz` for legacy OTA only. V3 requires a BOOT ZIP or paired recovery with source firmware hashes |
| `--update` | A new Imager `build-boot` ZIP for 26B131. Rebuild older packages to include firmware |
| `--resources` | The compiled Metal ZIP with the four bundle files in Imager layout |
| `--key` | The private Ed25519 key matching the public key pinned in `Catalog.signingKey` |

Keep the adjacent `.sha256` for each paired ZIP and Installer runtime. A recovery archive carries the checksum in its filename. Use Python 3.11+ and OpenSSL 3 with Ed25519 support. Keep the signing key outside the checkout and feed directory. Independent publishers must build Manager with their own public key. Never distribute the signing key or publish Apple-derived boot images in public releases.

Run from `tools/manager` with paths for your actual build host. Supply `--openssl` if necessary.

```sh
python3 -B publish_ota.py --previous previous-pair.boot.zip --update new-pair.boot.zip \
  --resources ../imager/build/compiled/metal-win32-AMD64.zip --version build-002 \
  --key /secure/location/manager-ota-ed25519.pem --output build/private-feed
python3 -B serve_ota.py build/private-feed --bind 192.168.1.20
```

Choose the computer's actual private LAN address and enter the printed base URL on the Pi. Keep the server running through download. The publisher checks the transition and unchanged resources, signs the source and target hashes, and replaces the manifest last. Use separate directories and URLs for different source pairs.

The example server exposes files to other LAN clients until stopped. Use an isolated LAN or private HTTPS hosting. HTTP to a literal private IPv4 address provides no confidentiality. Manager checks the signature even over HTTPS. A server can withhold a release or replay a valid offer for a matching baseline. Installation always requires approval.

## Build and test on macOS

Use Xcode or the macOS Command Line Tools with Swift 5.9 or later. Open `Package.swift` for development. Run the following commands from `tools/manager`.

```sh
bash build.sh arm64
python3 -B -m unittest discover -s Tests  # Publisher tests also run on Linux and Windows
bash test.sh                             # Intel macOS desktop with Python 3
```

`build.sh` packages the app, [BOOT utility](../storage/boot/), installer templates, artwork and notices. It signs the app, verifies the unpacked archive and writes the ZIP and checksum under `build/<arch>/`. Review the interface and pinned digests in `NativeBoot.swift` or `PairKit.swift` when changing bundled scripts.

The Intel app uses `~/Library/Application Support/Pectin Manager/Simulation`. The harness uses disposable folders for navigation, edit conflicts, restore, staged updates and a loopback feed with signed test executables. It stops the server before offline installation and recovery. Screenshots go to `build/preview/`. Real mount prompts, Desktop behavior and reboot require hardware.

The [wordmark](../../assets/), [Imager icon](../imager/ui/assets/pectin.svg) and [board illustrations](../../platform/PectinTypes.bundle/) ship with the app. See the [credits](../../ACKNOWLEDGMENTS.md#board-pictures) and [Raspberry Pi license](../../third_party/licenses/raspberry-pi.txt).
