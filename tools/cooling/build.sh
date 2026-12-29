#!/bin/sh
# Build the fan preference pane and tool into build/fan/.
set -eu
cd "$(dirname "$0")"
out=../../build/fan
pane="$out/PectinFan.prefPane/Contents"
rm -rf "$out"
mkdir -p "$pane/MacOS" "$pane/Resources"
flags="-O -swift-version 5 -target arm64-apple-macos26.0"
xcrun swiftc $flags -parse-as-library -emit-library -Xlinker -bundle -module-name PectinFan \
    Fan.swift Pane.swift -o "$pane/MacOS/PectinFan"
xcrun swiftc $flags -parse-as-library Fan.swift Tool.swift -o "$out/pectin-fan"
cp Info.plist "$pane/"
xcrun swift Icon.swift "$pane/Resources/icon.tiff"
codesign --force -s - "$out/PectinFan.prefPane" "$out/pectin-fan"
cp io.github.cosmo.pectin.fan.plist install.sh "$out/"
