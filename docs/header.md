# The Raspberry Pi 5 header on macOS

Use the 40-pin header for GPIO, UART, I²C and SPI. The [shared configuration](../config/config.txt) enables UART0, I²C1 and SPI0 on the standard Pi 5. For startup logs, see [UART debugging](uart.md).

**GPIO uses 3.3 V logic.** Power down before changing wiring. Match physical positions against the [Raspberry Pi pinout](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#gpio). Software uses GPIO numbers.

| Signal | GPIO numbers | Physical pins |
| --- | --- | --- |
| UART0 TX, RX | 14, 15 | 8, 10 |
| I²C1 SDA, SCL | 2, 3 | 3, 5 |
| SPI0 MOSI, MISO, clock | 10, 9, 11 | 19, 21, 23 |
| SPI0 CE0, CE1 | 8, 7 | 24, 26 |
| GPIO17 example | 17 | 11 |
| PWM | 12, 13, 18, 19 | 32, 33, 12, 35 |
| Clock output | 4, 5, 6, 18, 20, 21 | 7, 29, 31, 12, 38, 40 |
| I²C on other pins, SDA and SCL | 4 and 5, 6 and 7, 12 and 13, 22 and 23 | 7 and 29, 31 and 26, 32 and 33, 15 and 16 |
| Second SPI: MISO, MOSI, SCLK | 19, 20, 21 | 35, 38, 40 |

## Controller discovery

On the Pi, use IORegistry to check which controllers are available. System Information can show an empty SPI section even when the controller is active.

```sh
ioreg -r -c PectinRP1 -w0 -d 2 -l
```

| Controller | IOService class | What to check |
| --- | --- | --- |
| GPIO | `PectinRP1GPIO` | `GPIOPinMask`, `ReservedGPIO`, `ConflictGPIO` and `EdgeInterrupts` |
| UART | `PectinRP1Serial` | Enabled ports and their serial device paths |
| I²C1 | `PectinRP1I2C` | `ClockFrequency` in Hz |
| SPI0 | `PectinRP1SPI` | `ChipSelectMask`, with bit 0 for CE0 and bit 1 for CE1 |

If a controller is missing, check the following settings in the target board’s `config.txt`. A value of `off` disables the interface. Changes take effect at startup. Follow the [boot volume procedure](runtime.md#restarting-a-test-board) before restarting.

```ini
dtparam=uart0=on
dtparam=i2c_arm=on
dtparam=spi=on
```

A controller entry confirms availability of the bus. A `PectinRP1Peripheral` entry describes a device declared by the firmware. Neither establishes that a peripheral is connected or responding. Device-specific protocols still need a client or driver.

## UART0 for apps

Open `/dev/cu.uart0` in your serial app for outgoing connections. The corresponding terminal device is `/dev/tty.uart0`. Match the settings on both ends. We tested 115200 baud, 8 data bits, no parity and 1 stop bit.

If you [route debug output to GPIO14/15](uart.md#use-the-40-pin-header), the console reserves both pins. To use UART0 for apps again, comment out `enable_rp1_uart=1` and `dtparam=uart0_console=on`, enable `dtparam=uart0=on` in your board’s section and restart after unmounting BOOT.

## GPIO, I²C and SPI

Applications use [RP1IO.h](../drivers/gpio/RP1IO.h) and IOKit. Anyone can query controller inventory. Serial ports use ordinary macOS device permissions.

**Pins and buses work without `sudo` for a user who is logged in on the Pi’s desktop.** This includes that user’s SSH sessions. Everyone else needs root. The driver asks macOS with `kIOClientPrivilegeLocalUser` when an app opens the connection, so there is nothing to set up. Every program of a logged-in user can use the pins. We chose this over a managed `gpio` group, as on Raspberry Pi OS, and over running whole apps as root.

1. Match the desired controller with `IOServiceMatching` using `RP1_GPIO_SERVICE`, `RP1_I2C_SERVICE` or `RP1_SPI_SERVICE`.
2. Open connection type 0 with `IOServiceOpen`. Send a zero-initialized `RP1Request` with `version = RP1Version` using `IOConnectCallStructMethod`. Allow space for a full `RP1Reply`.
3. Call `RP1Inventory` before using the controller. Close the connection when finished. The [sample client](../tests/pi/header_io.c) shows complete calls.

### GPIO and interrupts

GPIO0 and GPIO1 are reserved for identification. Enabled interfaces reserve their pins. In a mask, bit *n* represents GPIO *n*.

Claim a pin with `RP1Claim` as an input with an optional pull or an output with its initial level. Claims are exclusive. Use `RP1Read` and `RP1Write` for pin access. `RP1Release` or closing the connection restores the previous configuration.

`RP1Inventory` lists the pins that are high right now in `high`, for programs that only show the header. It includes pins that others have claimed and does not change any pin. `readable` lists the pins whose input is on. The others always read as low. Most free pins have their input off.

For a claimed input, call `RP1Watch` with `level = 1` to enable edge interrupts. `RP1Edges` reads and clears the rising and falling counts. Set `timeoutMs` to zero for an immediate read or 1–1000 to wait. Repeated edges can merge before the hardware acknowledges them. Call `RP1Watch` with `level = 0` to stop. A claimed output works too, as long as it does not run PWM or a clock. A pin that you watch can’t start them either.

The reply also has the time of each edge, to measure how long a signal lasts, for example the echo of a distance sensor. `times` holds `count` entries in the unit of `mach_absolute_time`. The top bit, `RP1TimeRising`, is set for a rising edge. One reply has up to 32 times, the next call returns the rest. A pin keeps up to 128 times. If more edges come, only the counts go on until you have read all the times, so there is never a gap between two of them. Times can be left when `edges` is already zero, so read until `count` is zero. The time is taken when the interrupt arrives, a few microseconds after the edge.

### PWM

`RP1Pulse` switches a claimed output on and off in hardware, to dim an LED, move a servo or set the speed of a motor. Set `periodNs` to the length of one period and `highNs` to the time the pin is high in it. The shortest period is 1,000 ns. The clock runs at 50 MHz, so times are in steps of 20 ns. New values take effect at the end of a period, without a glitch.

| GPIO | PWM0 channel |
| --- | --- |
| 12 | 0 |
| 13 | 1 |
| 14 or 18 | 2 |
| 15 or 19 | 3 |

Each channel has its own period. Two pins on the same channel can’t run at once, the second one gets `kIOReturnExclusiveAccess`. GPIO14 and 15 belong to UART0 in the shared configuration.

`RP1Write` returns the pin to a plain output. `RP1Release` or closing the connection stops PWM and restores the pin. `RP1Inventory` lists the running pins in `pulsing`.

You don’t need `dtoverlay=pwm`. On Raspberry Pi OS, that overlay connects a pin to PWM at startup. Here a program does this when it needs it, and other programs can use the pin afterwards. The [hardware check](../tests/pi/header_pwm.c) runs PWM on a free pin and measures it there.

### Clock output

`RP1Clock` sends a steady clock out of a claimed output, for chips that need one from outside. Set `hz` to a rate from 1 kHz to 25 MHz. The reply has the exact rate in `hz`.

| GPIO | Clock |
| --- | --- |
| 4 or 20 | GPCLK0 |
| 5, 18 or 21 | GPCLK1 |
| 6 | GPCLK2 |

Two pins on the same clock can’t run at once, the second one gets `kIOReturnExclusiveAccess`. The rate comes from the 50 MHz crystal. If it divides 50 MHz evenly, all periods have the same length. Otherwise they differ by up to 20 ns and the average is right.

`RP1Write` returns the pin to a plain output. `RP1Release` or closing the connection stops the clock and restores the pin. `RP1Inventory` lists the running pins in `clocking`. The [hardware check](../tests/pi/header_clock.c) runs all six pins and measures them.

### Who uses a pin

The registry entry of each connection, `PectinRP1IOClient`, lists its claimed pins in `GPIOPinMask` and its program in `IOUserClientCreator`:

```sh
ioreg -rc PectinRP1IOClient
```

### I²C on other pins

`RP1I2CPins` turns two claimed inputs into an I²C bus and sends one transfer. Use it for a second device with the same address, or when GPIO2 and 3 are taken. Set `sda` to the GPIO of SDA, `target` to the address and `hz` to 100000 or 400000. SCL is always the next GPIO.

| SDA, SCL | Bus |
| --- | --- |
| 8, 9 | I2C0 |
| 10, 11 | I2C1, only while the bus on GPIO2 and 3 is off |
| 4, 5 or 12, 13 | I2C2 |
| 6, 7 or 14, 15 or 22, 23 | I2C3 |

Two pairs on the same bus can’t run at once, the second one gets `kIOReturnExclusiveAccess`. Pins of an enabled interface are reserved, by default GPIO7 to 11 for SPI0 and GPIO14 and 15 for UART0. You don’t need `dtoverlay=i2c2-pi5` or similar lines.

The driver turns on the pull-ups of the Raspberry Pi, which are weak. Most modules bring their own. For a bare chip or long wires, add resistors from SDA and SCL to 3.3 V, for example 4.7 kΩ.

`RP1Release` of either pin or closing the connection ends the bus. `RP1Inventory` lists the running pins in `wired`. The [hardware check](../tests/pi/header_i2c.c) looks for devices on three pairs.

### SPI on other pins

`RP1SPIPins` turns GPIO19 to 21 into a second SPI bus, SPI1, and sends one transfer. Claim GPIO19 (MISO) as an input, GPIO20 (MOSI) and 21 (SCLK) as outputs, and any other pin as an output for chip select. Claim the chip select of every device with `level = 1` before the first transfer, so that none of them listens to the others. Set `target` to the GPIO of chip select, `mode` to 0–3 and `hz` to 100000–50000000. You don’t need `dtoverlay=spi1-1cs` or similar lines.

Each device has its own chip select, and the transfers of one connection can switch between them. One connection has to claim all pins, so the devices on this bus belong to one program.

The driver holds chip select low during a transfer and high otherwise. While the bus runs, its pins refuse `RP1Write`, `RP1Pulse`, `RP1Clock` and new `RP1Watch` requests with `kIOReturnBadArgument`.

`RP1Release` of chip select ends the use of one device. Releasing GPIO19, 20 or 21, or closing the connection, ends the bus. `RP1Inventory` lists the running pins in `shifting`. The [hardware check](../tests/pi/header_spi.c) runs without a device, or with a wire that returns the data.

### Bus transfers

| Operation | Addressing and timing | Transfer limits |
| --- | --- | --- |
| `RP1I2CTransfer` | 7-bit addresses `0x08`–`0x77`, 100 or 400 kHz as configured by firmware | Up to 256 bytes each way. A combined write and read uses a repeated start. An address NACK returns `kIOReturnNoDevice`. |
| `RP1I2CPins` | As above, on two claimed pins. The request chooses 100 or 400 kHz. | As above |
| `RP1SPIPins` | Any pin as chip select, modes 0–3, 100 kHz–50 MHz | As `RP1SPITransfer` |
| `RP1SPITransfer` | CE0 or CE1, modes 0–3. Honor the declared device mode and clock limit. | Equal read and write counts of 1–256 bytes. Chip select stays active throughout the transfer. The reply reports the actual clock. |

See [hardware results](status.md#networking-and-peripherals) for the limits of the UART, I²C and SPI tests. The UART test used internal loopback. The I²C and SPI tests ran without external peripherals.
