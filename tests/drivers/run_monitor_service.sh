#!/bin/sh
# Host test of the service through which apps control a monitor.
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
xcrun clang++ -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Idrivers/display -Iplatform/bcm2712 -Ikernel/runtime -I"${1:?missing kernel object directory}" \
    tests/drivers/monitor_service_test.cpp -o "$work/service"
"$work/service"
echo "PASS monitor controls for apps"
