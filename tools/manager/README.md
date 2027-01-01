# Pectin Manager

A SwiftUI utility for a Raspberry Pi running Pectin. It finds the EFI FAT32 BOOT partition on the physical drive backing the running macOS installation. Mounting, unmounting, saving and applying an update request administrator authorization. There is no background service or change to `sudoers`.

## Try it on an existing Pi

1. Download `PectinManager-0.2.0-arm64.zip` and its `.sha256` file from the [Manager release](https://github.com/vietnhatthai/pectin/releases/tag/manager-v0.2.0) on the Pi. In that folder, run `shasum -a 256 -c PectinManager-0.2.0-arm64.zip.sha256`.
2. Extract the ZIP with Archive Utility. Quit any older copy, move `PectinManager.app` to Applications and open it. This build is ad hoc signed and has no notarization. Keep system protections enabled.
3. Check **Overview** and **Hardware** against the board. Open **Boot Manager** and check the partition identifiers. Stop if the identity is unexpected.
4. Choose **Mount BOOT** and use **Show in Finder**. The app follows the actual mount point, including names like `/Volumes/BOOT 1`. Close open files before **Unmount**. **Diagnostics → Copy Summary** captures the board and BOOT status.

A fresh image can include this same ZIP using [Pectin Imager](../imager/README.md#build-a-disk-image) by selecting **Latest from GitHub** or **Local ZIP**. This writes the app to Applications on the new APFS Data volume during image creation. Existing installations can use the ZIP directly without flashing.

## Update over the network

Manager checks the [fork's stable releases](https://github.com/vietnhatthai/pectin/releases) when opened and every six hours while running. A badge and an in-app notice lead to **Software Update**. Use **Settings** to turn off automatic checks. Only versioned `manager-vX.Y.Z` releases with both ARM64 assets qualify. Download the ZIP and review the release notes there. Replacing the running ad hoc signed app automatically would need an additional trusted updater. Manager leaves the replacement to the user and macOS.

1. On the Pi, open **Settings → Kernel & Metal server**, paste the address of your [private feed](#prepare-a-private-feed) and choose **Save & Check**. This is separate from the public app release. The address contains no credentials. Use only a trusted network.
2. Open **Software Update → Mount BOOT**. Compare both hashes. **Last verified** uses a previous read until the volume is mounted. **Up to date** requires a match of both files on disk. The OS build, firmware and signed source pair must be compatible. Unknown pairs cannot be installed.
3. Choose **Download & Review**. Manager backs up the installed pair on APFS and verifies both downloads before showing **Install**. Keep BOOT files closed, confirm and authorize the write. Keep power connected until unmount finishes. Restart to use the new pair.
4. **Backups → Review** rechecks a saved pair offline and offers **Restore** when the target or a known mixed pair is installed. After a restore, restart again. Do not restart with mismatched files. The folders under `~/Library/Application Support/Pectin Manager/Updates/<BOOT partition UUID>/` contain both versions and the signed manifest. Keep them for rollback. Allow about 320 MB per transition plus temporary space on both volumes. Keep independent backups in case the Pi will not boot.

Manager never runs downloaded shell code. It uses its own pinned installer, checks the current boot disk and verifies the installed Metal link and both complete bundle signatures. A normal settings edit remains compatible with offline recovery. A change of boot layout can require a different package. Automatic checks never mount a disk or authorize writes. Restart reminders use the current macOS boot session and only track changes made by this account in Manager.

## Prepare a private feed

Use Pectin Imager on the build host to produce a paired BOOT ZIP for the same macOS build (26B131). Keep the previous paired ZIP, the Imager recovery archive for the original pair or the update runtime saved by Pectin Installer. For images with Manager, Imager writes the exact pair to `build/baselines/<kernel SHA-256>.boot.zip`. Use that archive as `--previous` on the next release. Keep the adjacent `.sha256` file with each paired ZIP and Installer runtime. Retain the original name of a recovery ZIP because it carries the checksum. A new build generates a different device-tree seed and cannot substitute for the installed bytes. Use a separate feed directory per transition when supporting more than one baseline. Use Python 3.11+ and OpenSSL 3 with Ed25519 support for publishing. The four Metal bundle files in the compiled ZIP must use the Imager paths. The signing key remains outside the checkout and server directory. The distribution builds pin the matching public key in `Catalog.signingKey`. An independent publisher must provision its own key and build Manager with that public key.

```sh
python3 -B publish_ota.py --previous previous-pair.boot.zip --update new-pair.boot.zip \
  --resources ../imager/build/compiled/metal-win32-AMD64.zip --version build-002 \
  --key /secure/location/manager-ota-ed25519.pem --output build/private-feed
python3 -B serve_ota.py build/private-feed --bind 192.168.1.20
```

Use the actual LAN interface. Supply `--openssl` with a path to the binary if necessary. The publisher validates the kernel and Metal transition and unchanged resources, signs the source and target hashes, and replaces the manifest last. No filesystem paths or installation identifiers from a recovery ZIP are served. Reuse the same address for subsequent transitions. The example server exposes the feed to other LAN clients until stopped. Use a trusted, isolated LAN or private HTTPS hosting. HTTP with literal private IPv4 addresses provides no confidentiality. Manager always verifies the Ed25519 signature, including on HTTPS, and only accepts the signed transition. A server can withhold updates or replay a valid offer for a matching baseline. Each install requires approval. Do not distribute Apple-derived boot images through public releases.

## Install or restore an Imager package on BOOT

1. Shut down the Pi. On Windows or Ubuntu, [stage a paired update](../imager/docs/boot-updates.md#desktop) against this exact installation. Keep the computer's backup and record all six groups of the comparison code. **Stage** leaves the original pair active. If Imager offered **Apply**, Metal already matched and Imager handles the kernel update itself.
2. Boot from the same drive. Open **Software Update**, choose **Mount BOOT** if needed, then **Check Imager Package…**. If there is no staged update, check the selected disk in Imager. Never copy a staged folder from another installation.
3. Compare the displayed code with Imager's code on the trusted computer. It shows the first 24 hexadecimal digits of the staged installer's SHA-256. Only confirm a match if all six groups agree. Close files on BOOT and choose **Install…**. Confirm and approve the macOS prompt.
4. Keep power connected. Wait for confirmation that both files were verified and BOOT was unmounted. Restart manually. To verify again, mount BOOT and check the update. **New pair installed** reports the files on disk.
5. To roll back the pair, repeat the check and code comparison and choose **Restore…**. A known mix of old and new files allows only recovery. If verification or rollback fails, keep the Pi running and save the error. Unexpected files or another disk identity block the operation.

Keep the staged folder, launcher and original BOOT settings intact for recovery. The installer makes backup copies and attempts to undo a failed replacement while both volumes remain accessible. FAT32 and APFS do not share an atomic transaction. Power loss or an unbootable Pi may require another computer. Keep separate backups of user data.

Manager validates the staged files against recognized templates, the current drive and the selected kernel. It runs its bundled installer with validated fields, never arbitrary shell code read from BOOT. It checks both pairs and the installed Metal bundle before writing. This path also works without a network connection.

## Boot Configuration and Backups

Before editing, copy `config.txt` and `cmdline.txt` to another device. Keep the command line on one line. **Save…** checks both files for concurrent edits, verifies a local backup, stages the replacement on BOOT and reads it back. A verified save or restore requires a restart to take effect. The editor protects the kernel selector, load address, NVRAM directive and system PARTUUID. It cannot establish whether arbitrary firmware settings will boot.

With BOOT mounted, choose **Backups → Restore…** to load a copy into the editor. Review the draft and choose **Save…** to write it. Copies live in `~/Library/Application Support/Pectin Manager/Backups/<BOOT partition UUID>/`. These backups cover configuration files. For an OTA backup use **Backups → Kernel & Metal → Review…**. For a package staged on BOOT use **Software Update → Check Imager Package…**.

## Build and test on macOS

Use Xcode or the macOS Command Line Tools with Swift 5.9 or later. From this directory in a Pectin checkout, run

```sh
bash build.sh arm64
python3 -B -m unittest discover -s Tests  # Publisher checks on any build host with Python 3.11+
bash test.sh        # Intel macOS desktop, including WSM, with Python 3
```

Open `Package.swift` in Xcode for development. Use `build.sh` to package the app with the reviewed [BOOT utility](../storage/boot/), update templates, artwork and notices. The script signs the app, verifies the unpacked ZIP and writes the archive and SHA-256 file under `build/<arch>/`. Changes to bundled scripts require interface and digest review in `NativeBoot.swift` or `PairKit.swift`.

The Intel app uses a simulated BOOT folder in `~/Library/Application Support/Pectin Manager/Simulation`. The test harness uses temporary folders for SwiftUI navigation, edit conflicts, backup restoration, a staged Imager package and a loopback OTA download with signed test executables. The server shuts down before offline install and recovery. Screenshots go to `build/preview/`. Real administrator prompts, disk mounting and subsequent boot require a Pi.

The wordmark comes from [Pectin artwork](../../assets/) and the app icon uses the [Imager mark](../imager/ui/assets/pectin.svg). Board illustrations come from [PectinTypes.bundle](../../platform/PectinTypes.bundle/). See the [credits](../../ACKNOWLEDGMENTS.md#board-pictures) and [Raspberry Pi license](../../third_party/licenses/raspberry-pi.txt).
