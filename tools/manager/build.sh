#!/bin/bash
# Build on macOS with the Command Line Tools. No installation or service registration.
set -euo pipefail
cd "$(dirname "$0")"
arch=${1:-arm64}
case "$arch" in arm64|x86_64) ;; *) echo "Usage: bash build.sh [arm64|x86_64]" >&2; exit 2;; esac
work="$PWD/build/$arch"
mkdir -p "$work"
stage=$(mktemp -d "$work/package.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
app="$stage/PectinManager.app"
bin="$app/Contents/MacOS"
resources="$app/Contents/Resources"
mkdir -p "$bin" "$resources"
flags=(-whole-module-optimization -swift-version 5 -parse-as-library -module-cache-path "${PECTIN_MODULE_CACHE:-$PWD/build/modules}"
       -sdk "$(xcrun --sdk macosx --show-sdk-path)" -target "$arch-apple-macosx14.0")

xcrun swiftc "${flags[@]}" -emit-module -emit-library -static -module-name PectinCore \
    Sources/PectinCore/*.swift -o "$work/libPectinCore.a" -emit-module-path "$work/PectinCore.swiftmodule"
xcrun swiftc "${flags[@]}" -I "$work" -L "$work" -lPectinCore \
    Sources/PectinManager/*.swift -o "$bin/PectinManager"
cp Resources/Info.plist "$app/Contents/"
xcrun swift -module-cache-path "${PECTIN_MODULE_CACHE:-$PWD/build/modules}" Resources/Artwork.swift "$stage"
iconutil -c icns "$stage/Pectin.iconset" -o "$resources/Pectin.icns"
for script in install-pair launch-pair; do
    tr -d '\r' < "../imager/pectin_imager/boot/$script.sh" > "$resources/$script.sh"
    /bin/bash -n "$resources/$script.sh"
done
cp ../../platform/PectinTypes.bundle/Contents/Resources/RaspberryPi*.icns "$resources/"
cp ../../LICENSE "$resources/Pectin-LICENSE.txt"
cp ../../third_party/licenses/raspberry-pi.txt "$resources/"
tr -d '\r' < ../storage/boot/pectin-boot > "$resources/pectin-boot"
/bin/bash -n "$resources/pectin-boot"
digest=$(shasum -a 256 "$resources/pectin-boot" | cut -c1-64)
grep -Fq "static let helperHash = \"$digest\"" Sources/PectinCore/NativeBoot.swift || {
    echo 'Review changes to pectin-boot before packaging.' >&2
    exit 1
}
plutil -lint "$app/Contents/Info.plist"
test "$(lipo -archs "$bin/PectinManager")" = "$arch"
codesign --force --sign - --timestamp=none "$app"
codesign --verify --deep --strict --verbose=2 "$app"
version=$(plutil -extract CFBundleShortVersionString raw Resources/Info.plist)
zip="PectinManager-$version-$arch.zip"
ditto -c -k --keepParent --norsrc "$app" "$stage/$zip"
ditto -x -k "$stage/$zip" "$stage/verify"
codesign --verify --deep --strict "$stage/verify/PectinManager.app"
test -x "$stage/verify/PectinManager.app/Contents/MacOS/PectinManager"
mv -f "$stage/$zip" "$work/$zip"
(cd "$work" && shasum -a 256 "$zip" | tee "$zip.sha256")
