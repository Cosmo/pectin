#!/bin/bash
# Exercise the production shell and AppleScript quoting on macOS without sudo.
set -eEuo pipefail
trap 'echo "Bridge check failed at $LINENO" >&2' ERR
cd "$(dirname "$0")/.."
[[ $(uname -m) == x86_64 && $EUID != 0 ]] || exit 1
lab=$(mktemp -d "$PWD/build/bridge.XXXXXXXX")
trap 'rm -rf "$lab"' EXIT
boot="$lab/Test BOOT"
mkdir "$boot"
source_file=Sources/PectinCore/NativeBoot.swift
actions=$(sed -n '/private static let actions = #"""/,/"""#/p; /private static let commands = #"""/,/"""#/p' "$source_file" |
    sed '/private static let /d;/"""#/d;s/^    //')
authorize=$(sed -n '/private static let authorize = """/,/^    """$/p' "$source_file" |
    sed '1d;$d;s/ with administrator privileges//')
[[ $authorize == *'do shell script cmd'* && $authorize != *privileges* ]] || exit 1
program=$(printf "source /dev/stdin <<'PECTIN_TOOL'\n"; tr -d '\r' < ../storage/boot/pectin-boot
    printf 'PECTIN_TOOL\n%s\n' "$actions")
if /bin/bash -p -c "$program" PectinManager status > "$lab/out" 2>&1; then exit 1; fi
grep -q 'Run this on a board' "$lab/out"
sys=$(uuidgen)
part=$(uuidgen)
vol=$(uuidgen)
id=$(uuidgen)
identity="disk9s2:$sys:$part:$vol"
# Replace system interfaces only in this test invocation. Keep disk checks and plist parsing.
cat > "$lab/mock" <<'MOCK'
lab=$1; sys=$2; fixturePart=$3; vol=$4; shift 4
boot="$lab/Test BOOT"
sync() { :; }
ioreg() {
    echo '<plist version="1.0"><array><dict><key>PectinNVMode</key><string>persistent</string></dict></array></plist>'
}
diskutil() {
    local contents point=''
    case "$*" in
        'mount nobrowse disk9s2') touch "$lab/mounted"; return ;;
        'unmount disk9s2') rm "$lab/mounted"; return ;;
        'info -plist /') contents='<key>APFSPhysicalStores</key><array><dict><key>APFSPhysicalStore</key><string>disk9s3</string></dict></array>' ;;
        'info -plist disk9s3') contents="<key>ParentWholeDisk</key><string>disk9</string><key>Content</key><string>Apple_APFS</string><key>DiskUUID</key><string>$sys</string>" ;;
        'info -plist disk9') contents='<key>DeviceIdentifier</key><string>disk9</string><key>Content</key><string>GUID_partition_scheme</string><key>VirtualOrPhysical</key><string>Physical</string>' ;;
        'info -plist disk9s2'|"info -plist $boot")
            if [[ -f $lab/mounted ]]; then point=$boot; fi
            contents="<key>DeviceIdentifier</key><string>disk9s2</string><key>ParentWholeDisk</key><string>disk9</string><key>Content</key><string>EFI</string>
                <key>DiskUUID</key><string>$fixturePart</string><key>VolumeUUID</key><string>$vol</string><key>VolumeName</key><string>BOOT</string>
                <key>FilesystemType</key><string>msdos</string><key>FilesystemName</key><string>MS-DOS FAT32</string>
                <key>MountPoint</key><string>$point</string><key>WritableVolume</key><true/>" ;;
        'list -plist physical')
            contents="<key>AllDisksAndPartitions</key><array><dict><key>DeviceIdentifier</key><string>disk9</string><key>Content</key><string>GUID_partition_scheme</string>
                <key>Partitions</key><array><dict><key>DeviceIdentifier</key><string>disk9s2</string><key>Content</key><string>EFI</string>
                <key>DiskUUID</key><string>$fixturePart</string><key>VolumeUUID</key><string>$vol</string><key>VolumeName</key><string>BOOT</string></dict></array></dict></array>" ;;
        *) echo "Unexpected disk query: $*" >&2; exit 1 ;;
    esac
    printf '<plist version="1.0"><dict>%s</dict></plist>\n' "$contents"
}
MOCK
mock="$(cat "$lab/mock")
$(printf '%s\n' "$program" | sed -e 's@/usr/sbin/diskutil@diskutil@g;s@/usr/sbin/ioreg@ioreg@g;s@/bin/sync@sync@g' \
    -e 's@\$EUID@0@g;s@/Volumes/\*@"$boot"@g;s@input=/private/tmp/@input=$lab/@g')"
