# Displays

## CAM/DISP0

**Experimental on Raspberry Pi 5.** The target is the Elecrow DSI05379I. The [Elecrow manual, version 1.4](https://www.elecrow.com/download/product/DSI05379I/5inch-dsi-display_user_manual-v1.4.pdf) specifies a 15-pin connector, RGB888, 800 × 480 and a nominal 60 Hz. It gives no bridge identifier, DSI timing or touch register map. On one Pi 5 and Elecrow DSI05379I, build 26B131 reached Setup Assistant and accepted single taps. The first test showed flashes during the greeting, a clipped language sheet and a dark panel during boot. The changes below still need a repeat of that test.

1. With the Pi powered off, connect the **display** cable (22-pin Mini to 15-pin Standard) to **CAM/DISP0**. Leave both HDMI ports unplugged for this test. Leave the backlight jumper and header GPIOs alone.
2. Use a [matching runtime and Metal bundle](runtime.md). Check that `BOOT/overlays/vc4-kms-dsi-7inch.dtbo` is present. Under `[board-type=0x17]` in `BOOT/config.txt`, select the port and panel protocol as follows.

   ```ini
   display_auto_detect=0
   dtoverlay=vc4-kms-dsi-7inch,dsi0
   ```

   The overlay name describes the protocol. It cannot tell a five-inch panel from a seven-inch one. Explicit selection avoids loading the overlay twice. Do not configure a camera on the same port. No Linux graphics driver runs in Pectin.
3. Keep a working boot image and [capture UART output](uart.md). Expect the display to start when the kernel attaches the driver. Check for `DSI0 framebuffer 800x480`, then verify the login screen, desktop, red and blue channels, pointer, frame updates and display sleep and wake. A controller probe failure, unknown revision or timeout appears under `[pectin:dsi]`. Remove the two lines and restart to undo the selection.

### Reading the startup log

| UART output | What to check |
| --- | --- |
| No DSI messages | Check that the overlay is on the boot partition and selected for this board and port. A valid HDMI EDID at boot takes priority. |
| `CAM/DISP0 reserved` | Check for a camera overlay on the same connector, a different panel or a mismatched firmware tree. |
| `cannot read panel controller ID` or `unknown panel controller revision` | Check cable type and orientation with power off. Record the board revision and any reported ID. The driver has not sent a power sequence. |
| `panel power`, `PHY lock`, `bridge setup`, `first DMA interrupt` or `backlight` failed | Keep the full line including the three register values. The stage identifies the last operation attempted. |
| `DSI0 framebuffer 800x480` with no picture | Record whether the backlight works and whether the same cable and panel give a picture on Raspberry Pi OS. A framebuffer only confirms the host path. |
| `DMA fault` | Save the first line and frame number. Flag `0x2` indicates FIFO underflow, `0x20` a DMA error. Note whether flashes happen during animation or on a still page. |
| `cannot confirm RP1 PCIe priority map` | Check the board firmware and the PCIe2 entry in the firmware tree. |
| `not in the power plane` or `panel power-down not acknowledged` | Check `ioreg -p IOPower -n PectinPi5Display -r` on the next DSI boot. Record whether the panel stays lit after Shut Down with the Pi supply still connected. |
| `no touch response` | Check the touch node and I²C address on Raspberry Pi OS. Video can still work independently. |

### Touch

Check for `PectinDSITouch started` on UART and for `PectinDSITouch` in `ioreg -r -c PectinDSITouch`. Start with the glass clear. Tap the four corners and drag a window. During a drag, add a second finger, lift the first and verify that dragging stops. A new press requires lifting both fingers. The driver sends one absolute pointer with a primary button through IOHIDEventService. This gives apps ordinary click and drag events. Trackpad gestures and multiple simultaneous pointers are unsupported. The kernelcache must expose `IOHIDEvent::absolutePointerEvent`. If it is missing, the build reports that touch is disabled. Check the symbol and event delivery on 26B131 before relying on input.

The standard overlay inverts both axes. If both axes move backwards, change the existing line to `dtoverlay=vc4-kms-dsi-7inch,dsi0,invx,invy` to remove both inversions. Use just the affected axis for a single reversal. The driver applies `swapxy` after inversion. To isolate display problems, append `,disable_touch` and reboot.

The cable provides no separate interrupt for touch. A kernel thread waits for each DMA ready interrupt, reads the FT5x06 status and first two records at `0x38` in one I²C transaction and sleeps during transfers. The [decoder](../drivers/display/dsi_touch.hpp) ignores stale contacts at startup, follows the initial tracking ID and releases the button after three consecutive missed or invalid reports. A failed touch probe leaves video running.

### How it works

When HDMI provides an EDID at startup, Pectin retains the existing HDMI desktop. Otherwise a matching [firmware tree](../platform/bcm2712/dsi_tree.hpp) reserves CAM/DISP0 and permits an I²C6 probe at `0x45`. Only the documented controller revisions `0xde` and `0xc3` allow panel writes. The camera probe skips a reserved port even if the panel fails. Keep HDMI disconnected while using DSI. This driver handles one fixed panel and does not switch outputs or extend the desktop after startup.

In graphics mode the driver draws the same boot logo as Stage-1 in both cleared buffers before it starts DMA and turns on the backlight. Stage-1 can drive VideoCore directly. DSI stays dark until the kernel has attached RP1. The compressed logo travels in the Apple device tree so the driver can use it even without a VideoCore framebuffer. Text boot keeps its console.

At 800 × 480, Setup Assistant clips the navigation controls on the language sheet. Keep the initial 1280 × 768 desktop through setup. On the five-inch panel, try **System Settings → Displays → 1000 × 600** afterwards. This makes a control of a given size about 28% larger on each axis and reduces the number of desktop pixels by 39%. These ratios describe geometry, not measured frame rates. For more window space, try 1120 × 672 or 1200 × 720. Choose 800 × 480 for one-to-one pixels if the windows fit.

V3D scales the whole desktop in one pass. Each size preserves the panel's 5:3 aspect ratio and the absolute pointer covers the entire screen. The boot console, panel timing and touch range stay at 800 × 480. Separating the desktop from the output follows the same principle as [BetterDisplay on macOS](https://github.com/waydabber/BetterDisplay/discussions/5614) and [Gamescope](https://github.com/ValveSoftware/gamescope#options). Fractional scaling softens text with linear filtering. Panning a larger desktop would put controls out of reach of direct touch.

The [link](../drivers/display/dsi_link.hpp) uses the overlay's single-lane bridge profile. A 50 MHz reference multiplied by 72/5 gives 720 Mbit/s. The pixel clock is one third of the byte clock. At 978 × 511 total pixels, 30 MHz gives 60.029 Hz. The bridge and RP1 DMA use different back porch conventions. RP1 counts sync in its back porch. The bridge counts the two separately.

On 26B131 a recording of a Finder drag showed System Settings behind Finder for a frame. A Metal command buffer can finish while QuartzCore is still composing the desktop. DSI now shares the [display swap path](../drivers/display/display_bcm2712.cpp) with dual HDMI. WindowServer selects the IOSurface through IOMobileFramebuffer. RP1 receives a new address only after the corresponding V3D job has finished. A late or missing conversion keeps the last complete frame visible. This can drop an update under load.

The second word of the version 2 swap reply lets [PectinMetal](../graphics/metal/device.m) negotiate rendering into the physical raster. An older bundle requests one word and never enables DSI swaps. V3D filters in the final pass because RP1 cannot scale an HDMI-style surface. If a back buffer still holds the same surface, the [damage tracker](../graphics/compositor/stage_damage.inc) limits small updates to the changed area plus the bilinear sampling margin. A new mapping, new mode, color change or unknown write requires a full conversion.

RP1 reads the existing pair of 32-bit scanout buffers directly over PCIe. Its DMA ready interrupt advances the frame count and wakes waiting clients. A pending interrupt at submission cannot retire the old buffer. RP1 exposes one plane, so QuartzCore composites the pointer into the desktop. There is no HVS scaling, HDMI audio, HDR or invented EDID. Display sleep controls the panel backlight over I²C. The driver does not change the external PWM wiring.

### Power off and restart

On one Elecrow DSI05379I the panel stayed bright with vertical stripes after Shut Down until the Pi supply was disconnected. Closing a framebuffer client can restore the backlight. Display sleep must also leave the bridge ready for wake. Only the active DSI provider joins the IOKit power plane for [systemWillShutdown](https://github.com/apple-oss-distributions/xnu/blob/main/iokit/IOKit/IOService.h). On shutdown or restart it rejects further flips, touch reads and backlight changes, disables the panel over I²C while video is still present, then drains RP1 DMA before stopping the host and pixel clock. If DMA still reports busy after 100 ms the driver retains the clock and the submitted storage.

Check display sleep and wake first. Restart, confirm the boot logo and touch return, then select Shut Down and leave the Pi powered for 30 seconds. Check the glass and the backlight separately. A panel wired for fixed brightness may ignore PWM. Record the board revision and UART messages if either remains active. This test does not cover a forced power cut.

### Frame delivery

The RP1 display DMA asks for more memory bandwidth as its FIFO drains. On a matching panel Pectin programs the PCIe2 priority table from the firmware's `brcm,vdm-qos-map`. This policy is shared with other RP1 traffic such as USB. The external NVMe link on PCIe1 is separate. Without a valid table the driver leaves the controller policy alone. A missed flip deadline leaves both buffers owned by the display. Metal skips that presentation and retries on the next frame.

For a retest, look for the centered logo, watch two greeting animations and leave the language sheet still for ten seconds. Tap the arrow at its lower right. Check the pointer near all edges in both display modes, then test sleep and wake. Save UART output if the display flashes or stops updating.

### Hardware references

The implementation uses the [pinned firmware overlay](runtime.md#device-trees) and the following interface references.

- [Pi 5 wiring](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/arch/arm64/boot/dts/broadcom/bcm2712-rpi-5-b.dts), [RP1 regions](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/arch/arm64/boot/dts/broadcom/rp1.dtsi) and [clock selectors](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/clk/clk-rp1.c)
- [BCM2712 PCIe priority registers and AXI timing controls](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/pci/controller/pcie-brcmstb.c)
- [DSI host and D-PHY](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/gpu/drm/rp1/rp1-dsi/rp1_dsi_dsi.c), [DMA register fields](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/gpu/drm/rp1/rp1-dsi/rp1_dsi_dma.c) and [panel timing](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/gpu/drm/panel/panel-simple.c)
- [Controller revisions](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/gpu/drm/panel/panel-raspberrypi-touchscreen.c), [power and reset](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/regulator/rpi-panel-attiny-regulator.c) and [TC358762 bridge](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/gpu/drm/bridge/tc358762.c)
- [Touch wiring and orientation](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/arch/arm/boot/dts/overlays/edt-ft5406.dtsi), [FT5x06 reports](https://github.com/raspberrypi/linux/blob/ba32401d1a428be5a16e4900d03ec8334f8e5a42/drivers/input/touchscreen/edt-ft5x06.c) and [Apple absolute pointer events](https://github.com/apple-oss-distributions/IOHIDFamily/blob/777ccd9698845aadf711e32d843c8c9b777431d9/IOHIDFamily/IOHIDEvent.h)

Run `sh tests/drivers/run_dsi_tests.sh` on the build Mac with the Pi 5 firmware inputs and the device tree compiler tools installed. The host tests check firmware selection, command packets, timeouts, DMA layout and touch reports. They cannot verify the physical link or WindowServer.

## Underscan

Some TVs cut off the edges of an HDMI picture. If macOS expects this from your TV, **System Settings → Displays** shows an **Underscan** slider that shrinks the desktop until the menu bar and the Dock are visible. macOS remembers the setting for each display. The HDMI signal stays the same and the display hardware does the scaling.

pectin uses the same rule as macOS to decide when the slider appears, based on what the display reports in its EDID.

| Display | Slider |
| --- | --- |
| Reports an HDMI (CTA-861) extension without further details | Shown |
| The same, but says that it does not crop computer formats | Shown for TV formats such as 1080p and 4K only |
| States for each kind of format whether it crops the picture | Shown where it always crops |
| Reports no such extension, or no EDID | Hidden |

The slider can also appear for computer monitors that crop nothing. Macs do the same. It starts at full size, so nothing changes until you move it.

The desktop can be scaled down to half its size. Modes that already need more than that at the chosen setting stay at full size.

### Design

`IOAVFamily` on a Mac reads this information from the EDID. pectin creates the timings itself, so [overscan.hpp](../drivers/display/overscan.hpp) applies the same rule. Project Malum marks every timing as overscanned instead. That also covers TVs that crop without saying so, but it makes a claim for displays that state the opposite. pectin has no setting to force the slider.

Cam396's [underscan support in Project Malum](https://github.com/Cam396/ProjectMalum/blob/1c006ec/docs/OVERSCAN.md) showed which timing field controls the slider and that the swap request carries the smaller rectangle. The implementation here is independent.

## Night Shift, Color Filters, contrast and Invert Colors

macOS gives each display a color matrix for Night Shift and another one for the Color Filters in the Accessibility settings: grayscale, the filters for color blindness and the color tint. Pectin applies them as macOS defines them: to red, green and blue together and in linear light. The pointer gets the same colors. Screenshots do not, as on a Mac.

The display contrast and the classic Invert Colors, also in the Accessibility settings, change the same copy of the picture. Smart Invert is drawn by macOS itself.

### Design

WindowServer sends the matrix for Night Shift through `IOMobileFramebufferSetMatrix` and the one for the filter through `IOMobileFramebufferSwapSetColorMatrix`. A Mac's display hardware applies them. The Pi's display controller has a matrix as well, but nothing before it that turns the sRGB signal into linear light, so mixed colors would come out wrong. Scaling the three channels alone would be simpler and just as wrong. The matrices are therefore part of the conversion that the GPU does for the display:

- **Desktop.** The picture that macOS drew stays as it is. Only its copy for the display is decoded, multiplied, clipped to the display's range and encoded again, in sRGB or in HDR10. On an HDR10 display the matrix applies to BT.2020 light. Without a tint, every picture takes the same fast way as before.
- **Both at once.** The driver multiplies the two matrices, so both cost as much as one. The filter comes first and Night Shift second, the order in which QuartzCore combines them for the pointer of a Mac.
- **Contrast and inversion.** WindowServer sends the contrast, from 0 to 1, through `IOMobileFramebufferSetContrast` and the inversion as a color remap mode. Both work on the sRGB signal of each channel. The contrast cuts off half of its value at either end and stretches the rest, like the table that macOS makes for it. One multiplication and addition covers both, before the matrix. On an SDR display without a matrix, nothing else is needed. HDR highlights are cut off at the white of the desktop while one of them is on.
- **Pointer.** The driver converts its bitmap whenever the colors change.
- **Fades.** macOS changes the matrix in many small steps and redraws nothing, so a still desktop would keep its old color. A thread of `PectinMetal` in WindowServer sleeps in the kernel until the picture on a display has another matrix than it should have. It then converts that picture again, and the driver shows it without a swap. It waits 10 ms first, because macOS often draws by itself. Pictures that macOS draws or has prepared go first. A slow GPU skips steps, but the last one always arrives. The thread has its own connection to the driver, because macOS locks a connection during a call: on the one that draws, the long sleep would block the next buffer and freeze the screen. The driver refuses to sleep there.

[tint.hpp](../drivers/display/tint.hpp) holds the rules for this. A matrix with an entry beyond ±16 is refused, and one of only zeros changes nothing. The filter's request can also hold values to add to the colors. macOS 27.2 always sends zeros there, and the driver refuses others.

All of these colors end with the connection that sent them. A new WindowServer assumes a display without any and sends nothing until one changes, so an old filter could otherwise stay on after WindowServer restarts.

The filter arrives while macOS hands over a picture that is already converted. When a filter is switched, one picture can therefore still have the old colors. Which primaries a Mac uses for filters in HDR10 is not known. Pectin uses BT.2020, as for Night Shift.

The HDMI output of the Pi also has a matrix with offsets, which could do the contrast and the inversion without the GPU. It was not used for two reasons. It multiplies by less than 4, which is not enough for contrasts above 0.75. In HDR10 it only sees the PQ signal, where black would become 10,000 nits. The GPU handles all cases in one way.

The order in which a Mac applies contrast, inversion and the matrices is not known. Pectin starts with contrast and inversion, so Night Shift stays warm on an inverted desktop and the conversion to linear light happens only once.

macOS also makes a gamma table for the contrast and passes it to drivers that return one from `IOMobileFramebufferGetGammaTable`. It holds the same contrast again, so the driver does not offer a table. Color curves from calibrated profiles and from apps (`CGSetDisplayTransferByTable`) do not arrive that way and still have no effect: QuartzCore only sends them to a display with ICC support, which Pectin does not claim because of the [framebuffer format](runtime.md#desktop-compositing).

The tint costs GPU time for each picture, because tiles can no longer be copied without a shader. Two mirrored displays share one conversion if their matrices are equal. If they differ, the second one gets its colors a moment later.
