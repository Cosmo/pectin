# Memory and the bootloader

**Leave `SDRAM_BANKLOW` at its default.** If you have set it to 3 for macOS, remove the line. [Deep sleep](sleep.md#requirements-and-limits) needs the default anyway.

The bootloader arranges the memory of the Pi 5 for kernels that take pages from all eight parts of it in turn, as Raspberry Pi’s Linux does. Pectin [makes macOS do the same](../kernel/patch.py), so the default is now at least as fast as the value 3, which Raspberry Pi [suggests for other kernels](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#SDRAM_BANKLOW).

| Pi 500+, 16 GB | Default | `SDRAM_BANKLOW=3` |
| --- | ---: | ---: |
| Fill a fresh page, one / two / four threads | 2.8 / 6.4 / 13.4 µs | 4.35 / 9.7 / 18.0 µs |
| Geekbench 7, single-core / multi-core | 769 / 1941 | 760 / 1927 |

## Change the setting with Raspberry Pi OS

Start from a drive with Raspberry Pi OS, remove the line, save and restart:

```sh
sudo rpi-eeprom-config --edit
```

## Install the bootloader with a Mac and a microSD card

The Pi’s built-in recovery installs the bootloader from the card. This replaces **all** bootloader settings, so note any you have changed, such as the boot order.

1. In Disk Utility, choose **View → Show All Devices**, select the card itself and erase it with the scheme **Master Boot Record** and the format **MS-DOS (FAT)**. This deletes everything on it.
2. Create the files:

   ```sh
   mkdir pi-memory && cd pi-memory
   source=https://raw.githubusercontent.com/raspberrypi/rpi-eeprom/47a606a66c49b27ab0b2e0eeb94b83af7c2dfb0b
   curl -fLO "$source/firmware-2712/default/pieeprom-2026-12-02.bin"
   curl -fLO "$source/firmware-2712/default/recovery.bin"
   curl -fLO "$source/rpi-eeprom-config"
   python3 rpi-eeprom-config pieeprom-2026-12-02.bin > settings.txt
   ```

3. Add your own settings to `settings.txt`, if you have any, but not `SDRAM_BANKLOW`. Then build the update:

   ```sh
   python3 rpi-eeprom-config --config settings.txt --out pieeprom.bin pieeprom-2026-12-02.bin
   shasum -a 256 pieeprom.bin | cut -d ' ' -f 1 > pieeprom.sig
   echo "ts: $(date +%s)" >> pieeprom.sig
   ```

4. Copy `recovery.bin`, `pieeprom.bin` and `pieeprom.sig` to the card, not into a folder. Eject it.
5. Shut down the Pi, unplug its power, insert the card and plug the power back in. **Don’t unplug it until the whole screen is green.**
6. Unplug the power, **remove the card** and start the Pi. With the card still inserted, it installs the update again.

This installs the bootloader of 2 December 2026. If your Pi already has a newer one, use the matching file from [Raspberry Pi’s releases](https://github.com/raspberrypi/rpi-eeprom/tree/master/firmware-2712/default) instead. If the Pi no longer starts, install the bootloader from the card again. Compute Modules with eMMC can’t start from a microSD card and need [rpiboot](https://github.com/raspberrypi/usbboot).
