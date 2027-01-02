#!/bin/bash
# Run on an Intel Mac with a desktop session. No admin rights or physical media.
set -euo pipefail
cd "$(dirname "$0")"
[[ $(uname -m) == x86_64 ]] || { echo 'Run GUI simulation tests on Intel macOS.' >&2; exit 1; }
export PECTIN_MODULE_CACHE="${PECTIN_MODULE_CACHE:-$PWD/build/modules}"
bash build.sh x86_64
work="$PWD/build/x86_64"
flags=(-whole-module-optimization -swift-version 5 -module-cache-path "$PECTIN_MODULE_CACHE" -target x86_64-apple-macosx14.0
       -parse-as-library)
xcrun swiftc "${flags[@]}" -I "$work" -L "$work" -lPectinCore \
    Tests/ManagerChecks/Checks.swift -o "$work/ManagerChecks"
"$work/ManagerChecks" ../../config
mkdir -p build/preview
stage=$(mktemp -d "$PWD/build/preview/test.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
app="$stage/Preview.app/Contents"
mkdir -p "$app/MacOS" "$app/Resources"
cp Resources/Info.plist "$app/"
version=$(plutil -extract CFBundleShortVersionString raw Resources/Info.plist)
ditto -x -k "$work/PectinManager-$version-x86_64.zip" "$stage"
ditto "$stage/PectinManager.app/Contents/Resources" "$app/Resources"
xcrun swiftc "${flags[@]}" -enable-testing -emit-library -static -emit-module -module-name PectinCore \
    Sources/PectinCore/*.swift -o "$stage/libPectinCore.a" -emit-module-path "$stage/PectinCore.swiftmodule"
xcrun swiftc "${flags[@]}" -I "$stage" -L "$stage" -lPectinCore \
    Sources/PectinManager/{Interface,BootViews,Manager,UpdateView}.swift \
    Tests/Interface/Preview.swift -o "$app/MacOS/PectinManager"
"$app/MacOS/PectinManager" "$PWD/build/preview"
xcrun swiftc "${flags[@]}" -module-name PairChecks Sources/PectinCore/*.swift Tests/PairChecks.swift Tests/Network.swift \
    -o "$app/MacOS/PectinManager"
bash Tests/Bridge.sh "$app/MacOS/PectinManager"
