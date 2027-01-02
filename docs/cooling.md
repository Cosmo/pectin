# Cooling and monitoring

On a Raspberry Pi 5 or CM5 IO Board with a supported fan, pectin follows the [Raspberry Pi firmware fan curve](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#raspberry-pi-5-fans) automatically. No fan utility is required. **A stopped fan can be normal when the board is cool.**

Firmware checks for a spinning fan during startup. pectin manages the connector only when the firmware enables it and the wiring is recognized. Independently powered fans and other carrier boards may use their own controls.

## Temperature and PWM

The stock curve has four steps. The fan slows down at a lower temperature than the one that raised its speed. For example, after the chip reaches 60 °C, the second step stays active until the temperature drops **below 55 °C**.

| Speed up at | Slow down below | PWM level (0–255) | Approximate duty |
| ---: | ---: | ---: | ---: |
| 50 °C | 45 °C | 75 | 29% |
| 60 °C | 55 °C | 125 | 49% |
| 67.5 °C | 62.5 °C | 175 | 69% |
| 75 °C | 70 °C | 250 | 98% |

The shared boot configuration leaves the firmware curve unchanged. For custom curves, the [firmware settings](https://github.com/raspberrypi/firmware/blob/master/boot/overlays/README) use millidegrees Celsius for `fan_tempN` and `fan_tempN_hyst` and levels from 0 to 255 for `fan_tempN_speed`. Steps are numbered 0–3. Keep temperatures and levels in ascending order.

Apps can tell from `ProcessInfo.thermalState`, as on a Mac, when heat slows the board: it is fair from about 80 °C and serious from 85 °C.

## Monitoring and manual control

Run this on the Pi to check fan and chip temperature readings.

```sh
ioreg -r -k Pi5FanRoute -l -w0 -d 1 | grep -E 'Pi5Fan|Pi5SoCTemperature'
```

| Reading | Meaning |
| --- | --- |
| `Pi5SoCTemperatureC` | Chip temperature in °C. Check `Pi5SoCTemperatureValid` before using it. |
| `Pi5FanMode` and `Pi5FanState` | Control mode and current operating state |
| `Pi5FanDutyPercent` | Commanded PWM duty. Actual RPM takes time to settle. |
| `Pi5FanTach` | Measured RPM when `Pi5FanTachValid` is true |
| `Pi5FanControlAvailable` | Whether the controller can accept a manual request |
| `Pi5FanLowestRPM` and `Pi5FanHighestRPM` | Range measured at startup |

Mac apps such as Stats show and set the fan speed. They offer control only between a lowest and a highest speed. Neither the connector nor the device tree names them, and fans differ. So pectin **measures both at every start**: a few seconds at full speed, then a few at the slowest step of the curve.

Privileged applications can set a speed in that range. Lower and higher requests get the nearest speed in it. Zero turns the fan off. Automatic mode in the app means the curve from `config.txt`. Stats returns to it when it quits. As on a Mac, a speed stays set until an app selects automatic mode or the Pi restarts, even if the app that set it crashes.

**An app can choose less cooling than the curve, but it can't overheat the board.** From 76 °C the fan turns whatever the app says, and it reaches full speed by 82 °C. There manual control ends and the curve takes over again. With a slow fan the board gets warmer under load, and it slows its clocks when it gets too hot.

### Which fans apps can see

| Cooling | Speed | In Mac apps |
| --- | --- | --- |
| Fan with a speed signal on the fan connector | Follows the curve | Speed and control |
| Fan without a speed signal on the fan connector | Follows the curve once [`dtparam=cooling_fan`](https://github.com/raspberrypi/firmware/blob/master/boot/overlays/README) turns the connector on | No fan |
| Fan on 5 V, USB or its own power | Not controlled by the Pi | No fan |
| Fan on a GPIO pin with `dtoverlay=gpio-fan` | Not supported | No fan |
| No fan | | No fan, as on a MacBook Air |

### Monitoring apps

The [SMC interface](../drivers/sensors/smc_keys.hpp) provides the fan keys of a Mac.

| Key | Format | Meaning |
| --- | --- | --- |
| `FNum` | `ui8` | Number of managed fans with a speed signal, zero or one. The other keys are present only with such a fan. |
| `F0Ac` | `flt` | Measured RPM |
| `F0Mn` and `F0Mx` | `flt` | Lowest and highest RPM. Present once measured. |
| `F0md` | `ui8` | 0 for automatic, 1 for manual. Read-only until manual control is available. |
| `F0Tg` | `flt` | Requested RPM, or zero without a request. Present once the range is measured. |

Key names are case-sensitive. RPM values use four-byte little-endian floats. Manual mode comes first, then the target.

## Energy modes

**System Settings > Energy** and `sudo pmset -a powermode` switch between the modes of macOS: 0 is Automatic, 1 Low Power and 2 High Power. macOS keeps the choice after a restart.

- **Low Power** limits the CPU to 1.8 GHz and the GPU to 600 MHz. Apps can see that it is on.
- **High Power** starts every step of the fan curve 10 °C sooner. The clocks stay the same. macOS offers it only if the Pi has a fan that Pectin controls.

The protection against overheating works the same in every mode.

Low Power needs one exception. macOS offers it only on certain Mac models, and each program that shows, stores or applies the setting checks the model itself. So the Energy settings, Control Center, `powerd` and `pmset` see a Mac mini (`Mac16,10`). The tradeoff is that these four could also show or do something else that is meant for that Mac. All other programs still see `VirtualMac2,1`, because a new model for the whole system resets the computer name and network preferences.

## Faults and validation

| Symptom | What to check |
| --- | --- |
| No fan listed | Check `Pi5FanRoute`. Zero managed fans can mean a disabled connector, an unrecognized cooling system or an external fan. |
| RPM unavailable | Check the tachometer reading and validity flag. A supported connector without RPM feedback can still follow the automatic curve. |
| Fan runs at full speed | Check chip temperature, `Pi5FanCurveValid` and `Pi5FanState`. Excessive temperature, an invalid curve or failed PWM setup can trigger full cooling on recognized wiring. |
| `feedback lost` | The fan previously reported motion, then had three missing or zero RPM samples while commanded on. Check the fan and its connection. |

A running fan holds its setting through one missed temperature reading. A second miss, or a missing reading while stopped, requests full cooling. The [controller](../drivers/sensors/fan_control.hpp) releases manual control in an emergency. See [hardware results](status.md#monitoring-and-cooling) for the manual boost and automatic return checks.

## Power readings

On the Pi 5, allow the initial 60-second startup period to pass, then check the available power rails.

```sh
ioreg -lw0 | grep '"Pi5PowerRails"'
```

By default, the Pi samples [firmware power rails](https://www.raspberrypi.com/documentation/computers/os.html#pmic_read_adc) every 30 seconds. Each rail can report `Microvolts` and `Microamps`. `Microwatts` appears when both are available from the same sample. Missing readings are omitted.

`EXT5V` reports input voltage, which apps show as "DC In", and `BATT` reports the RTC battery voltage. Some 5 V loads bypass the monitored rails. Summing the readings cannot give total board power or isolate CPU consumption.

When reading CPU frequency data from `voltage-states5-sram`, the first four bytes of each entry give frequency in Hz. The remaining four bytes are zero because firmware supplies no per-frequency SRAM voltage. Treat this as unavailable data.
