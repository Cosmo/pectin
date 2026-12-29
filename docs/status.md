# Hardware results and limitations

What has been tried on real boards with **macOS 27.2.1 (26B131)**, and what is still untested.

## Tested configurations

| Board | Startup disk | Works |
| --- | --- | --- |
| Raspberry Pi 5, 8 GB | USB SSD, microSD card | Accelerated desktop on both HDMI outputs, USB, Ethernet, SSH and the [40-pin header](header.md) |
| Compute Module 5, 4 GB, CM5 IO Board | NVMe SSD | Accelerated 1080p desktop, Ethernet, SSH, automatic cooling and [NVMe health](#nvme) |
| Raspberry Pi 500+, 16 GB | Internal NVMe SSD, USB SSD | Accelerated desktop, built-in keyboard, Ethernet and SSH |

Boards with 2 GB of memory are untested. The model identifier `VirtualMac2,1` is expected on every board.

## Displays and desktop

On the Pi 5, two monitors ran at the same time, one at 2560 × 1440 and 144 Hz (1280 × 720 HiDPI), the other at 1920 × 1080 and 120 Hz. Monitors can be connected and removed while macOS runs. Without one, the desktop is a virtual 1920 × 1080 display.

- Moving large windows can stutter, even at a high refresh rate.
- The desktop can be busy for several minutes after startup.
- An app can pause when it first opens, while Metal compiles its shaders.

## Graphics and media

| Feature | Hardware result | Limit |
| --- | --- | --- |
| Metal | The Pi 5 and CM5 rendered all nine test scenes correctly, and compute results matched the CPU. | Supported features vary by app. The driver reports a subset of Metal capabilities. |
| Safari | JavaScript and Canvas work. | Browser speed was not measured. |
| HEVC | 4K 10-bit video plays at normal speed on the Pi 5, [decoded](../drivers/video/hevc_engine.cpp) and [rearranged](../drivers/video/isp.cpp) in hardware. | 4K at 60 pictures per second needs full screen. It skips pictures it has no time for. |
| HDMI audio | Stereo output at 48 kHz has worked on the Pi 5, and on both ports of the Pi 500+, also after moving the monitor to the other port. | 5.1, 7.1 and two monitors at once are untested. |

### Music

Music plays local files over HDMI. Protected songs don’t play, because [FairPlay](keystore.md#security-model-and-tradeoffs) is unavailable. Click **OK** when “An unknown error occurred (-42408)” appears at launch.

If Music hangs on an older installation, turn off `fairplayd` once and restart. The installer does this on new drives.

```sh
sudo launchctl disable system/com.apple.fairplayd
```

### High CPU usage at the login window

While no one is signed in, `audiomxd` and `configd` keep more than one core busy ([issue #21](https://github.com/Cosmo/pectin/issues/21)). Sign in, then lock the screen with **Apple menu → Lock Screen** (Control-Command-Q) instead of logging out.

## Networking and peripherals

- **Ethernet.** Gigabit on all three boards.
- **USB.** On the Pi 5, a keyboard, a mouse and a second drive work next to a USB startup disk.
- **Sleep.** On the Pi 500+, sleep works, and the built-in keyboard, a USB mouse and the power button wake it. It also works on a Pi 5 with a USB startup disk, woken through a wireless USB receiver. The power button of the Pi 5, sleep on the other boards and connecting or unplugging USB devices during sleep are untested. A sleeping Pi can't be reached over the network. To keep it awake, turn on **System Settings → Energy → Prevent automatic sleeping when the display is off**.
- **Sleep and USB traffic.** A streaming camera or a USB network adapter probably wakes the Pi at once, and so does letting go of a key held while it falls asleep.
- **microSD.** [Command queueing](runtime.md#microsd-command-queueing) works with a 128 GB SanDisk Extreme A2 card and `dtparam=sd_cqe=2`. Removing a queueing card, a power cut and starting macOS from one are untested.
- **USB-C.** The [network connection](usb-c.md) from a Pi 500+ to a Mac works. Windows and Linux are untested.
- **40-pin header.** GPIO input, output and interrupts work on GPIO17. PWM works on GPIO12, 13, 18 and 19, measured on the pins at periods from 1 µs to 20 ms. Clock output works on GPIO4, 5, 6, 18, 20 and 21, measured on the pins at 1 kHz. Faster rates only show that the pin switches evenly, without a scope. The time of a change is right to within the call that switches the pin, measured with a program that switches GPIO26 itself. I²C on GPIO4/5, 12/13 and 22/23 asks every address at the right speed, without a device connected. A second SPI on GPIO19 to 21 has the right clock level in all four modes and holds chip select for the right time from 100 kHz to 50 MHz, without a device connected. UART0 passed a loopback test, and I²C1 and SPI0 ran without a device connected. External serial, I²C and SPI devices are untested.
- **Geekbench.** The Geekbench Browser drops results from prototype hardware, so Pectin reports a production device. The boot argument `pectin_devfused=1` keeps the original production status.

## NVMe

The controller must accept 4 KiB memory pages. System Information shows the S.M.A.R.T. status, and Stats shows temperature and health. Drives in a USB enclosure may not report either.

The internal 256 GB SSD of the Pi 500+ reads files at 736 MB/s and writes them at 511 MB/s. How Pectin [recovers from an SSD that hangs](runtime.md#nvme) was tested with a simulated drive only.

SSDs without their own DRAM can borrow up to 128 MiB of the Pi’s memory. The boot argument `pectin_nvme_hmb_mb=<MiB>` changes this limit, and `0` turns it off.

## Monitoring and cooling

The fan follows the [firmware fan curve](cooling.md) and reports its speed on the Pi 5 and CM5. On the Pi 5, setting the speed by hand and returning to automatic control also worked.

- Several temperature labels can refer to the same chip sensor.
- [Power readings](cooling.md#power-readings) don’t show what the whole board or the CPU uses.
- GPU renderer and tiler percentages overlap, so don’t add them up.

## Results from earlier builds

A superscript ¹ in the [README](../README.md) refers to the results below.

| Configuration | Demonstrated behavior |
| --- | --- |
| Pi 5, single monitor | 3840 × 2160 at 60 Hz with HiDPI and 2560 × 1080 at up to 120 Hz |
| Pi 5, built-in wireless | Scanning and joining WPA2-Personal and WPA3-Personal networks through macOS, obtaining an IP address and exchanging data |
| Pi 5, Bluetooth | Pairing and using a Bluetooth mouse |
| Pi 5, CSI-2 camera | QuickTime captured color video from an IMX219 on CAM0 |
| CM5, storage | USB startup and APFS TRIM on NVMe |

[Build the runtime](runtime.md)
