# Update an attached Pectin drive

Use Windows x64 or Ubuntu x86-64. Shut down the Pi, unplug the drive and connect it to the computer. Keep a separate copy of important data. Imager backs up the active kernel and BOOT settings. Paired updates also save the installed Metal executable. These backups do not cover your documents or the whole disk.

## Desktop

<p align="center"><img src="images/update-drive.png" width="560" alt="Choose a BOOT package for an attached drive"></p>

1. Choose **Update a drive**. Check the disk name and capacity. Selecting a disk reads BOOT and macOS automatically. If only one external disk is connected, Imager selects it. On Ubuntu, choose **Mount** if prompted.
2. Choose **View files** for a read-only list of names and sizes in BOOT and its overlays folder. Use **Refresh** after reconnecting a disk or changing it outside Imager.
3. Choose **Update Pectin**. Use the latest `.boot.zip`, **Browse** for another package or **Build new**. Keep its matching `.sha256` beside it.
4. Choose **Check**. Review the selected drive and the proposed change. The next button depends on the installed Metal driver.

| Button | What happens |
| --- | --- |
| **Apply** | Metal matches. Imager saves a backup on this computer, writes a separate kernel and switches the BOOT selector last. |
| **Stage** | Metal changes. Imager saves a backup on this computer and copies both pairs to a verified `Pectin-...` folder on BOOT. The original pair stays active. Finish on the Pi. |

Wait for verification, close open files, unmount BOOT if you mounted it and safely eject the drive.

### Finish a staged update on the Pi

Record the six groups of the comparison code on the staging computer. They represent the first 24 hexadecimal digits of the installer SHA-256. Keep the staged files and BOOT settings unchanged. Never reuse a staged folder from another installation. Boot the Pi from the same drive.

#### Pectin Manager

1. Open [Pectin Manager dev4](../../manager/README.md) and select **Software Update**. Choose **Mount BOOT** if necessary. The app follows the actual mount point automatically.
2. Choose **Check Update**. Verify the code against the one on the staging computer. Stop if it differs. If no update appears, check that **Stage** finished on this drive.
3. Close open files on BOOT. Confirm the match, choose **Install…** and authorize the change. Wait for verification and unmount before restarting manually.
4. To undo the change, mount BOOT, check the package and compare the code again. Choose **Restore…**. If the installed files are a mixture of the two known pairs, restore before restarting.

#### Terminal

