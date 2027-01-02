#!/bin/bash
# Generated locally by Pectin Imager. The embedded checksums bind this pair to one installation.
# Leave BOOT before the read-back remount. No open script descriptor may pin the volume.
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C
unset CDPATH
umask 077
if [[ $0 != Pectin-Pair && $0 != Pectin-Manager ]]; then
    script=$(cat "$0")
    cd /
    exec /bin/bash -p -c "$script" Pectin-Pair "$@"
fi
fail() { printf 'Pectin: %s\n' "$*" >&2; exit 1; }
[[ $# == 1 && $1 =~ ^(check|install|restore)$ ]] || fail 'Use check, install or restore'
mode=$1
[[ $(uname -s) == Darwin && $(sw_vers -buildVersion) == 26B131 ]] || fail 'Requires macOS 26B131'
if [[ $0 == Pectin-Manager && $mode != check ]]; then
    # Manager has already obtained authorization for this single transaction.
    [[ $EUID == 0 ]] || fail 'Administrator authorization required'
    sudo() { "$@"; }
else
    [[ $EUID != 0 ]] || fail 'Run as a regular user on the Pi'
fi
nv=$(ioreg -ar -k PectinNVMode -d 1 | plutil -extract 0.PectinNVMode raw -)
[[ $nv == persistent || $nv == persistent-readonly || $nv == volatile ]] || fail 'Expected a Pectin installation'
part='@PART@'
active='@KERNEL@'
folder='@FOLDER@'
checksums=$(cat <<'SUMS'
@CHECKSUMS@
SUMS
)
bundle=PectinMetal.bundle
exe=Contents/MacOS/PectinMetal
installed=/Library/GPUBundles/$bundle
driver=/System/Library/CoreServices/CoreTypes.bundle/Contents/Library/$bundle/$exe
data=/System/Volumes/Data$driver
[[ -L $installed/$exe && $(readlink "$installed/$exe") == "$driver" &&
   -f $driver && ! -L $driver && -f $data && ! -L $data && $data -ef $driver ]] ||
    fail 'Cannot confirm the installed Metal link and APFS Data file'
[[ ! -e /Library/Apple/usr/libexec/oah/libRosettaRuntime ]] || fail 'Unsupported Intel installation'

field() { plutil -extract "$2" raw - <<<"$1"; }
identify() {
    local info store actual
    info=$(diskutil info -plist /) || return 1
    [[ $(plutil -extract APFSPhysicalStores raw -expect array - <<<"$info") == 1 ]] || return 1
    store=$(field "$info" APFSPhysicalStores.0.APFSPhysicalStore) || return 1
    [[ $store =~ ^disk[0-9]+s3$ ]] || return 1
    info=$(diskutil info -plist "$store") || return 1
    actual=$(field "$info" DiskUUID | tr A-F a-f) || return 1
    [[ $actual == "$part" && $(field "$info" Content) == Apple_APFS ]] || return 1
    local parent=${store%s3}
    [[ $(field "$info" ParentWholeDisk) == "$parent" ]] || return 1
    device=${parent}s2
    info=$(diskutil info -plist "$device") || return 1
    [[ $(field "$info" DeviceIdentifier) == "$device" && $(field "$info" ParentWholeDisk) == "$parent" &&
       $(field "$info" Content) == EFI && $(field "$info" VolumeName) == BOOT &&
       $(field "$info" FilesystemType) == msdos && $(field "$info" WritableVolume) == true ]] || return 1
    [[ $(field "$info" FilesystemName) == 'MS-DOS FAT32' ]] || return 1
    boot=$(field "$info" MountPoint) || return 1
    [[ $boot == /Volumes/* && -d $boot && ! -L $boot ]] || return 1
    kit=$boot/$folder
    [[ -d $kit && ! -L $kit ]]
}
digest() {
    [[ -f $1 && ! -L $1 ]] || return 1
    shasum -a 256 "$1" | cut -c1-64
}
expected() { awk -v path="$1" '$2 == path {print $1}' <<<"$checksums"; }
verify() {
    local hash
    hash=$(expected "$2") || return 1
    [[ $hash =~ ^[0-9a-f]{64}$ && $(digest "$1") == "$hash" ]]
}
verify_boot() {
    local hash path
    verify "$boot/config.txt" config.txt && verify "$boot/cmdline.txt" cmdline.txt || return 1
    while read -r hash path; do
        if [[ $path == boot/* ]]; then
            verify "$boot/${path#boot/}" "$path" || return 1
        fi
    done <<<"$checksums"
}
# BOOT v3 only. Each destination comes from the fixed profile checked by
# Imager or Manager. An absent old audio overlay is a real rollback state.
count=0
firmware_matches() {
    local side=$1 name=$2
    if [[ $side == old && -z $(expected "old/boot/$name") ]]; then
        [[ ! -e $boot/$name && ! -L $boot/$name ]]
    else
        verify "$boot/$name" "$side/boot/$name"
    fi
}
inspect_firmware() {
    local hash path name
    while read -r hash path; do
        [[ $path == new/boot/* ]] || continue
        name=${path#new/boot/}
        [[ ! -L $boot/overlays && -d $boot/overlays ]] || fail 'Invalid overlay directory'
        verify "$kit/$path" "$path" || fail "Invalid target firmware $name"
        if [[ -n $(expected "old/boot/$name") ]]; then
            verify "$kit/old/boot/$name" "old/boot/$name" || fail "Invalid firmware backup $name"
        else
            case "$name" in
                overlays/hifiberry-dac.dtbo|overlays/i2s-dac.dtbo|overlays/max98357a.dtbo|overlays/googlevoicehat-soundcard.dtbo) ;;
                *) fail "Missing firmware backup $name" ;;
            esac
        fi
        paths[count]=$name
        if firmware_matches old "$name"; then origin[count]=old
        elif firmware_matches new "$name"; then origin[count]=new
        else fail "Unrecognized BOOT file $name"; fi
        count=$((count + 1))
    done <<<"$checksums"
}
verify_firmware() {
    local i which=$1
    for ((i=0; i<count; ++i)); do
        if [[ $1 == original ]]; then which=${origin[i]}; fi
        firmware_matches "$which" "${paths[i]}" || return 1
    done
    return 0
}
prepare_firmware() {
    local i name source target
    for ((i=0; i<count; ++i)); do
        name=${paths[i]}
        source=${origin[i]}/boot/$name
        target=$side/boot/$name
        if [[ -n $(expected "$source") ]]; then
            sudo cp "$boot/$name" "$ktmp/f$i-old"
            verify "$ktmp/f$i-old" "$source" || fail "Firmware backup failed for $name"
        fi
        if [[ -n $(expected "$target") ]]; then
            sudo cp "$kit/$target" "$ktmp/f$i-new"
            verify "$ktmp/f$i-new" "$target" || fail "Firmware copy failed for $name"
        fi
    done
}
switch_firmware() {
    local i name desired source slot rc=0
    for ((i=0; i<count; ++i)); do
        name=${paths[i]}
        source=${origin[i]}
        desired=$side
        slot=$ktmp/f$i-new
        if [[ $1 == undo ]]; then
            desired=${origin[i]}
            source=$side
            slot=$ktmp/f$i-old
        fi
        firmware_matches "$desired" "$name" && continue
        if [[ -L $boot/overlays ]] || ! firmware_matches "$source" "$name"; then
            rc=1
        elif [[ -z $(expected "$desired/boot/$name") ]]; then
            sudo unlink "$boot/$name" || rc=1
        else
            verify "$slot" "$desired/boot/$name" && sudo mv -f "$slot" "$boot/$name" || rc=1
        fi
        firmware_matches "$desired" "$name" || rc=1
        if [[ $rc != 0 && $1 != undo ]]; then return 1; fi
    done
    return "$rc"
}
verify_live() {
    identify && verify_boot && verify_firmware "$1" && verify "$boot/$active" "$1/kernel.img" &&
        verify "$data" "$1/$bundle/$exe" && [[ $driver -ef $data ]]
}
remount() {
    local original=$device
    sync && sudo diskutil unmount "$original" && sudo diskutil mount nobrowse "$original" &&
        identify && [[ $device == "$original" ]]
}
identify || fail 'Mount BOOT from the same Pectin disk first'
verify_boot || fail 'Settings or firmware changed after staging'
inspect_firmware
work=$(mktemp -d /private/tmp/pectin-pair.XXXXXXXX)
ktmp=
mtmp=
pending=0
locked=0
lock=/private/var/run/pectin-pair.lock
undo() {
    local offset=$1 dest=$2 name=$3
    if ! verify "$dest" "$name"; then
        verify "$offset/old" "$name" && sudo mv -f "$offset/old" "$dest" && verify "$dest" "$name"
    fi
}
discard() {
    local dir=$1 name
    [[ ${dir##*/} =~ ^\.pectin\.[a-zA-Z0-9]{8}$ && -d $dir && ! -L $dir ]] || return 1
    for name in old new; do
        if [[ -f $dir/$name ]]; then sudo unlink "$dir/$name" || return 1; fi
    done
    local i
    for ((i=0; i<count; ++i)); do
        for name in "f$i-old" "f$i-new"; do
            if [[ -f $dir/$name ]]; then sudo unlink "$dir/$name" || return 1; fi
        done
    done
    sudo rmdir "$dir"
}
cleanup() {
    local rc=$?
    trap - EXIT HUP INT TERM
    set +e
    local keep=0
    if [[ $pending == 1 ]]; then
        local failed=0
        if identify && verify_boot; then
            ktmp=$boot/${ktmp##*/}
            undo "$ktmp" "$boot/$active" "$old_k" || failed=1
            switch_firmware undo || failed=1
            verify_firmware original || failed=1
            undo "$mtmp" "$data" "$old_m" || failed=1
            sync
        else
            failed=1
        fi
        if [[ $failed == 0 ]]; then
            echo 'Original pair restored. Do not restart until BOOT is unmounted.' >&2
        else
            keep=1
            echo 'Rollback incomplete. Do not reboot. Use restore with the same kit.' >&2
        fi
        rc=1
    fi
    # Only discard known temporary files once no unverified replacement depends on them.
    if [[ $locked == 1 ]]; then
        if [[ $keep == 0 ]]; then
            if [[ -n $mtmp ]]; then discard "$mtmp"; fi
            if [[ -n $ktmp ]] && identify; then discard "$boot/${ktmp##*/}"; fi
        fi
        sudo rmdir "$lock"
    fi
    if [[ $work == /private/tmp/pectin-pair.* ]]; then rm -rf "$work"; fi
    exit "$rc"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

# Verify both ordinary bundles on Data. The installed copy uses an executable symlink.
for side in old new; do
    verify "$kit/$side/kernel.img" "$side/kernel.img" || fail 'Invalid staged kernel'
    for leaf in Contents/Info.plist "$exe" Contents/Resources/THIRD_PARTY_NOTICES.txt Contents/_CodeSignature/CodeResources; do
        mkdir -p "$work/$side/$bundle/${leaf%/*}"
        cp "$kit/$side/$bundle/$leaf" "$work/$side/$bundle/$leaf"
        verify "$work/$side/$bundle/$leaf" "$side/$bundle/$leaf" || fail 'Invalid staged Metal file'
        if [[ $leaf != "$exe" ]]; then
            verify "$installed/$leaf" "$side/$bundle/$leaf" || fail 'Installed bundle resources changed'
        fi
    done
    chmod u+x "$work/$side/$bundle/$exe"
    codesign --verify --strict --all-architectures "$work/$side/$bundle" || fail 'Metal signature verification failed'
done
which_side() {
    if verify "$1" "old/$2"; then echo "old/$2"
    elif verify "$1" "new/$2"; then echo "new/$2"
    else fail "Unknown file at $1"; fi
}
old_k=$(which_side "$boot/$active" kernel.img)
old_m=$(which_side "$data" "$bundle/$exe")
if [[ $mode == check ]]; then
    if [[ $0 == Pectin-Manager ]]; then
        if verify_live old; then echo 'PECTIN_STATE=old'
        elif verify_live new; then echo 'PECTIN_STATE=new'
        else
            identify && verify_boot && verify_firmware original && verify "$boot/$active" "$old_k" && verify "$data" "$old_m" ||
                fail 'Installation changed while checking'
            echo 'PECTIN_STATE=mixed'
        fi
        exit 0
    fi
    verify_live old || verify_live new || fail 'Mixed pair. Run restore before restarting.'
    echo 'Verified installed pair and staged files. BOOT remains mounted.'
    exit 0
fi
side=new
if [[ $mode == restore ]]; then side=old; fi
if verify_live "$side"; then
    echo 'Requested pair already installed.'
    sudo diskutil unmount "$device"
    exit 0
fi
if [[ $mode == install ]]; then verify_live old || fail 'Expected the original pair. Run restore first.'; fi
sudo mkdir "$lock" || fail 'Another update may be running'
locked=1
ktmp=$(sudo mktemp -d "$boot/.pectin.XXXXXXXX")
mtmp=$(sudo mktemp -d "$(dirname "$data")/.pectin.XXXXXXXX")
sudo chmod 711 "$mtmp"
prepare_firmware
sudo cp "$boot/$active" "$ktmp/old"
sudo cp -p "$data" "$mtmp/old"
sudo cp "$kit/$side/kernel.img" "$ktmp/new"
sudo install -o root -g wheel -m 755 "$work/$side/$bundle/$exe" "$mtmp/new"
verify "$ktmp/old" "$old_k" && verify "$mtmp/old" "$old_m" || fail 'Backup verification failed'
verify "$ktmp/new" "$side/kernel.img" && verify "$mtmp/new" "$side/$bundle/$exe" || fail 'Temporary file mismatch'
identify && verify_boot && verify_firmware original && verify "$boot/$active" "$old_k" && verify "$data" "$old_m" ||
    fail 'Installation changed during preparation'
sync
pending=1
sudo mv -f "$mtmp/new" "$data"
verify "$data" "$side/$bundle/$exe" || fail 'Metal read-back failed'
sync
switch_firmware apply || fail 'Firmware replacement failed'
sync
sudo mv -f "$ktmp/new" "$boot/$active"
verify_live "$side" || fail 'Pair read-back failed'
remount || fail 'BOOT remount failed'
ktmp=$boot/${ktmp##*/}
verify_live "$side" || fail 'Post-remount verification failed'
pending=0
discard "$ktmp"
ktmp=
discard "$mtmp"
mtmp=
sync
sudo diskutil unmount "$device"
echo "Verified $mode. BOOT unmounted. Restart manually when ready."
