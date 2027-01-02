# Deep sleep

A sleeping Pi [keeps most of its power](runtime.md#sleep), so that a key press can wake it. In deep sleep little more than the memory stays on, and only the power button and [scheduled wakes](runtime.md#scheduled-wakes) wake the Pi. It works with an NVMe SSD. Starting from a microSD card is in testing. It is off until you turn it on.

## Turn it on

Every sleep starts as a normal one. The standby setting of macOS turns it into a deep one after a delay, here after an hour:

```sh
sudo pmset -a standby 1 standbydelay 3600
```

The delay is in seconds. With a delay of 0, every sleep is deep from the start. `sudo pmset -a standby 0` turns deep sleep off again.

Scheduled wakes with the screen off don't start the delay again. When it is over, macOS wakes with the screen off for about 15 seconds, then goes into deep sleep. If someone uses the Pi in that time, it stays awake.

## Requirements and limits

- The bootloader has to be from 2 December 2026 or later, [installed once with the full recovery image](memory.md). It then reports `/chosen/bootloader/suspend-to-ram = 1`.
- **It needs the default [memory setting](memory.md) of the bootloader.** With `SDRAM_BANKLOW=3`, the bootloader of the Pi 500+ reported a memory error on waking and the Pi restarted, so everything that was open was lost. Pectin only offers deep sleep with the default value.
- [Pectin's TF-A](../third_party/tf-a/) has to be the one built from this tree.
- The keyboard, the mouse and the network don't end a deep sleep.
- Not available if macOS runs from a USB drive, if the USB-C port takes USB devices, or if the SSD sits behind a PCIe switch. The Pi then stays in normal sleep. The log names the reason at startup: `[pectin:sleep] no deep sleep`.
- Bluetooth and a running camera stop too. Bluetooth and Wi-Fi need a few seconds after waking.
- A picture that still comes from the firmware (`pi5_kms=0`) stays dark after a deep sleep.
- The serial console on GPIO14 and GPIO15 stays silent after a deep sleep. Use the [debug connector](uart.md).

## How it works

macOS on Apple silicon never asks for a deeper sleep itself, so Pectin does. At startup the [EL2 support code](../kernel/shim/el2.c) checks that the bootloader reports suspend to RAM and that TF-A offers `SYSTEM_SUSPEND`. In a normal sleep it counts the standby delay and wakes macOS when it is over. The sleep that follows goes to TF-A instead. macOS only gives the delay to the kernel if the feature `DeepSleep` is published, so Pectin does that where deep sleep is possible. Without a delay the sleep stays a normal one.

[`sleep.cpp`](../platform/bcm2712/sleep.cpp) publishes one service, which also lowers the clocks and turns Wi-Fi off in a normal sleep. For a deep one the kernel calls it four times, through the `IOPlatform…Action` properties that Apple's platform drivers use as well.

| Call | State of the machine | Work |
| --- | --- | --- |
| Sleep | Threads run. Apple's drivers have stopped, USB included. | Each driver finishes its request, takes its lock and stops its hardware. The mailbox is last. |
| Quiesce | One CPU, interrupts off | Stop the watchdog. Save pins, GPIO, interrupt masks, MSI routes and PCIe2. Turn PCIe2 off. |
| Active | One CPU, interrupts off | Calibrate PCIe, bring PCIe2 back with its settings, and write the rest back. Start the watchdog. |
| Wake | Threads run. Apple's drivers are still stopped. | Set each block up again and release its lock. The mailbox is first. |

Requests that arrive in between wait instead of failing. Active always does its full work, so a sleep that the firmware refuses takes the same path as a real one.

For a [scheduled wake](runtime.md#scheduled-wakes), the [clock driver](../drivers/rtc/pmic_clock.hpp) sets the alarm of the DA9091, the only wake source of suspend to RAM besides the power button. The alarm takes the register that otherwise holds the start of the monotonic clock, so the driver keeps the start in memory, and on the startup drive in case the power fails. After waking it puts the start back. The bootloader clears the mark of the alarm, so the driver compares the time to tell a scheduled wake from the button.

After a wake with the screen off, macOS sets the USB devices up again, and some report something then. Such a report doesn't end the next sleep. Only one that arrives while macOS falls asleep does.

RP1 keeps its own clocks and pins, as in Raspberry Pi OS. Its PCIe link, MSI table and Ethernet and USB controllers are set up again.

The NVMe drive gets a normal shutdown notification, and then Pectin turns its slot off through GPIO 28 of RP1, which keeps its pins during the sleep. The power comes back once the PCIe bridge is ready and still holds the drive in reset. This is the order of Raspberry Pi's Linux kernel. A drive that kept its power didn't answer after waking. An SD card that queues commands finishes them and saves its write cache first. It is accepted again only if its ID and size are unchanged. A display shows its picture as soon as its monitor answers. The scaler of the display controller is turned on first, because a write to its list memory while it is off never ends and stops the whole Pi. The HEVC decoder starts again with its open sessions.

The hardware watchdog would restart a sleeping Pi after 15 seconds. It stops once only one CPU is left, and starts again first thing after waking. A hang while the drivers stop or start therefore still restarts the Pi.

Wi-Fi and Bluetooth lose their firmware. After waking they load the firmware from its boot reservation again, while the rest of the system already runs. Wi-Fi uses [the restart after a firmware crash](../drivers/wifi/wifi_native_boot.cpp), so it reports the lost connection and macOS joins again. The Bluetooth port reports a hardware error, which makes `bluetoothd` restart and set the chip up as after a start of the system. A camera that was capturing starts again in the same mode.

The button press that wakes the Pi is not visible to macOS, so the power button driver reports one. Otherwise the display would stay off.

## TF-A

[`suspend.patch`](../third_party/tf-a/suspend.patch) adds Raspberry Pi's suspend support to TF-A 2.16. It keeps Pectin's 24 MHz system counter after waking.

## Test on another board

Read the log on the [debug connector](uart.md). Start from NVMe or SD, with no unsaved work.

1. Start this build. The log should show `deep sleep: bootloader=1 firmware=1` and no line with `no deep sleep`.
2. Run `sudo pmset -a standby 1 standbydelay 0`, then `pmset sleepnow`.
3. The log should end before the display and LED turn off. Wait ten seconds and press the power button once.
4. The log should show `[pectin:sleep] awake, RP1 is back`. Note every line after it that reports a failure.
5. Check the clock, the display, USB devices, Ethernet, Wi-Fi, Bluetooth, disk reads and writes, HDMI audio, a Metal app and an HEVC video.
6. Set `standbydelay` to 60 and sleep again. A key press within the minute should wake the Pi. Without one, it should go into deep sleep about 15 seconds after that, and the screen should stay dark.
7. Sleep for an hour and compare the time with another clock, because the firmware adjusts the counter for the time asleep.
8. Run `sudo pmset schedule wake` with a time in two minutes and sleep again with `standbydelay` at 0. The Pi should wake by itself and turn the screen on.

If the Pi does not come back, the last line in the log says how far it got. Hold the power button to turn it off.