run() {
    /usr/bin/osascript -e "$authorize" -- "$mock" PectinManager "$lab" "$sys" "$part" "$vol" "$@"
}
run mount "$identity" >/dev/null
[[ $(run status) == *"$boot" ]]
printf 'original\n' > "$boot/config.txt"
printf 'sibling\n' > "$boot/cmdline.txt"
input="$lab/pectin-manager-$id"
printf "a test with 'quotes'\n" > "$input"
hash() { shasum -a 256 "$1" | cut -c1-64; }
before=$(hash "$boot/config.txt")
other=$(hash "$boot/cmdline.txt")
after=$(hash "$input")
reject() {
    local expected=$1
    shift
    if run "$@" > "$lab/result" 2>&1; then exit 1; fi
    grep -q "$expected" "$lab/result" || { cat "$lab/result"; exit 1; }
    [[ $(hash "$boot/config.txt") == "$before" ]]
}
reject 'Drive changed' unmount "disk9s2:$sys:$part:$(uuidgen)"
reject 'Settings changed' save "$identity" config.txt "$id" "$before" "$before" "$after"
reject 'checksum mismatch' save "$identity" config.txt "$id" "$before" "$other" "$before"
run save "$identity" config.txt "$id" "$before" "$other" "$after"
cmp "$input" "$boot/config.txt"
[[ $(hash "$boot/cmdline.txt") == "$other" ]]
run unmount "$identity" >/dev/null
[[ ! -e $lab/mounted ]]
echo 'BOOT bridge passed with simulated diskutil and unprivileged AppleScript.'

