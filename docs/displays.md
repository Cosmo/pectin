# Displays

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

## Monitor controls

Apps such as BetterDisplay can change the brightness, contrast, volume and input of a monitor over HDMI. The monitor has to support DDC/CI, and some have it turned off in their own menu.

## Displays on CAM/DISP

**Not tested with a display yet.** The CAM/DISP connectors of a Pi can drive a DSI panel. Describe it in `BOOT/config.txt` with Raspberry Pi's [`vc4-kms-dsi-generic` overlay](https://github.com/raspberrypi/firmware/blob/65b6a5a78b5b8e9e9f1832ade0bb8749bca72c98/boot/overlays/README), using the numbers from the panel's data sheet. For example, for a panel with two lanes on CAM/DISP 0:

```ini
display_auto_detect=0
dtoverlay=vc4-kms-dsi-generic,dsi0,two-lane
dtparam=clock-frequency=30000000,hactive=800,hfp=40,hsync=4,hbp=40
dtparam=vactive=480,vfp=10,vsync=4,vbp=10,width-mm=108,height-mm=65
```

Without `dsi0`, the panel is on CAM/DISP 1. That connector then can't be used for a camera.

- The panel has to show a picture as soon as it gets one. Pectin does not send it commands and does not switch its power or backlight. Displays with a controller of their own, such as Raspberry Pi's Touch Displays, need a driver that Pectin doesn't have. Neither is there one for touch.
- Pectin uses the panel if no HDMI monitor is connected at startup. It is then the only display until the next start.
- A small panel starts with a desktop that is 768 points high, because the windows of macOS need that much space. **System Settings → Displays** offers smaller ones down to the panel's own size. The GPU scales them, because the output for panels can't.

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
