#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root="$here/../.."
objects=${1:-"$root/build/output/work/objects"}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for suite in sdhci_host sdhci_queue sd_tree; do
    xcrun clang++ -std=c++20 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
        -I"$root/drivers/storage/sdhci" -I"$root/platform/bcm2712" -I"$root/drivers/wifi" \
        "$here/${suite}_test.cpp" -o "$work/$suite"
done
xcrun clang++ -std=c++20 -Wall -Wextra -Werror -O1 -g -Wl,-dead_strip \
    -I"$root/drivers/storage/sdhci" -I"$root/drivers/storage" -I"$root/platform/bcm2712" -I"$root/kernel/runtime" \
    -I"$root/drivers/power" -I"$root/drivers/wifi" -I"$root/drivers/display" -I"$objects" \
    "$here/sdhci_driver_test.cpp" -o "$work/sdhci_driver"
"$work/sdhci_driver"
"$work/sdhci_host"
"$work/sdhci_queue"
firmware=${2:-$root/inputs/firmware/bcm2712-rpi-5-b.dtb}
slot=/soc@107c000000/mmc@fff000
cases=
for source in "${firmware%/*}"/bcm2712*.dtb; do cases="$cases $source:1"; done
for value in 0 2 3; do
    cp "$firmware" "$work/$value"
    fdtput -t i "$work/$value" $slot supports-cqe $value
done
cp "$firmware" "$work/none"
fdtput -d "$work/none" $slot supports-cqe
cp "$firmware" "$work/flag"
fdtput "$work/flag" $slot supports-cqe
cp "$firmware" "$work/disabled"
fdtput -t s "$work/disabled" $slot status disabled
"$work/sd_tree" $cases "$work/0:0" "$work/2:2" "$work/3:1" "$work/none:0" "$work/flag:0" "$work/disabled:0"
