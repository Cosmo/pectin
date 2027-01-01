#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
firmware=${2:-inputs/firmware/bcm2712-rpi-5-b.dtb}
flags="-std=c++20 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"
xcrun clang++ $flags -Idrivers/display -Iplatform/bcm2712 tests/drivers/dsi_link_test.cpp -o "$work/link"
"$work/link"
echo "PASS DSI clocks, host, PHY and DMA registers and desktop sizes"
xcrun clang++ $flags -Idrivers/wifi -Iplatform/bcm2712 tests/drivers/dsi_tree_test.cpp -o "$work/tree"

# What vc4-kms-dsi-generic adds to the port. fdtoverlay cannot apply the parameters of Raspberry Pi's overlays.
root=/axi/pcie@1000120000
panel() {   # file port
    dtc -q -I dtb -O dts -o "$work/base.dts" "$firmware"
    cat >> "$work/base.dts" <<END
&{$root/rp1/dsi@$2} {
    status = "okay";
    #address-cells = <1>;
    #size-cells = <0>;
    panel-dsi-generic@0 {
        compatible = "Generic,panel-dsi", "panel-dsi";
        reg = <0>;
        power-supply = <0>;
        backlight = <0>;
        dsi-color-format = "RGB888";
        mode = "MODE_VIDEO";
        width-mm = <0>;
        height-mm = <0>;
        port { endpoint { data-lanes = <1>; }; };
        panel-timing {
            clock-frequency = <30000000>;
            hactive = <840>; hback-porch = <44>; hfront-porch = <46>; hsync-len = <2>;
            vactive = <480>; vback-porch = <18>; vfront-porch = <16>; vsync-len = <2>;
        };
    };
};
END
    dtc -q -I dts -O dtb -o "$1" "$work/base.dts"
}
panel "$work/first" 110000
panel "$work/second" 128000
timing=932x516@30000000
qos=bbaa9888
set -- "$firmware:00-" "$work/first:10/0/1/24/00000/$timing/0x0/$qos" "$work/second:01/1/1/24/00000/$timing/0x0/$qos"
change() {   # name expected fdtput-arguments...
    file=$work/$1
    cp "$work/second" "$file"
    case=$1:$2
    shift 2
    fdtput "$1" "$2" "$file" "$at$3" "$4" $5
}
at=$root/rp1/dsi@128000
node=/panel-dsi-generic@0
add() { change "$@"; cases="$cases $work/$case"; }
cases=
add lanes "01/1/4/24/00000/$timing/0x0/$qos" -t i $node/port/endpoint data-lanes "1 2 3 4"
add swapped 01- -t i $node/port/endpoint data-lanes "2 1"
add five 01- -t i $node/port/endpoint data-lanes "1 2 3 4 5"
add packed "01/1/1/18/00000/$timing/0x0/$qos" -t s $node dsi-color-format RGB666_PACKED
add format 01- -t s $node dsi-color-format RGB101010
add modes "01/1/1/24/10111/$timing/0x0/$qos" -t s $node mode "MODE_VIDEO MODE_VIDEO_SYNC_PULSE MODE_LPM MODE_NO_EOT_PACKET CLOCK_NON_CONTINUOUS"
add burst "01/1/1/24/01000/$timing/0x0/$qos" -t s $node mode "MODE_VIDEO MODE_VIDEO_BURST MODE_VIDEO_SYNC_PULSE"
add command 01- -t s $node mode "MODE_LPM"
add size "01/1/1/24/00000/$timing/154x0/$qos" -t i $node width-mm 154
add supply 01- -t i $node power-supply 5
add backlight 01- -t i $node backlight 5
add other 01- -t s $node compatible "raspberrypi,7inch-dsi simple-panel"
add porch 01- -t i $node/panel-timing hfront-porch 0
add wide 01- -t i $node/panel-timing hactive 5000
add clock 01- -t i $node/panel-timing clock-frequency 0
add wiring 01- -t i "" interrupts "49 4"
add off 00- -t s "" status disabled
at=
add priority "01/1/1/24/00000/$timing/0x0/0" -t bu $root brcm,vdm-qos-map "8 8 8 9 10 10 11 16"
cp "$work/first" "$work/both"
fdtput -t s "$work/both" $root/rp1/dsi@128000 status okay
"$work/tree" "$@" "$work/both:11/0/1/24/00000/$timing/0x0/$qos" $cases
echo "PASS displays on CAM/DISP 0 and 1 and PCIe priorities"