[Mount BOOT](../../../docs/runtime.md#maintaining-the-boot-volume). Open Terminal as your usual user. Leave Terminal in your home folder so that it does not hold BOOT open. If macOS uses another mount point, quote the actual path in all commands, for example `bash "/Volumes/BOOT 1/update.sh" check`.

Check the files first. This leaves BOOT mounted.

```sh
bash /Volumes/BOOT/update.sh check
```

After a successful check, install the new pair. Approve the administrator prompt when asked.

```sh
bash /Volumes/BOOT/update.sh install
```

Restart manually only after the installer confirms the requested pair and unmounts BOOT. To undo the update later, mount BOOT again and run the following command.

```sh
bash /Volumes/BOOT/update.sh restore
```

Keep the staged folder and PC backup. If verification or rollback fails, keep the Pi running and retain the error message.

Imager publishes [the launcher](../pectin_imager/boot/launch-pair.sh) at `BOOT/update.sh` last. It checks the selected folder's installer against its embedded SHA-256 and runs it from memory. No manual copy is needed. Use only drives you trust. To check the launcher itself, compare `shasum -a 256 /Volumes/BOOT/update.sh` with the launcher digest printed by the host CLI.

For an older staged pair, select the same package and choose **Check** and **Stage**. Imager verifies the existing folder before adding the launcher. It refuses to overwrite an unrelated or edited `update.sh`. The root command always refers to the last pair selected for staging.

The [Pi installer](../pectin_imager/boot/install-pair.sh) verifies the running system and physical store, settings, firmware, both kernels and both signed bundles. It checks ordinary copies with `codesign` because the [installed bundle](../../prepare/install.sh) links to its executable on Data. It keeps the link and unchanged resources intact. It backs up both active files locally before switching the executable and then the kernel. It reads the pair back after remounting BOOT. A failure during replacement triggers an attempt to undo both changes while the volumes are accessible.

### Edit BOOT settings

- Choose **Edit** next to `config.txt` or `cmdline.txt`. Imager opens a temporary copy in Notepad on Windows or the default text editor on Ubuntu. Run Imager as a regular user.
- **Save in the editor to write to BOOT.** Keep the original filename. A changed save, including editor autosave, triggers validation, a local recovery copy and read-back verification. Wait for **Saved and verified**. Each change can prompt for administrator approval. Close the editor and choose **Done** to remove the temporary copy.
- Closing without saving leaves BOOT unchanged. **Discard** drops a failed edit and keeps any earlier verified saves. To undo a saved change, use **Restore backup**. Keep the command line on one line with the original root PARTUUID. Leave the kernel selector and NVRAM mapping intact.
- A changed disk, kernel, firmware or BOOT setting invalidates the editing session. Reconnect the original drive, refresh and reopen the file. Imager checks the boot requirements but cannot validate every firmware option.

Windows may deny Explorer access to an EFI partition even with a drive letter. Imager reads BOOT through a dedicated administrator helper. **View files** and **Edit** work without assigning a letter. **Mount** assigns a letter and **Unmount** removes it. Neither operation changes the partition type or Windows permissions. On Ubuntu, UDisks mounts BOOT and polkit authorises the helper. Manual edits outside Imager bypass its checks and backups.

## CLI

From `tools/imager`, use `python3` on Ubuntu. Replace `3` with the current external drive ID, such as `sdb`. Use a trusted checkout and packages you built or reviewed. An adjacent checksum detects corruption but cannot authenticate the publisher.

```sh
python -B pectin-imager build-boot
python -B pectin-imager drives
python -B pectin-imager boot 3
python -B pectin-imager boot 3 --package build/output/Pectin-26B131.boot.zip
```

Review the result. To write, repeat the last command with `--confirm CODE` using the displayed code. Changing the drive, installation, input file or settings invalidates the review. The same check and confirm sequence applies to text changes and restores.

```sh
python -B pectin-imager boot 3 --show config.txt
python -B pectin-imager boot 3 --config edited-config.txt
python -B pectin-imager boot 3 --cmdline edited-cmdline.txt
python -B pectin-imager boot 3 --restore PATH_TO_BACKUP.recovery.zip
```

Use `boot 3 --mount` and `boot 3 --unmount` for filesystem access. Run `setup` once if the verified APFS reader is missing from the cache.

## Recovery

If a write fails while the original volume is accessible, Imager attempts to undo its own selector change. After a disconnect or power loss, reconnect the same drive and choose **Refresh**, then **Restore backup**. Select the matching copy in `build/recovery/`, choose **Check**, then **Restore**. Backup names start with the local date, time and first eight characters of the system partition UUID. Keep the filename intact. A pending marker indicates an interrupted operation. Restore checks the system partition UUID, Metal and firmware and refuses to overwrite unrelated later edits.

For a **paired backup**, Imager reads the driver on APFS Data. If a switch stopped halfway, **Repair BOOT** installs the saved kernel matching that driver. When Metal is already new, this can select the new kernel to get a matching pair. Finish the rollback on the Pi using the displayed `restore` command. Unknown files or changed settings stop recovery.

Windows and Ubuntu never write to the installed APFS container. The FAT and APFS switches cannot form one atomic transaction. If a matched new pair cannot boot, Windows alone cannot undo a Metal replacement. Recovery then requires access to Data from a working macOS environment or an independent backup.

The Pi does not automatically roll back a failed boot. FAT32 has no transaction journal. Power loss can damage the filesystem itself. If BOOT cannot be read, stop and recover the drive from a separate backup. Do not reflash over data you need to keep.

## Compatibility

[Pectin BOOT v2](../engine/core/boot_package.py) carries a kernel, its signed Metal executable and a manifest. The installer comes from the local Imager checkout. Older v1 packages contain only the kernel and manifest and require an exact Metal match. Rebuild a v1 package from the same source to include the driver. The [reader](../pectin_imager/boot/media.py) checks both GPTs, the BOOT partition and the 26B131 System/Data volume group. The [transaction](../pectin_imager/boot/transaction.py) compares the Metal bundle, signed slices, kernel trust records, device trees, TF-A and NVRAM layout. TF-A embeds its build time. The comparison substitutes the target timestamp in memory and checks the entire resulting binary against the manifest. The on-drive firmware stays untouched.

A [paired update](../pectin_imager/boot/paired.py) requires unchanged bundle resources and allows only the expected Metal signature record replacements. Changes to the layout, firmware, NVRAM mapping or signed resources require a separate migration. BOOT needs room for both pairs, two temporary kernel copies and a safety margin. Staging preserves Pectin Store, APFS, iBoot, NVRAM and all active BOOT files.

The older `build-update` command produces a different archive for the original Pi-side installer. It cannot be applied with the attached-drive workflow.
