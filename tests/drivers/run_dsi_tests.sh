#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
firmware=${2:-inputs/firmware/bcm2712-rpi-5-b.dtb}
xcrun clang++ -std=c++20 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
    -fno-sanitize-recover=all -Idrivers/display tests/drivers/dsi_link_test.cpp -o "$work/link"
"$work/link"
echo "PASS DSI boot logo, desktop, host, bridge packets, DMA timing, address latch and panel shutdown"
xcrun clang++ -std=c++20 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
    -fno-sanitize-recover=all -Idrivers/display tests/drivers/dsi_touch_test.cpp -o "$work/touch"
"$work/touch"
echo "PASS DSI touch coordinates, contact tracking and release"
xcrun clang++ -std=c++20 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
    -fno-sanitize-recover=all -Idrivers/wifi -Iplatform/bcm2712 \
    tests/drivers/dsi_tree_test.cpp -o "$work/tree"

# Model the firmware's local fragment merges and dsi0 parameter.
# fdtoverlay alone cannot apply this overlay's Raspberry Pi overrides.
dtc -q -I dtb -O dts -o "$work/base.dts" "$firmware"
cat >> "$work/base.dts" <<'EOF'
/ {
    panel_disp@0 {
        compatible = "raspberrypi,7inch-dsi", "simple-panel";
        backlight = <&power>;
        power-supply = <&power>;
    };
};
&{/axi/pcie@1000120000/rp1/dsi@110000} {
    status = "okay";
    bridge@0 { compatible = "toshiba,tc358762"; reg = <0>; };
};
&{/axi/pcie@1000120000/rp1/i2c@88000} {
    status = "okay";
    power: reg_display@45 {
        compatible = "raspberrypi,7inch-touchscreen-panel-regulator";
        reg = <0x45>;
    };
    ts@38 {
        compatible = "edt,edt-ft5506";
        reg = <0x38>;
        vcc-supply = <&power>;
        touchscreen-inverted-x;
        touchscreen-inverted-y;
        touchscreen-size-x = <800>;
        touchscreen-size-y = <480>;
    };
};
EOF
dtc -q -I dts -O dtb -o "$work/panel" "$work/base.dts"
touch=/axi/pcie@1000120000/rp1/i2c@88000/ts@38
cp "$work/panel" "$work/upright"
fdtput -d "$work/upright" "$touch" touchscreen-inverted-x touchscreen-inverted-y
cp "$work/panel" "$work/disabled"
fdtput -t s "$work/disabled" "$touch" status disabled
cp "$work/panel" "$work/conflict"
fdtput -t s "$work/conflict" /axi/pcie@1000120000/rp1/csi@110000 status okay
root=/axi/pcie@1000120000
cp "$work/panel" "$work/missing"
fdtput -d "$work/missing" "$root" brcm,vdm-qos-map
cp "$work/panel" "$work/invalid"
fdtput -t bu "$work/invalid" "$root" brcm,vdm-qos-map 8 8 8 9 10 10 11 16
"$work/tree" "$firmware" "$work/panel" "$work/upright" "$work/disabled" "$work/conflict" \
    "$work/missing" "$work/invalid"
echo "PASS CAM/DISP0 wiring, PCIe priorities, touch orientation and camera exclusion"
