# Offline image tools

Pectin Imager uses the host-side modules of [Cam396's Project Malum v0.3.6](https://github.com/Cam396/ProjectMalum/tree/189280d3e8c06b48c18d14a49ddf2927a3aa5a79/core/installer) at commit `189280d3e8c06b48c18d14a49ddf2927a3aa5a79`. Copyright (c) 2026 cam396. See the [upstream MIT license](https://github.com/Cam396/ProjectMalum/blob/189280d3e8c06b48c18d14a49ddf2927a3aa5a79/LICENSE) and [included notice](../../../licenses/cam396.txt).

[volume_tools.py](../../../engine/filesystem/volume_tools.py) pins each module and the license by SHA-256. Downloads stay in a private cache. The loader copies only the reviewed files into a new temporary directory. On Windows, [file_io.py](../../../engine/filesystem/file_io.py) supplies positioned reads and writes to the private reader and writer modules. It preserves the descriptor position and leaves Python’s global OS module unchanged. The modules run on the build host. They are not installed on the Pi.

| Upstream path | Use and modifications |
| --- | --- |
| `core/installer/apfs_read.py`, `apfs_files.py`, `apfs_tree.py`, `apfs_write.py`, `apfs_space.py`, `apfs_xart.py` | Unmodified sources for readers, in-memory file trees, B-trees, APFS writer and allocation verifier. The space reader imports the checksum function from `apfs_xart.py`, credited upstream to Cosmo’s Pectin. No role editing is invoked. |
| `core/installer/fat32.py` | The original formatter creates the root files. [boot.py](../../../engine/filesystem/boot.py) uses its cluster layout and VFAT encoders to add and verify the firmware overlays directory. The downloaded module remains unchanged. |
| [boards/raspberry-pi-5/installer/linux_build.py](https://github.com/Cam396/ProjectMalum/blob/189280d3e8c06b48c18d14a49ddf2927a3aa5a79/boards/raspberry-pi-5/installer/linux_build.py) | [volumes.py](../../../engine/filesystem/volumes.py) adapts the image placement, volume adoption, volume group and relocated cryptex extents from `write_images`, `write_volumes` and `write_isc`. [Pectin's installation profile](https://github.com/Cosmo/pectin/blob/623e4d102a181a5bb1e22eec6123f4776370564e/tools/prepare/install.sh) determines the files, preferences and links. |

The [Pectin builder](../../../engine/filesystem/builder.py) owns disk geometry, firmware, the TF-A timebase patch, kernel and graphics payload, boot arguments and export. It does not run Malum's installer, compile a Malum kernel, or adopt its account, boot and networking configuration. The Pectin Store partition is retained. The System volume receives no file additions. The Metal executable and hardware icons live on Data.

See [Apple File System Reference](https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf) for the APFS structures. This path is restricted to the verified 26B131 restore inputs. A sealed System or a System with snapshots requires a new review.
