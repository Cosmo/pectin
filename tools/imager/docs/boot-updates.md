# Update a Pectin drive without reflashing

For macOS 27.2.1 (26B131) on Raspberry Pi 5. Start with the task you want to complete.

| Goal | Where to start | When the change takes effect |
| --- | --- | --- |
| Keep the drive in the Pi | [Pectin Manager → Software Update](../../manager/README.md#update-over-the-network) with a signed private feed | After installation and restart |
| Update a drive connected to a computer | [Imager → Update a drive](#desktop) on Windows x64 or Ubuntu x86-64 | At next boot for **Apply**, after installation on the Pi and restart for **Stage** |
| Change firmware or startup options | [Edit BOOT settings](#edit-boot-settings) or [Manager → Boot Configuration](../../manager/README.md#boot-configuration-and-backups) | At next boot |
| Undo a change | [Recovery](#recovery) | After restoring and restarting |
| Install Manager or add its Desktop shortcut to an existing account | [Use Finder on the Pi](../../manager/README.md#try-it-on-an-existing-pi) | Immediately |

> [!WARNING]
> **Flash** replaces every partition. Use it only for a [new installation](../README.md#flash-and-verify). Updating BOOT preserves the installed macOS volume and does not install applications. Keep a separate backup of personal data.

## Pectin BOOT v3

Use **Pectin Manager 0.3.0 or later** on the Pi for v3. Install the ARM64 app before staging an update. Keep the existing installation and its backup. If an older package reports `armstub8-2712.bin differs`, rebuild from the trusted source under a new output name. A v2 ZIP contains only firmware hashes, so renaming it or changing the manifest cannot supply the missing files.

The [v3 package](../engine/core/boot_package.py) includes the kernel, signed Metal executable and the bytes and SHA-256 of each supported firmware file. It covers TF-A, five board device trees and three base overlays. The profile for `1d1e353` adds four audio overlays under `overlays/` for HiFiBerry DAC, I²S DAC, MAX98357A and Google Voice HAT. Installing the files leaves audio configuration unchanged.

A firmware update preserves the selected kernel path, `config.txt`, `cmdline.txt`, `nvram.bin`, unrelated overlays, partition table and macOS installation. Only the Pi replaces the existing Metal executable on APFS Data. The update leaves your Raspberry Pi EEPROM alone.

## Desktop

Shut down the Pi completely, move the drive to the build computer and open [Pectin Imager](../README.md#install) as a regular user. Keep the computer and drive powered throughout the operation.

<p align="center"><img src="images/update-drive.png" width="560" alt="Selecting a BOOT package for the attached drive"></p>

1. Choose **Update a drive**. Confirm the device name and capacity even if the only external drive was selected automatically. On Ubuntu, choose **Mount** when prompted. Use **Refresh** after reconnecting.
2. Check the detected macOS installation. **View files** lists BOOT and its overlays without editing anything.
3. Select **Update Pectin** and choose a trusted `.boot.zip` with its matching `.sha256` file. Use **Browse** to select a specific build or **Build new** to generate one.
4. Choose **Check**. Review the drive, current kernel and proposed change. Continue only if they match the intended installation.

| Result | What to do |
| --- | --- |
| **Already installed** | The kernel, Metal and firmware match the package. No write is needed. |
| **Apply** | Metal and firmware match. Imager backs up BOOT, verifies a separate kernel and switches the selector in `config.txt` last. Wait for verification, eject and boot the Pi. |
| **Stage** | Metal or firmware changes. Imager saves a paired backup and verifies both versions in a `Pectin-…` folder on BOOT. Record the comparison code. [Finish on the Pi](#finish-a-staged-update-on-the-pi). |
| **Already staged** | The original pair is still active. Use the existing verified folder and comparison code. |
| Incompatible package | Stop and check the build, firmware, signed resources and drive identity. Keep the current installation intact. |

Keep the computer's recovery ZIP. Close open files, unmount BOOT if mounted and safely eject the drive. Reconnect it to the powered-off Pi.

### Finish a staged update on the Pi

Boot from the same drive with the original settings. **Stage** leaves the current kernel and Metal active. The six groups on **Finish on your Pi** represent the first 24 hexadecimal digits of the staged installer's SHA-256. Compare all six groups with the trusted computer. Stop on a mismatch.

#### Pectin Manager

1. Open **Software Update** in [Pectin Manager](../../manager/README.md). Choose **Mount BOOT** if necessary, then **Check Imager Package…**.
2. At **Ready to install**, compare the code, confirm the match and close any files open on BOOT. Choose **Install…** and approve the administrator prompt.
3. Wait for verification of all files and unmount. Restart manually. A later check showing **Installed on disk** confirms the files on disk.
4. For rollback, remount BOOT, check the same package, compare the code again and choose **Restore…**. A known mixed pair requires recovery before restart.

Keep the staged folder, launcher and settings intact. Never copy a staged folder between installations. If the package is missing, confirm that staging completed on this drive.

#### Terminal

[Mount BOOT](../../../docs/runtime.md#maintaining-the-boot-volume) and leave your shell in your home directory. Substitute the actual mount path, including any suffix such as `/Volumes/BOOT 1`. Check first as your normal user.

```sh
bash "/Volumes/BOOT/update.sh" check
```

If the check succeeds, choose **one** action. Approve the administrator prompt. Wait for verification and unmount before restarting.

```sh
# Install the staged pair
bash "/Volumes/BOOT/update.sh" install
```

```sh
# Roll back later, after mounting BOOT again
bash "/Volumes/BOOT/update.sh" restore
```

The host CLI prints a separate launcher digest. Compare it with `shasum -a 256 "/Volumes/BOOT/update.sh"` before using Terminal. Imager publishes the [launcher](../pectin_imager/boot/launch-pair.sh) last. It checks the selected [installer](../pectin_imager/boot/install-pair.sh) against its embedded digest. For an older staged folder, check and stage the same package again to add the launcher. Imager refuses an unrelated or edited launcher. The last selected pair controls the root command.

## Edit BOOT settings

On a running Pi use **Boot Configuration** in Manager. For an attached drive, choose **Edit** beside `config.txt` or `cmdline.txt`. Imager opens a temporary copy in Notepad on Windows or the default editor on Ubuntu.

- **Saving in the editor writes to BOOT.** Autosave counts. Keep the filename and wait for **Saved and verified** after each change. Imager validates the change, saves a local recovery copy and reads the file back. Each save can request administrator approval.
- Keep `cmdline.txt` on one line with the original root PARTUUID. Preserve the selected kernel and NVRAM mapping. The checks cannot predict the effect of every firmware option.
- Close the editor and choose **Done** to remove the temporary file. **Discard** drops a failed edit. Earlier verified saves remain active for the next boot. Undo them through **Restore backup**.
- If the drive, settings, firmware or kernel changed, refresh and reopen the file. Manual edits outside Imager bypass its checks.

Windows can restrict Explorer access to an EFI partition. The Imager helper can list and edit BOOT without a drive letter. **Mount** assigns a letter and **Unmount** removes it. On Ubuntu the app uses UDisks and polkit.

## CLI

From `tools/imager`, use `python3` on Ubuntu. Run `setup` once if the APFS reader is missing. Replace `3` with the current external drive ID from `drives` (for example `sdb` on Ubuntu).

```sh
python -B pectin-imager build-boot
python -B pectin-imager drives
python -B pectin-imager boot 3
python -B pectin-imager boot 3 --package build/output/Pectin-26B131.boot.zip
```

Review the proposed change. To authorize it, repeat the last command with `--confirm CODE` using the host review token. The six-group comparison code appears separately when staging. A change to the drive, settings or input invalidates the review. The same review and confirmation sequence applies to edits and restores.

```sh
python -B pectin-imager boot 3 --show config.txt
python -B pectin-imager boot 3 --config edited-config.txt
python -B pectin-imager boot 3 --cmdline edited-cmdline.txt
python -B pectin-imager boot 3 --restore PATH_TO_BACKUP.recovery.zip
```

Use `boot 3 --mount` and `boot 3 --unmount` for filesystem access.

## Recovery

**If verification or rollback fails on a running Pi, keep it powered on and save the error.** The installer checks the physical store, firmware, settings, kernels and signed bundles. It saves the active files and attempts to undo a failed replacement while both volumes remain accessible. FAT32 and APFS cannot commit together. A failed boot has no automatic rollback.

| Last operation | Recovery path |
| --- | --- |
| OTA in Manager | Use **Backups → Pectin system files → Review…** on the Pi. The saved pair works offline. |
| Manager settings edit | Restore a configuration backup into the editor, review it and save. |
| Imager **Apply** or settings edit | Reconnect the same drive, choose **Refresh → Restore backup**, select the matching `.recovery.zip`, then **Check → Restore**. |
| Imager **Stage** | Use the staged package's **Restore…** on the Pi. For an interrupted switch, check the paired recovery ZIP in Imager. |

Imager keeps backups in `recovery/` under the [workspace](../README.md#downloads-and-storage). Keep the complete filename with its timestamp, partition ID prefix and checksum. A pending marker can mean an interrupted operation. Imager checks the system partition identity, firmware, Metal and other settings before restoring. It refuses unrelated edits.

For a v3 firmware change, the host recovery ZIP contains both firmware sets and both kernels, plus the original driver and hashes. **Repair BOOT** uses the Metal driver on Data to select the corresponding kernel and firmware. It can replace missing files or switch known versions. It stops on unknown contents. Restore removes an added overlay only if it was absent in the backup and still matches the target hash. Boot the repaired pair and finish rollback on the Pi. Windows and Ubuntu only read installed APFS. If a matching pair still cannot boot, recover Data from a working macOS environment or use an independent backup. Stop if the filesystem is unreadable.

## Compatibility

- BOOT v2 remains readable and requires matching firmware. A v1 archive requires an exact Metal match. The legacy `build-update` tarball belongs to a separate Pi-side installer.
- The [reader](../pectin_imager/boot/media.py) checks both GPTs, FAT32 BOOT and the 26B131 APFS volume group. The [transaction](../pectin_imager/boot/transaction.py) checks the driver, kernel trust records, device trees, TF-A and NVRAM. It accounts for TF-A build time in memory. A timestamp difference alone leaves the installed stub intact on Imager's matching-firmware path.
- [Paired updates](../pectin_imager/boot/paired.py) require unchanged signed resources. Reserve BOOT space for both sets, temporary kernels and firmware copies. A different NVRAM layout, an unknown destination, an existing conflicting audio overlay or a change to signed resources blocks staging. Use a signed [private feed](../../manager/README.md#prepare-a-private-feed) for on-device delivery.
- Use packages from a trusted source. A checksum beside an archive detects corruption. Anyone able to replace both files can also replace the checksum.
