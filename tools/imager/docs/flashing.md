# Sparse Flash

[Back to the build guide](../README.md#flash-and-verify)

Build once and select the drive when you flash. The same `Pectin-26B131.img.xz` can fill a 32 GB card, a 64 GB card or a 250 GB SSD. Keep its `.sha256` file alongside it. Use **App Options → Flash existing image → Open** to reuse the image.

## Before you write

- Back up the destination. **All partitions will be replaced.** Old data can remain in skipped blocks. Use separate secure erasure if you need to sanitize a drive.
- Use a writable, identifiable external drive with 512-byte logical sectors and at least 31,000,000,000 bytes. Some nominal 32 GB cards are smaller. The upper limit depends on the [pinned APFS writer](../engine/filesystem/volume_tools.py).
- Keep the image, application and workspace on another drive. Use a local filesystem supporting sparse files. The private copy can have the logical size of the entire target. It normally occupies only the unpacked data and metadata.
- Keep the verified Project Malum modules in the build cache. Preparing a drive uses them offline.

| Host | Before confirming |
| --- | --- |
| Windows | Close Explorer windows and files on the target. Allow Administrator access for the write. |
| Linux | Unmount the target partitions. The writer requires a graphical polkit agent, `pkexec` and disk sequence support. |
| macOS | Close files on the target. The helper requests administrator privileges and uses `diskutil` to unmount it. |

The [POSIX helper](../pectin_imager/flash/posix_helper.py) uses [Linux disk sequence and size controls](https://github.com/torvalds/linux/blob/master/include/uapi/linux/fs.h) or [macOS disk geometry and cache controls](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/disk.h). Linux and macOS device access still needs hardware testing. See [test coverage](compatibility.md#test-results).

## Capacity tests

One decoded 26B131 image was fitted successively to these simulated drive capacities on Windows. Each layout preserved the root PARTUUID, kernel and Metal hashes. The APFS free space figures come from the allocation maps before first boot. The range sizes below apply to this build only.

| Drive capacity in bytes | Bytes per write or verification pass | APFS bytes free |
| ---: | ---: | ---: |
| 32,000,000,000 | 18,066,029,056 | 11,308,982,272 |
| 63,887,638,528 | 18,119,821,824 | 43,142,385,664 |
| 64,000,000,000 | 18,119,834,112 | 43,255,619,584 |
| 250,059,350,016 | 18,141,256,192 | 229,293,522,944 |

The 250 GB case also completed a write and readback of 12 data ranges plus the GPT regions on a temporary NTFS file. A second scan found the same allocation map. Hardware boot testing of the resized installation is pending.

## Checks and limitations

1. **Select the drive** and choose **Next**. Check its path, model and capacity. Type `ERASE` and choose **Erase and flash**. Closing the dialog before confirmation skips all image processing.
2. **Image preparation** starts after confirmation. Imager rechecks the drive, unpacks XZ once and fits the private copy to the device. A matching raw image opens directly. You can cancel during preparation. A change to the selected file identity or timestamp, an XZ decoding error or an invalid GPT stops the operation before the writer starts.
3. **Fit APFS** preserves volume data, UUIDs and the BOOT root binding. The [resizer](../pectin_imager/flash/resize.py) reproduces the container metadata with the pinned writer, regenerates the checkpoint and allocation maps, moves iBoot to the aligned end and places the backup GPT at the last sector. First boot requires no resize script.
4. **Write and verify** cover the same [allocated ranges](../pectin_imager/flash/ranges.py), including allocated blocks containing zeros. Small gaps may be merged. The [writer](../pectin_imager/flash/sparse.py) flushes the payload and backup GPT before publishing the primary GPT and empty Pectin Store. It reads each written range back and checks its offset, length and bytes with SHA-256. Skipped space is outside this check. Eject manually after **Drive verified**.

The build still verifies its output and publishes a `.sha256` file. Flashing skips both the source SHA-256 scan and a second read of the unpacked image. Device verification compares the written ranges to the data sent to the drive. It cannot establish the authenticity of an imported file. For a transferred image, compare the checksum against a trusted copy separately.

Only fresh, supported installer layouts can be fitted. A legacy raw image or a larger fixed-size archive needs a drive at least as large as its original logical size. A generic writer will preserve the template size. This feature cannot grow an existing installation in place.

If preparation fails, check the archive, checksum, build cache and free space. If writing fails or the drive disconnects, keep it out of the Pi, inspect the flash log, reconnect it and repeat preparation and verification.
