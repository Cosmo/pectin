#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
firmware=${2:-inputs/firmware/bcm2712-rpi-5-b.dtb}
overlays=${firmware%/*}/overlays
flags="-std=c++20 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"

sed -n '/^#define vlog(/,$p' platform/bcm2712/uart_log.hpp > "$work/uart_log.hpp"
xcrun clang++ $flags -I"$work" -Itests/drivers/i2s_mock -Idrivers/audio -Idrivers/dma -Idrivers/gpio -Idrivers/wifi \
    -Iplatform/bcm2712 tests/drivers/i2s_test.cpp -o "$work/i2s"
for card in hifiberry-dac i2s-dac max98357a voicehat; do "$work/i2s" $card; done

xcrun clang++ $flags -Idrivers/wifi -Iplatform/bcm2712 tests/drivers/i2s_tree_test.cpp -o "$work/tree"
rp1=/axi/pcie@1000120000/rp1
sound=/soc@107c000000/sound
bus=3c0003   # GPIO18 to 21, and GPIO0 and 1
for source in "${firmware%/*}"/bcm2712*.dtb; do
    name=$work/$(basename "$source" .dtb)
    set -- "$source:0/3/0/-"
    for case in hifiberry-dac:1/$bus/0/- i2s-dac:2/$bus/0/- max98357a:3/3c0013/0/4 googlevoicehat-soundcard:4/3d0003/0/16; do
        fdtoverlay -i "$source" -o "$name.${case%%:*}" "$overlays/${case%%:*}.dtbo"
        set -- "$@" "$name.$case"
    done
    "$work/tree" "$@"
done
base=$work/bcm2712-rpi-5-b
cases=
put() {   # overlay name expected option node property value...
    overlay=$1 name=$2 expected=$3 option=$4
    shift 4
    cp "$base.$overlay" "$work/$name"
    fdtput -t "$option" "$work/$name" "$@"
    cases="$cases $work/$name:$expected"
}
put hifiberry-dac bus-only 0/$bus/0/- s $sound status disabled             # dtparam=i2s=on without a card
put hifiberry-dac off 0/3/0/- s $rp1/i2s@a0000 status disabled
put hifiberry-dac other-card 0/$bus/0/- s $sound compatible "hifiberry,hifiberry-dacplus"
put hifiberry-dac other-chip 0/$bus/0/- s /pcm5102a-codec compatible "ti,pcm5122"
put hifiberry-dac other-clock 0/$bus/0/- x $sound i2s-controller 1          # I2S1, where the card makes the clock
put hifiberry-dac request 0/$bus/0/- x $rp1/i2s@a0000 dmas 2f 22 2f 21
put hifiberry-dac no-dma 0/$bus/0/- s $rp1/dma@188000 status disabled
put max98357a format 0/3c0003/0/- s $sound simple-audio-card,format left_j
put max98357a low 0/3c0003/0/- x /max98357a sdmode-gpios 32 4 1
put max98357a clock-pin 0/3c0003/0/- x /max98357a sdmode-gpios 32 12 0
put max98357a other-pin 3/3c0803/0/11 x /max98357a sdmode-gpios 32 b 0    # sdmode-pin=11
cp "$base.max98357a" "$work/no-switch"
fdtput -d "$work/no-switch" /max98357a sdmode-gpios                          # no-sdmode
# UART2 has GPIO4 and 5, so the card is left alone.
put max98357a conflict 0/3c0033/10/- s $rp1/serial@38000 status okay
"$work/tree" $cases "$work/no-switch:3/$bus/0/-"
echo "PASS sound cards from Raspberry Pi's overlays, and pins with two owners"
