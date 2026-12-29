# Fan curve pane

An optional System Settings pane for setting a fan curve, with a separate one for night hours. pectin follows the [firmware curve](../../docs/cooling.md) without it. It needs a kernel with the `F0Cv` key.

Build on an Apple silicon Mac from the repository root, then copy `build/fan` to the Pi and install it there.

```sh
sh tools/cooling/build.sh
sudo build/fan/install.sh
```

On the Pi, `install.sh` needs administrator access and adds these files:

| File | Purpose |
| --- | --- |
| `/Library/PreferencePanes/PectinFan.prefPane` | The settings pane |
| `/usr/local/libexec/pectin-fan` | Applies the curve. `pectin-fan status` prints the active one. |
| `/Library/LaunchDaemons/io.github.cosmo.pectin.fan.plist` | Runs the tool at startup, on changes and hourly |
| `/Library/Application Support/PectinFan/config` | Curves and schedule, writable by administrators |

The kernel still reaches full speed by 82 °C whatever the curve says. To remove the pane and restore the firmware curve, run `sudo build/fan/install.sh uninstall`.
