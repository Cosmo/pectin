# Credits and source provenance

Pectin Imager is an optional build utility. This directory integrates the standalone prototype at commit f45a7e0. We are grateful to the projects listed here. Their names and artwork identify their work. They do not indicate sponsorship or product approval.

## Pectin

[Cosmo/pectin at 623e4d102a181a5bb1e22eec6123f4776370564e](https://github.com/Cosmo/pectin/tree/623e4d102a181a5bb1e22eec6123f4776370564e) supplied the original runtime, drivers, firmware configuration, release data and build conventions. Its [MIT license](LICENSE), [acknowledgments](https://github.com/Cosmo/pectin/blob/623e4d1/ACKNOWLEDGMENTS.md) and [runtime distribution notes](https://github.com/Cosmo/pectin/blob/623e4d1/docs/runtime.md#runtime-distribution) apply to the relevant material. Preserve Cam396's Project Malum credit for the kernelcache approach and reused work.

This repository carries forward the local Pectin Installer prototype and the build subset of the earlier feature branch (source history through `f40a3a8dbbcfcec58c0a3464695bec97b4af1e6e`). The new checkout neither depends on that branch nor fetches it.

| Upstream or prototype | Local files and changes |
| --- | --- |
| [kernel](https://github.com/Cosmo/pectin/tree/3fe0705/kernel) | [kernel_host.py](engine/native/kernel_host.py) calls [the checkout's kernel builder](../../kernel/build.py) with host compiler adapters. [Kernel helpers](recipes/kernel/) supply Windows binary streams and the conditional Linux support object. |
| [graphics](https://github.com/Cosmo/pectin/tree/3fe0705/graphics) | [graphics.sh, mesa.sh and metal.py](engine/native/) adapt the prototype host recipes derived from `graphics/build.sh`, `third_party/mesa/build.sh` and `graphics/metal/build.py`. They use Pectin's flags, bundle metadata and notices. [Graphics helpers](recipes/graphics/) include the 16 KiB ad-hoc signer and validation for both target architectures. |
| [tools/prepare](https://github.com/Cosmo/pectin/tree/623e4d1/tools/prepare) and [third_party](https://github.com/Cosmo/pectin/tree/623e4d1/third_party) | [Preparation code](recipes/tools/imager_prepare/) uses [the checkout's preparation modules](../prepare/) for geometry, firmware options, Apple component decoding and source selection. Imager adds host adapters and independent read-back checks. [Build recipes](recipes/third_party/) supply the host tool options and locks. |
| Prototype `tools/installer` | [Engine](engine/) retains compiler, packaging, image and verification code. [Frontend](pectin_imager/) owns source isolation, shared plans, storage, CLI and Qt integration. |
| [assets/pectin-black.svg](https://github.com/Cosmo/pectin/blob/623e4d1/assets/pectin-black.svg) | The [application icon](ui/assets/pectin.svg) uses the original fruit group with a square view box. |
| [Device artwork](ui/assets/) | The [catalogue](#catalogue-artwork) uses Raspberry Pi board and storage images. Hardware icons installed on the Pi are Pectin's own renders from Raspberry Pi Ltd’s models. See the [Raspberry Pi model notice](licenses/raspberry-pi.txt). |

## Raspberry Pi Imager

The [upstream Qt interface](https://github.com/raspberrypi/rpi-imager/tree/59702384339f6096b9b84c98935384564a705fd1/src) at commit `59702384339f6096b9b84c98935384564a705fd1` provided the wizard interaction model and the following code. Copyright © 2022 and 2025 Raspberry Pi Ltd. Retain the original notices, modification notices and [Apache License 2.0](licenses/Apache-2.0.txt).

- [ImButton, ImButtonRed and ImTextField](https://github.com/raspberrypi/rpi-imager/tree/59702384339f6096b9b84c98935384564a705fd1/src/qmlcomponents) live in [ui/controls](ui/controls/). The adaptations use local imports, new styling and sizes, Qt's native editing operations, keyboard navigation and accessibility signals. Unused C++-specific dependencies and OS catalogue helpers were removed.
- [CommonStrings.qml](ui/controls/CommonStrings.qml) retains the upstream accessibility name helper. [Style.qml](ui/controls/Style.qml) adapts the color and metric interface to Pectin. The wizard pages and Python backend are local implementations.
- The [setup sidebar](ui/Steps.qml) and [account and SSH pages](ui/Customisation.qml) follow the layout and navigation in [WizardContainer](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/wizard/WizardContainer.qml), [UserCustomizationStep](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/wizard/UserCustomizationStep.qml) and [RemoteAccessStep](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/wizard/RemoteAccessStep.qml). Pectin uses macOS Setup Assistant, Prepare account rules and Remote Login.

## Catalogue artwork

The [hardware model](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/hwlistmodel.cpp) reads icon URLs from Raspberry Pi’s [device list](https://downloads.raspberrypi.com/os_list_imagingutility_v4.json). These Raspberry Pi Ltd images are stored unchanged in [ui/assets](ui/assets/). The USB SVG comes from the same Apache-2.0 Imager revision as the controls. Board artwork retains its original rights.

| Source | Local filename | SHA-256 |
| --- | --- | --- |
| [Pi 5](https://downloads.raspberrypi.com/imager/icons/RPi_5.png) | `RPi_5.png` | `91d98096a897a73a392bd3adf5d9ae60fa727d1fd93d460174a98307c5523a37` |
| [Pi 4](https://downloads.raspberrypi.com/imager/icons/RPi_4.png) | `RPi_4.png` | `c625e888d1bac36c0b1a3531571d86d3c1d483d9b74d30576c097437f4f83c68` |
| [Pi 3](https://downloads.raspberrypi.com/imager/icons/RPi_3.png) | `RPi_3.png` | `b4dcafd09532a1417a236779d21addffcde29cef95fdd055d548ed80580050ff` |
| [USB](https://github.com/raspberrypi/rpi-imager/blob/59702384339f6096b9b84c98935384564a705fd1/src/icons/ic_usb_40px.svg) | `usb.svg` | `b3ef394e8eb6e221b9f47535f03c3bcdadc8c6a1df1a5bba0339dc2662d16cdf` |

### macOS installer icons

The OS picker uses the [icon collection](https://github.com/grahampugh/erase-install/tree/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/icons) maintained by Graham Pugh in **erase-install**, revision `db45e0d1ed85754ef5e906e3f2bc30ea79918c43`. [artwork.py](pectin_imager/artwork.py) downloads the original PNGs without modification into `<workspace>/artwork/` and verifies each SHA-256 before display. These files are outside Git, update packages and disk images. The macOS 28 row uses a generic installer image as a placeholder.

| macOS row | Upstream PNG | Local cache file | SHA-256 |
| --- | --- | --- | --- |
| 27.2.1 and 27 | [Install macOS 27 Golden Gate.png](https://github.com/grahampugh/erase-install/blob/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/icons/Install%20macOS%2027%20Golden%20Gate.png) | `macos-27.png` | `045d0b85b9bbe1f40f7bbc642f4aa8c4b790f97732a55d7eccd9c5fc7558645d` |
| 26 | [Install macOS Tahoe.png](https://github.com/grahampugh/erase-install/blob/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/icons/Install%20macOS%20Tahoe.png) | `macos-26.png` | `09e431a65d226e82916159ccf050254ce00011b0b989f803c119c4c19afe0ef0` |
| 15 | [Install macOS Sequoia.png](https://github.com/grahampugh/erase-install/blob/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/icons/Install%20macOS%20Sequoia.png) | `macos-15.png` | `6948265ecd16fd5a4de51c494dab89da21d7e81efea4de44efff211c3cbae36c` |
| 14 | [Install macOS Sonoma.png](https://github.com/grahampugh/erase-install/blob/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/icons/Install%20macOS%20Sonoma.png) | `macos-14.png` | `bc13f8646ab16c3a41acd78699a93d39defc580c2b33a80e6df93d76a01ddd75` |
| 28 (placeholder) | [Install macOS.png](https://github.com/grahampugh/erase-install/blob/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/icons/Install%20macOS.png) | `macos-generic.png` | `7b7484dde6c9614a7b499b28af18af54f305538eefe1067b3ffbb914ef19b7f2` |

The [repository license](https://github.com/grahampugh/erase-install/blob/db45e0d1ed85754ef5e906e3f2bc30ea79918c43/LICENSE) is Apache License 2.0. The pinned icon directory contains no separate grant for Apple artwork. Apple retains its rights to its installer artwork and trademarks. We found no evidence of an Apple trademark license covering these icons in Pectin. The repository license, attribution, hash verification and on-demand download do not establish permission to use or redistribute them.

Apple's [third-party guidelines](https://www.apple.com/legal/intellectual-property/guidelinesfor3rdparties.html) restrict use of Apple-owned icons in products. Before public distribution, confirm the applicable permissions with [Apple Rights and Permissions](https://www.apple.com/legal/contact/rights-permissions.html) or use original artwork. Keep the artwork cache out of releases.

## Filesystems and tools

- [Project Malum v0.3.6](https://github.com/Cam396/ProjectMalum/tree/189280d3e8c06b48c18d14a49ddf2927a3aa5a79), copyright © 2026 cam396. See [MIT notice](licenses/cam396.txt) and [module and adaptation notes](recipes/third_party/malum/README.md) for APFS creation, FAT32, volume placement and restore archive selection.
- [blacktop/ipsw v3.1.764](https://github.com/blacktop/ipsw/releases/tag/v3.1.764) handles Apple disk image conversion. [volume_tools.py](engine/filesystem/volume_tools.py) records the per-host archives and digests.
- Compiler, Mesa, TF-A, LLVM, SDK, compression and Python tool sources are described for [Windows](recipes/third_party/windows/README.md), [Linux](recipes/third_party/linux/README.md) and [macOS](recipes/third_party/macos/README.md). The output contains runtime notices generated for the pinned build.
- [Qt for Python](https://doc.qt.io/qtforpython-6/) provides PySide6 Essentials and Shiboken6. The optional [wheel lock](requirements-gui.txt) uses PyPI SHA-256 digests for version 6.12.1. The source release carries no Qt binaries. Review the license files in the installed wheels and [Qt licensing terms](https://doc.qt.io/qt-6/licensing.html) before distributing an application with Qt.

Keep Apple inputs, firmware, built drivers and images out of source releases. Review licensing independently for any redistribution.