if [[ $# == 0 ]]; then exit 0; fi
python3 -IB Tests/StagePair.py "$lab" "$sys"
mkdir "$lab/feed"
python3 -IB -u - "$lab/feed" > "$lab/server.log" 2>&1 <<'PY' &
import http.server, os, sys
os.chdir(sys.argv[1])
server = http.server.HTTPServer(("127.0.0.1", 0), http.server.SimpleHTTPRequestHandler)
print(server.server_port)
server.serve_forever()
PY
pid=$!
trap 'kill "$pid" 2>/dev/null || :; rm -rf "$lab"' EXIT
for i in {1..100}; do [[ -s "$lab/server.log" ]] && break; sleep 0.05; done
port=$(head -n1 "$lab/server.log")
[[ $port =~ ^[0-9]+$ ]]
"$1" "$boot" "$sys" "http://127.0.0.1:$port/"
kill "$pid"
wait "$pid" 2>/dev/null || :
trap 'rm -rf "$lab"' EXIT
# Keep the real sha256, codesign, lookups, copy, rename, read-back and rollback logic.
# Only the simulated disk, OS identity, file locations and administrator-only operations differ.
cat >> "$lab/mock" <<'PAIR'
sw_vers() { echo 26B131; }
install() { cp "$7" "$8"; }
PAIR
# Reuse the discovery preamble up to (and including) its probe call.
render() {
pair="$(cat "$lab/mock")
$(printf '%s\n' "$mock" | sed -n '/^source \/dev\/stdin /,/^probe$/p')
$(cat "$lab/guard.sh")
$(sed -e 's@\$EUID == 0@1 == 1@g;s@/Volumes/\*@"$lab/Test BOOT"@g' \
      -e 's@^installed=/Library/.*@installed=$lab/installed@;s@^driver=/System/.*@driver=$lab/driver@' \
      -e 's@^data=/System/.*@data=$driver@;s@/private/tmp/@$lab/@g;s@/private/var/run/@$lab/@g;s@/Library/Apple/@$lab/Apple/@g' \
      "$lab/pair.sh")"
[[ $pair != *"/private/"* && $pair != *"/System/"* && $pair != *"/Library/"* && $pair != *"/usr/sbin/diskutil"* ]]
}
render
transaction() {
    /usr/bin/osascript -e "$authorize" -- "$pair" Pectin-Manager "$lab" "$sys" "$part" "$vol" "$1" "${2:-$identity}"
}
cp "$boot/armstub8-2712.bin" "$lab/original-stub"
cp "$boot/config.txt" "$lab/original-config"
cp "$boot/cmdline.txt" "$lab/original-cmdline"
echo 'private' > "$boot/overlays/user.dtbo"
check_target() {
    [[ $(cat "$boot/armstub8-2712.bin") == target-armstub8-2712.bin ]]
    [[ $(cat "$boot/overlays/i2s-dac.dtbo") == target-overlays/i2s-dac.dtbo ]]
}
check_original() {
    cmp "$boot/armstub8-2712.bin" "$lab/original-stub"
    cmp "$boot/config.txt" "$lab/original-config"
    cmp "$boot/cmdline.txt" "$lab/original-cmdline"
    [[ ! -e "$boot/overlays/i2s-dac.dtbo" && $(cat "$boot/overlays/user.dtbo") == private ]]
}
touch "$lab/mounted"
if transaction check wrong > "$lab/result" 2>&1; then exit 1; fi
grep -q 'Drive changed' "$lab/result"
installer=("$boot"/Pectin-*/update.sh)
cp "${installer[0]}" "$lab/pristine"
printf '# tampered\n' >> "${installer[0]}"
if transaction check > "$lab/result" 2>&1; then exit 1; fi
grep -q 'Package changed' "$lab/result"
cp "$lab/pristine" "${installer[0]}"
[[ $(transaction check) == *'PECTIN_STATE=old'* ]]
transaction install > "$lab/result"
check_target
[[ ! -e $lab/mounted && $(cat "$boot/kernel_2712.img") == 'new kernel' ]]
cmp "$lab/driver" "$lab/new/PectinMetal.bundle/Contents/MacOS/PectinMetal"
touch "$lab/mounted"
[[ $(transaction check) == *'PECTIN_STATE=new'* ]]
transaction restore > "$lab/result"
check_original
[[ ! -e $lab/mounted && $(cat "$boot/kernel_2712.img") == 'old kernel' ]]
cmp "$lab/driver" "$lab/old/PectinMetal.bundle/Contents/MacOS/PectinMetal"
touch "$lab/mounted"
cp "$lab/new/PectinMetal.bundle/Contents/MacOS/PectinMetal" "$lab/driver"
[[ $(transaction check) == *'PECTIN_STATE=mixed'* ]]
if transaction install > "$lab/result" 2>&1; then exit 1; fi
transaction restore > "$lab/result"
check_original
cmp "$lab/driver" "$lab/old/PectinMetal.bundle/Contents/MacOS/PectinMetal"
echo 'Imager staging, Manager parsing, signed pair check, install, restore and mixed-pair recovery passed.'
sed -n '/let guardLocal = """/,/^        """$/p' "$source_file" | sed '1d;$d' > "$lab/guard.sh"
cp "$lab/ota.sh" "$lab/pair.sh"
render
offline() {
    /usr/bin/osascript -e "$authorize" -- "$pair" Pectin-Manager "$lab" "$sys" "$part" "$vol" "$1" "$identity" "$(cat "$lab/ota-path")"
}
touch "$lab/mounted"
[[ $(offline check) == *'PECTIN_STATE=old'* ]]
offline install > "$lab/result"
check_target
[[ ! -e $lab/mounted && $(cat "$boot/kernel_2712.img") == 'new kernel' ]]
touch "$lab/mounted"
[[ $(offline check) == *'PECTIN_STATE=new'* ]]
offline restore > "$lab/result"
check_original
[[ ! -e $lab/mounted && $(cat "$boot/kernel_2712.img") == 'old kernel' ]]
cmp "$lab/driver" "$lab/old/PectinMetal.bundle/Contents/MacOS/PectinMetal"
echo 'OTA installation and offline recovery passed.'
