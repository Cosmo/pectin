#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
xcrun clang -std=c11 -O1 -fsanitize=address,undefined -Wall -Wextra -Werror \
    -Ikernel/translation -Ikernel/shim tests/cpu/platform.c -o "$work/platform"
"$work/platform"
xcrun clang -std=c11 -O2 -Wall -Wextra -Werror -Wno-format -Ikernel/translation tests/cpu/arithmetic.c -o "$work/arithmetic"
"$work/arithmetic"
