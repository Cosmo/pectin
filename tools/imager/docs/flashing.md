# Flash a Pectin image

**Flashing replaces every partition, including all macOS volumes.** Use a spare card or drive and keep a backup elsewhere. To preserve an existing installation, review [Pi updates](../README.md#build-a-pi-update) instead.

## Prepare the writer

Run Pectin Imager as a regular user. In **Standard** mode (default), the desktop calls the official [Raspberry Pi Imager 2.1.0 release](https://github.com/raspberrypi/rpi-imager/releases/tag/v2.1.0) in CLI mode. You stay in the Pectin window. The operating system handles device authorization. Enter credentials only in its system prompt.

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
4. Confirm the drive selection. On Windows, choose **Standard** or [Sparse Flash](#sparse-flash-on-windows). Choose **Check image**. You can cancel the check. Reopening an image can take several minutes as Pectin reads the entire image.
5. Compare the device path, model and exact byte count with your intended target. To erase it, type `ERASE` and choose **Erase and flash**. Keep the drive connected through the system prompt, writing and verification. Never swap media in the reader during this process.
6. Wait for **Drive verified**. If the OS still shows the drive as mounted, safely eject it. Connect it to the Pi only after verification succeeds.

## Sparse Flash on Windows

**Experimental.** Use a trusted, fresh Pectin image and keep the [pinned Project Malum modules](../engine/filesystem/volume_tools.py) in the build cache. The check runs offline. If the cache is missing or the layout is unsupported, the operation stops. You can select Standard and check the image again.

- **Before confirmation**, Pectin checks the complete source SHA-256 and both GPTs. It reads the BOOT allocation tables and the space manager bitmaps of both APFS containers. The [range planner](../pectin_imager/flash/ranges.py) includes allocated blocks even when they contain zeros. It merges gaps of up to 1 MiB within each partition. The dialog shows the estimated GB per pass.
- **After you type ERASE**, the [Windows helper](../pectin_imager/flash/win_helper.py) requests Administrator access for one operation. It uses a read-locked source handle, rechecks the drive, opens the physical disk and [locks its volumes](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ni-winioctl-fsctl_lock_volume). Close files and Explorer windows on that drive before starting.
- **Writing and verification** use the same ranges. The [writer](../pectin_imager/flash/sparse.py) flushes the payload and backup GPT before writing the first 2 MiB, including the primary GPT and empty Pectin Store. It flushes again, reads back each range and checks SHA-256 over its offset, length and bytes. Progress uses the transferred bytes per pass. The range digest in the log differs from the full image checksum.
- **Skipped space is neither erased nor verified.** Previous contents may be recoverable. Use Standard for full-device readback. Safely eject the drive yourself after Sparse Flash succeeds.

## Smaller images on larger drives

A 64 GB image on a 250.06 GB drive leaves about 186.06 GB unallocated. Both modes keep the original partition sizes, offsets, GUIDs and BOOT root binding. They adapt the protective MBR and GPT headers and place the backup GPT at the [end of the physical drive](https://uefi.org/specs/UEFI/2.9_A/05_GUID_Partition_Table_Format.html). There is no first-boot resizing. Use **Full** at build time to use the entire drive.

**Standard** prepares a temporary drive-sized sparse file when required. The [Raspberry Pi Imager CLI](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/cli.cpp#L154-L174) receives the uncompressed SHA-256 and writes and verifies the full logical length. **Sparse Flash** reads a raw image directly and generates the two GPT regions in memory. Both modes unpack XZ imports to a temporary sparse file before confirmation. Allow room for the occupied image data.

## Checks and limitations

- The drive must fit the uncompressed image, be at least 31,000,000,000 bytes and use 512-byte logical sectors. Check the actual byte count. A nominal 64 GB card can be smaller than a 64 GB image.
- Pectin lists external drives using Windows storage metadata, Linux `lsblk` and sysfs, or macOS `diskutil` and I/O Registry. It excludes ambiguous identities and checks the selection again before writing. Avoid readers that assign different cards the same identity.
- Each confirmation authorizes one attempt. If a write fails, the drive may be unusable. There is no automatic retry or rollback. Check the connection, power and permissions. Review `<workspace>/logs/flash-*.log` and redact personal paths before sharing.
- [Testing and limitations](compatibility.md#test-results) distinguish simulated transfers from physical hardware tests.
