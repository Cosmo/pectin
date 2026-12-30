# Credits and source provenance

Pectin Imager is an optional build utility. This directory integrates the standalone prototype at commit f45a7e0. We are grateful to the projects listed here. Their names and artwork identify their work. They do not indicate sponsorship or product approval.

## Pectin

[Cosmo/pectin at 623e4d102a181a5bb1e22eec6123f4776370564e](https://github.com/Cosmo/pectin/tree/623e4d102a181a5bb1e22eec6123f4776370564e) supplied the original runtime, drivers, firmware configuration, release data and build conventions. Its [MIT license](LICENSE), [acknowledgments](https://github.com/Cosmo/pectin/blob/623e4d1/ACKNOWLEDGMENTS.md) and [runtime distribution notes](https://github.com/Cosmo/pectin/blob/623e4d1/docs/runtime.md#runtime-distribution) apply to the relevant material. Preserve Cam396's Project Malum credit for the kernelcache approach and reused work.

This repository carries forward the local Pectin Installer prototype and the build subset of the earlier feature branch (source history through `f40a3a8dbbcfcec58c0a3464695bec97b4af1e6e`). The new checkout neither depends on that branch nor fetches it.

| Upstream or prototype | Local files and changes |
| --- | --- |
| [kernel](https://github.com/Cosmo/pectin/tree/3fe0705/kernel) | [kernel_host.py](engine/native/kernel_host.py) follows the preparation stages in `kernel/build.py` with a host C compiler and calls Pectin's driver generator, finalizer and packer. [Kernel helpers](recipes/kernel/) supply Windows binary streams and the conditional Linux support object. |
| [graphics](https://github.com/Cosmo/pectin/tree/3fe0705/graphics) | [graphics.sh, mesa.sh and metal.py](engine/native/) adapt the prototype host recipes derived from `graphics/build.sh`, `third_party/mesa/build.sh` and `graphics/metal/build.py`. They use Pectin's flags, bundle metadata and notices. [Graphics helpers](recipes/graphics/) include the 16 KiB ad-hoc signer and validation for both target architectures. |
| [tools/prepare](https://github.com/Cosmo/pectin/tree/623e4d1/tools/prepare) and [third_party](https://github.com/Cosmo/pectin/tree/623e4d1/third_party) | [Preparation code](recipes/tools/imager_prepare/) retains geometry, firmware options, Apple component decoding and source selection. [Build recipes](recipes/third_party/) supply the host tool options and locks. |
| Prototype `tools/installer` | [Engine](engine/) retains compiler, packaging, image and verification code. [Frontend](pectin_imager/) owns source isolation, shared plans, storage, CLI and Qt integration. |
| [assets/pectin-black.svg](https://github.com/Cosmo/pectin/blob/623e4d1/assets/pectin-black.svg) | The [application icon](ui/assets/pectin.svg) uses the original fruit group with a square view box. |
| [Catalogue icons](ui/assets/) | The board, system and storage SVGs are drawn for Imager. Hardware icons installed on the Pi are Pectin's own renders from Raspberry Pi Ltd’s models. See the [Raspberry Pi model notice](licenses/raspberry-pi.txt). |

## Raspberry Pi Imager

The [upstream Qt interface](https://github.com/raspberrypi/rpi-imager/tree/59702384339f6096b9b84c98935384564a705fd1/src) at commit `59702384339f6096b9b84c98935384564a705fd1` provided the wizard interaction model and the following code. Copyright © 2022 and 2025 Raspberry Pi Ltd. Retain the original notices, modification notices and [Apache License 2.0](licenses/Apache-2.0.txt).

- [ImButton, ImButtonRed and ImTextField](https://github.com/raspberrypi/rpi-imager/tree/59702384339f6096b9b84c98935384564a705fd1/src/qmlcomponents) live in [ui/controls](ui/controls/). The adaptations use local imports, new styling and sizes, Qt's native editing operations, keyboard navigation and accessibility signals. Unused C++-specific dependencies and OS catalogue helpers were removed.
- [CommonStrings.qml](ui/controls/CommonStrings.qml) retains the upstream accessibility name helper. [Style.qml](ui/controls/Style.qml) adapts the color and metric interface to Pectin. The wizard pages and Python backend are local implementations.
- The optional [flash workflow](pectin_imager/flash/) invokes the unmodified [Raspberry Pi Imager 2.1.0 CLI](https://github.com/raspberrypi/rpi-imager/blob/v2.1.0/src/cli.cpp) from a [separate release](https://github.com/raspberrypi/rpi-imager/releases/tag/v2.1.0). The upstream application manages device access and verification. No Imager executables or privileged helpers are bundled. See [platform checks and removal](docs/flashing.md) and the [upstream license](https://github.com/raspberrypi/rpi-imager/blob/v2.1.0/license.txt).

## Filesystems and tools

- [Project Malum v0.3.6](https://github.com/Cam396/ProjectMalum/tree/189280d3e8c06b48c18d14a49ddf2927a3aa5a79), copyright © 2026 cam396. See [MIT notice](licenses/cam396.txt) and [module and adaptation notes](recipes/third_party/malum/README.md) for APFS creation, FAT32, volume placement and restore archive selection.
- [blacktop/ipsw v3.1.764](https://github.com/blacktop/ipsw/releases/tag/v3.1.764) handles Apple disk image conversion. [volume_tools.py](engine/filesystem/volume_tools.py) records the per-host archives and digests.
- Compiler, Mesa, TF-A, LLVM, SDK, compression and Python tool sources are described for [Windows](recipes/third_party/windows/README.md), [Linux](recipes/third_party/linux/README.md) and [macOS](recipes/third_party/macos/README.md). The output contains runtime notices generated for the pinned build.
- [Qt for Python](https://doc.qt.io/qtforpython-6/) provides PySide6 Essentials and Shiboken6. The optional [wheel lock](requirements-gui.txt) uses PyPI SHA-256 digests for version 6.12.1. The source release carries no Qt binaries. Review the license files in the installed wheels and [Qt licensing terms](https://doc.qt.io/qt-6/licensing.html) before distributing an application with Qt.

Keep Apple inputs, firmware, built drivers and images out of source releases. Review licensing independently for any redistribution.
