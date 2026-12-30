# Flash a Pectin image

**Flashing erases the entire selected drive, including all macOS volumes.** Use a spare card or drive and keep a backup elsewhere. To preserve an existing installation, review [Pi updates](../README.md#build-a-pi-update) instead.

## Prepare the writer

Run Pectin Imager as a regular user. The desktop calls the official [Raspberry Pi Imager 2.1.0 release](https://github.com/raspberrypi/rpi-imager/releases/tag/v2.1.0) in CLI mode. You stay in the Pectin window. The operating system handles device authorization. Enter credentials only in its system prompt.

| Host | Setup | What Pectin checks |
| --- | --- | --- |
| Windows x64 | Install the official Imager in `%ProgramFiles%\Raspberry Pi Ltd\Imager`. The writer can request UAC. | SHA-256 of both `rpi-imager.exe` and `rpi-imager-writer.exe`, then the CLI version. |
| Linux x86-64 | Use a native desktop session with `lsblk`, polkit, `/usr/bin/pkexec` and an active graphical authentication agent. Use a workspace that allows executables and hard links. | The first image check downloads `imager-cli_2.1.0_amd64.AppImage` into `<workspace>/imager/` and verifies SHA-256 before running it. Pectin checks the version and availability of `pkexec` for non-root users. |
| macOS Intel or Apple silicon | Copy the official application to `/Applications/Raspberry Pi Imager.app`. Allow macOS to authorize the writer if requested. | `codesign` verifies the application, Apple trust anchor, bundle identifier `com.raspberrypi.rpi-imager` and team `8RDZTRXE62`. Pectin checks the CLI version. |

[Writer pins and launch code](../pectin_imager/flash/writer.py) record the reviewed Windows executables and Linux AppImage digests. The tested macOS `imager_2.1.0.dmg` has SHA-256 `3632c03a55bf31a3d061ce344a70f4bdd5a86104e01605fae4ec2e6a8001a8b8`. Other releases need review before use. Remove Imager through Windows Installed Apps or move its macOS application to the Trash. On Linux, remove just the AppImage from the workspace while idle. The next check will download it again.

## Write and verify

1. Disconnect unrelated removable drives. Keep the image, workspace and application on your computer. Connect the target and close any files on it.
2. Choose **Raspberry Pi 5**, **macOS 27.2.1** with **Disk image** selected in **App Options**. Select the destination on the Storage page. Use **Full** to fill the drive. A smaller size leaves the extra space unallocated. Review the byte count and build. Selecting a drive at this stage only supplies its size to the builder. You can also enter a byte count manually.
3. Choose **Flash and verify** on completion. To reuse a saved image, choose **App Options → Flash existing image → Open**. Keep the adjacent `.sha256` file with each `.img` or `.img.xz`. Only use trusted builds. A checksum supplied with a file cannot establish its origin.
4. Confirm the drive selection and choose **Check image**. You can cancel the check. Reopening an image can take several minutes as Pectin reads the entire image.
5. Compare the device path, model and exact byte count with your intended target. To erase it, type `ERASE` and choose **Erase and flash**. Keep the drive connected through the system prompt, writing, verification and ejection. Never swap media in the reader during this process.
6. Wait for **Drive verified**. If the OS still shows the drive as mounted, safely eject it. Connect it to the Pi only after verification succeeds.

## Smaller images on larger drives

**Current behavior.** A 64 GB installation on the 250.06 GB Lexar leaves about 186.06 GB unallocated. The Pectin application still supplies a full-length sparse file to Raspberry Pi Imager 2.1.0. Sparse allocation saves host storage. Both the write and verification passes still cover the full logical length. Changing the slider limits the installation size.

**Why it works this way.** The [CLI options](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/cli.cpp#L154-L174) accept one file and one device. They provide no offset or range list. The [zero-block optimization](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/downloadthread.cpp#L1189-L1210) is disabled with an expected SHA-256. [Verification](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/downloadthread.cpp#L2548-L2572) covers the contiguous written length. Dropping the checksum or skipping zeros within partitions could leave stale data in the Pectin Store, BOOT or APFS. Writing the original short file alone would leave its backup GPT away from the last LBA required by [UEFI §5.3](https://uefi.org/sites/default/files/resources/UEFI_Spec_2_10_A_July_16.pdf#page=199).

**Research only.** A future range-aware Raspberry Pi Imager would need to handle these two regions within one authorized session. The [geometry test](../tests/test_image.py) uses 512-byte sectors and decimal GB. Positions are byte offsets, with the end excluded.

| Target range | Bytes | Content |
| --- | ---: | --- |
| 0 to 63,999,983,104 | 63,999,983,104 | Updated protective MBR and primary GPT, then all original payload bytes through the alignment padding |
| 63,999,983,104 to 250,059,333,120 | 186,059,350,016 | Skip for both passes. Previous contents may remain recoverable |
| 250,059,333,120 to 250,059,350,016 | 16,896 | 32 sectors of entries and a new backup header at LBA 488,397,167 |

This moves the original image's last 33 sectors rather than appending a second copy. Each pass would cover exactly 64,000,000,000 bytes, about 74.4% fewer bytes than today, excluding device preparation. Elapsed time still depends on the device and requires measurement.

Any implementation must first verify the original image and both GPTs. Preserve partition offsets, lengths, GUIDs and [BOOT root binding](../../../docs/runtime.md). Recompute both header CRCs, validate the table CRCs and bind each expected digest to its offset and length. Hold the whole drive exclusively, flush the payload and backup GPT before publishing the primary GPT, then read back both ranges including the first sectors. Fail on partial I/O, swapped media or a digest mismatch. Report progress against the sum of the ranges. Test boot and repeat boot on the Pi 5 before claiming support. No range writer or post-flash partition repair is active.

## Checks and limitations

- The destination must hold the uncompressed image, be at least 31,000,000,000 bytes and use 512-byte logical sectors. A larger drive works with both `.img` and `.img.xz`. A smaller drive requires a smaller build.
- On a larger target Imager prepares a private sparse file. It keeps the partition entries and GUIDs, updates the protective MBR and GPT headers and moves the backup table to the [end of the destination](https://uefi.org/specs/UEFI/2.9_A/05_GUID_Partition_Table_Format.html). The original image and sidecar stay unchanged. The write checksum covers the adapted bytes, including zeros in the unallocated gap.
- **All previous data is erased.** The extra space stays outside APFS. There is no automatic expansion. The [verified writer](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/downloadthread.cpp#L1189) processes the full device size even for a smaller installation. Allow enough scratch space for the occupied image data on a filesystem with sparse file support.
- The drive list uses Windows storage metadata, Linux `lsblk` and sysfs, or macOS `diskutil` and I/O Registry. Drives with missing or ambiguous identity, system mounts or write protection may be unavailable for flashing. The upstream writer applies its own device restrictions. Avoid using a reader that gives different cards the same identity.
- Pectin checks the image against its sidecar and validates both GPT copies and the raw length. The CLI receives an uncompressed image. XZ imports expand in bounded blocks into a temporary sparse file before confirmation. Cancel, failure and completion release the staging directory. A changed file or drive requires a fresh check.
- Each confirmation authorizes one attempt. Pectin checks the device again immediately before launch. The [Imager CLI](https://github.com/raspberrypi/rpi-imager/blob/v2.1.0/src/cli.cpp) receives the uncompressed SHA-256 and keeps verification, system-disk protection and ejection enabled. **Drive verified** requires verification progress followed by the writer's success message and a zero exit status.
- If a write is interrupted, refused or unverified, open the log and check the drive, permissions, power and connection. A partial write may have destroyed previous data. There is no automatic retry or rollback. Logs are under `<workspace>/logs/flash-*.log`. Redact personal paths before sharing.
- See [testing](../README.md#testing) for the boundary between simulated writes and physical hardware coverage.
