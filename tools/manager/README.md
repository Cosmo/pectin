# Pectin Manager · dev4

A SwiftUI utility for a Raspberry Pi running Pectin. It finds the EFI FAT32 BOOT partition on the physical drive backing the running macOS installation. Mounting, unmounting, saving and applying an update request administrator authorization. There is no background service or change to `sudoers`.

## Try it on an existing Pi

1. Copy `PectinManager-dev4-arm64.zip` and its `.sha256` file from a trusted build to the Pi. In that folder, run `shasum -a 256 -c PectinManager-dev4-arm64.zip.sha256`.
2. Extract the ZIP with Archive Utility. Quit any older copy, move `PectinManager.app` to Applications and open it. This development build is ad hoc signed and has no notarization. Keep system protections enabled.
3. Check **Overview** and **Hardware** against the board. Open **Boot Manager** and check the partition identifiers. Stop if the identity is unexpected.
4. Choose **Mount BOOT** and use **Show in Finder**. The app follows the actual mount point, including names like `/Volumes/BOOT 1`. Close open files before **Unmount**. **Diagnostics → Copy Summary** captures the board and BOOT status.

A fresh image can include this same ZIP using [Pectin Imager](../imager/README.md#build-a-disk-image) and **Add App**. This writes the app to Applications on the new APFS Data volume during image creation. Existing installations can use the ZIP directly without flashing.

## Update the kernel and Metal together

1. Shut down the Pi. On Windows or Ubuntu, [stage a paired update](../imager/docs/boot-updates.md#desktop) against this exact installation. Keep the computer's backup and record all six groups of the comparison code. **Stage** leaves the original pair active. If Imager offered **Apply**, Metal already matched and Imager handles the kernel update itself.
2. Boot from the same drive. Open **Software Update**, choose **Mount BOOT** if needed, then **Check Update**. If there is no staged update, check the selected disk in Imager. Never copy a staged folder from another installation.
3. Compare the displayed code with Imager's code on the trusted computer. It shows the first 24 hexadecimal digits of the staged installer's SHA-256. Only confirm a match if all six groups agree. Close files on BOOT and choose **Install…**. Confirm and approve the macOS prompt.
4. Keep power connected. Wait for confirmation that both files were verified and BOOT was unmounted. Restart manually. To verify again, mount BOOT and check the update. **New pair installed** reports the files on disk.
5. To roll back the pair, repeat the check and code comparison and choose **Restore…**. A known mix of old and new files allows only recovery. If verification or rollback fails, keep the Pi running and save the error. Unexpected files or another disk identity block the operation.

Keep the staged folder, launcher and original BOOT settings intact for recovery. The installer makes backup copies and attempts to undo a failed replacement while both volumes remain accessible. FAT32 and APFS do not share an atomic transaction. Power loss or an unbootable Pi may require another computer. Keep separate backups of user data.

Manager validates the staged files against recognized templates, the current drive and the selected kernel. It runs its bundled installer with validated fields, never arbitrary shell code read from BOOT. It checks both pairs and the installed Metal bundle before writing. This workflow is local and does not contact an OTA server.

## Boot Configuration and Backups

Before editing, copy `config.txt` and `cmdline.txt` to another device. Keep the command line on one line. **Save…** checks both files for concurrent edits, verifies a local backup, stages the replacement on BOOT and reads it back. The editor protects the kernel selector, load address, NVRAM directive and system PARTUUID. It cannot establish whether arbitrary firmware settings will boot.

With BOOT mounted, choose **Backups → Restore…** to load a copy into the editor. Review the draft and choose **Save…** to write it. Copies live in `~/Library/Application Support/Pectin Manager/Backups/<BOOT partition UUID>/`. These backups cover configuration files. Use **Software Update** for kernel and Metal recovery.

## Build and test on macOS

Use Xcode or the macOS Command Line Tools with Swift 5.9 or later. From this directory in a Pectin checkout, run

```sh
bash build.sh arm64
bash test.sh        # Intel macOS desktop, including WSM, with Python 3
```

Open `Package.swift` in Xcode for development. Use `build.sh` to package the app with the reviewed [BOOT utility](../storage/boot/), update templates, artwork and notices. The script signs the app, verifies the unpacked ZIP and writes the archive and SHA-256 file under `build/<arch>/`. Changes to bundled scripts require interface and digest review in `NativeBoot.swift` or `PairKit.swift`.

The Intel app uses a simulated BOOT folder in `~/Library/Application Support/Pectin Manager/Simulation`. The test harness uses temporary folders for SwiftUI navigation, edit conflicts, backup restoration and a staged Imager package with signed test executables. Screenshots go to `build/preview/`. Real administrator prompts, disk mounting and subsequent boot require a Pi.

The wordmark comes from [Pectin artwork](../../assets/) and the app icon uses the [Imager mark](../imager/ui/assets/pectin.svg). Board illustrations come from [PectinTypes.bundle](../../platform/PectinTypes.bundle/). See the [credits](../../ACKNOWLEDGMENTS.md#board-pictures) and [Raspberry Pi license](../../third_party/licenses/raspberry-pi.txt).
