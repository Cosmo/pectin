# Acknowledgments

Special thanks to **Cam396** for showing how to adapt an Apple kernelcache for Raspberry Pi in [Project Malum](https://github.com/Cam396/ProjectMalum/tree/a927bb6c66b5605c71ae692988f9a9db268d65f0). Parts of pectin’s kernel translator, drivers and graphics stack build on that work, including the [USB bridge](docs/apple-usb.md#source-and-credit), fixed shader recipes, GPU programs, [Rosetta 2 support](docs/rosetta.md), the emulation of [complex-number](kernel/translation/complex_float.h) and [unaligned atomic](kernel/translation/unaligned.h) instructions and selected [HDMI settings and register write sequences](drivers/display/hdmi_kms_bcm2712.cpp). [Cam396’s license notice](third_party/licenses/cam396.txt) describes the scope of the MIT license for that work.

Thank you to the ravynOS community and the developers of the open-source projects below.

## Pectin Imager

The optional [image builder](tools/imager/README.md) adapts Raspberry Pi Imager controls and uses Project Malum filesystem modules by Cam396. See the [component credits, revisions and licenses](tools/imager/ACKNOWLEDGMENTS.md).

## Graphics and firmware

- **Mesa** provides the VideoCore VII compiler. The project adapts Mesa’s [V3D submission interface](graphics/v3d/mfv3d.h), [NIR options](graphics/v3d/nir_options.h), [command packing](graphics/v3d/mfv3d_cl.h), [render jobs](graphics/v3d/mfv3d_job.c) and [BC6H and BC7 tables](graphics/compiler/bc67.h). The [Mesa 26.3.2 notices](third_party/licenses/mesa.txt) cover these adaptations from V3D, V3DV, Gallium and Mesa’s texture formats and the [compiler patches](third_party/mesa/patches/). See also the [Mesa runtime notices](third_party/licenses/mesa-runtime.txt).
- **LLVM** provides the compiler infrastructure for [Metal shader translation](graphics/compiler/). The [LLVM and compiler-rt notices](third_party/licenses/llvm.txt) include the Unicode, OpenBSD, MD5 and xxHash notices for the statically linked LLVM Support library.
- **Trusted Firmware-A** provides the Raspberry Pi startup code used by the [timebase patch](third_party/tf-a/timebase.patch). The [suspend patch](third_party/tf-a/suspend.patch) adapts Raspberry Pi’s [BCM2712 suspend support](https://github.com/raspberrypi/arm-trusted-firmware/tree/3b8ca2728e9869e2a299104766c42cad3310ea01), by Dom Cobley and Tim Gover, to that release and to a 24 MHz counter. See the [TF-A 2.16.0 notices](third_party/licenses/tf-a.txt) and [runtime component notices](third_party/licenses/tf-a-runtime.txt).
- **RPi-Distro** packages the [Wi-Fi firmware](https://github.com/RPi-Distro/firmware-nonfree/blob/ebc0604ca8fdb9be70de35de546a665c4b150788/debian/copyright#L597-L599) and [Bluetooth firmware](https://github.com/RPi-Distro/bluez-firmware/blob/6851250bf9d51ff50e3c5b2cf2111e2419d4335b/debian/copyright#L6-L12). See the [Cypress terms](third_party/licenses/cypress.txt) and [Broadcom notice](third_party/licenses/broadcom.txt).

## Camera

The twelve settings in [`imx219_tune`](drivers/camera/cam_rp1_regs.hpp) are adapted from [Zephyr’s IMX219 driver](https://github.com/zephyrproject-rtos/zephyr/blob/b1f715b45efc9d36f757394d7128609842fdc76c/drivers/video/imx219.c#L118-L140), copyright 2022–2023 Circuit Valley and 2024–2025 tinyVision.ai Inc., under the [Apache License 2.0](third_party/licenses/zephyr.txt).

The settings in [`ov5647_tune`](drivers/camera/cam_rp1_regs.hpp) are adapted from [Espressif’s OV5647 driver](https://github.com/espressif/esp-video-components/blob/ba2aa522501439bd51e0c54c4457b374994b57e8/esp_cam_sensor/sensors/ov5647/private_include/ov5647_mipi_2lane_24Minput_1280x960_raw10_45fps.h), copyright 2025 Espressif Systems (Shanghai) CO LTD, under the [Apache License 2.0](third_party/licenses/espressif.txt). The rows and the frame length are changed for 1280 × 720 at 30 fps. The [Linux driver](https://github.com/raspberrypi/linux/blob/rpi-6.12.y/drivers/media/i2c/ov5647.c) was a reference for the exposure, gain, color order and the way to stop the sensor. Its [CSI-2 receiver driver](https://github.com/torvalds/linux/tree/v7.0/drivers/media/platform/raspberrypi/rp1-cfe) was one for the registers of the receiver, the end of a picture and the 16-bit pixels. These drivers are under the GPL, and no code was copied from them. The codes for the speed of the sensor’s data lanes come from [Microchip’s SAMA7D65 manual](https://onlinedocs.microchip.com/oxy/GUID-82119957-1E11-4B69-84AC-EF0EA08F5595-en-US-5/GUID-9BE62A1C-4C7D-42A2-86CA-654DCF0310BD.html).

The [color values](drivers/camera/cam_tuning.hpp) of both sensors are Raspberry Pi’s, from [libcamera](https://git.libcamera.org/libcamera/libcamera.git/tree/src/ipa/raspberrypi/data?h=v0.0.4), copyright 2019–2020 Raspberry Pi Ltd, under the [BSD 2-Clause License](third_party/licenses/libcamera.txt). The way to [find the white balance](drivers/camera/cam_picture.hpp) also follows libcamera. The registers of the [image processor](drivers/video/isp.cpp) come from Raspberry Pi’s [PiSP specification](https://datasheets.raspberrypi.com/camera/raspberry-pi-image-signal-processor-specification.pdf).

## USB-C port

The DWC2 drivers for the [device](drivers/usb/device/dwc2.hpp) and [host](drivers/usb/host/dwc2_host.hpp) mode are Pectin’s own. [TinyUSB’s driver](https://github.com/hathach/tinyusb/blob/69c6e5875ab69c84bbee600b11e03e315d6eeaa5/src/portable/synopsys/dwc2/dcd_dwc2.c), the [Linux driver](https://github.com/raspberrypi/linux/tree/62b7f1a1659cec9ec87828a82ec956b1d1c2f5fc/drivers/usb/dwc2) and Raspberry Pi’s [BCM2835 peripherals manual](https://pip.raspberrypi.com/documents/RP-008249-DS-bcm2835-peripherals.pdf#page=200) were references for the registers and the order of the steps. No code was copied.

## HEVC

- The decoder uses the [HM-16.22 reference tables](https://vcgit.hhi.fraunhofer.de/jct-vc/HM/-/blob/HM-16.22/source/Lib/TLibCommon/ContextTables.h). Those tables supply the [CABAC initialization values](media/hevc/lib/cabac.h), copyright 2010–2020 ITU/ISO/IEC, under the [HM BSD license](third_party/licenses/hm.txt). The [table generator](tools/hevc/contexts.py) checks the source header’s SHA-256 digest before generating the table.
- **WebKit** provides the two interface headers used to build the VideoToolbox provider. The headers are [external build inputs](docs/runtime.md#local-prerequisites) from a [pinned WebKit revision](media/hevc/spi/WEBKIT.rev), copyright 2020 Apple Inc. See [Apple’s two-clause notice](third_party/licenses/webkit.txt).

## microSD queueing

**Raspberry Pi’s Linux kernel** is the reference for two things. Its [card list](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/mmc/core/quirks.h) names the microSD cards that queue commands reliably and those with a broken cache, which [Pectin’s policy](drivers/storage/sdhci/card_queue.hpp) follows. Its [host driver](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/mmc/host/sdhci-brcmstb.c) shows how the BCM2712 connects its command queue. Pectin takes these facts and none of the code, which is under the GPL.

## Wake on LAN

The order of the steps that [prepare the network chip for sleep](drivers/ethernet/wake.hpp) and undo it comes from the [Cadence Ethernet driver](https://github.com/raspberrypi/linux/blob/db05c4420caaaac9346a91f9f7380fc96ed0a62d/drivers/net/ethernet/cadence/macb_main.c) in Linux, as do the register names. No code was copied.

## Board pictures

The picture of the Raspberry Pi 5 in [PectinTypes.bundle](platform/PectinTypes.bundle/) is rendered from Raspberry Pi’s [3D model](https://pip-assets.raspberrypi.com/categories/892-raspberry-pi-5/documents/RP-010082-CA-1-rpi-5%203D%20STEP%20-%20With%20Graphics%20large%20file.zip) (SHA-256 `1b38b554a317411bc60604f066ae004273e6c857778ecf997925ea0b56b44e0b`), copyright 2026 Raspberry Pi Ltd, under the [MIT license](third_party/licenses/raspberry-pi.txt), with a circle in place of the logo.

## Guided installer

The installer builds [Cam396’s APFS volume helper](https://github.com/Cam396/ProjectMalum/blob/2ef08c9931a2e3b185496e7c0b7191d1db89caf1/malum-xlate/apfs_grow.c) under the [MIT license](third_party/licenses/cam396.txt).

The installer uses [blacktop/ipsw](https://github.com/blacktop/ipsw) to open Apple’s encrypted images. [Raspberry Pi](https://github.com/raspberrypi/firmware) supplies the device trees and the BCM2712 D0 and USB-C overlays. RPi-Distro maintains the [wireless](https://github.com/RPi-Distro/firmware-nonfree) and [Bluetooth](https://github.com/RPi-Distro/bluez-firmware) firmware packages.

## Licensing

The [MIT license](LICENSE) covers original pectin code and documentation. Third-party components retain their own terms. The [license directory](third_party/licenses/) contains the notices included in the signed Metal bundle. See [runtime distribution](docs/runtime.md#runtime-distribution) for the scope of those notices and the separate restrictions on Apple software and firmware.
