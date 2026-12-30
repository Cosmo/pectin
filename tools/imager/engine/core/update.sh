#!/bin/bash
# Runs on an already installed Pi. Never repartition or reboot.
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C
unset CDPATH
umask 077
fail() { echo "Pectin: $*" >&2; exit 1; }
[[ $# == 1 && $1 =~ ^(check|install|restore)$ ]] || fail 'Use bash update.sh check, install or restore'
mode=$1
[[ $EUID != 0 && $(uname -s) == Darwin && $(sw_vers -buildVersion) == 26B131 ]] ||
    fail 'Run as a regular user on the Pi with macOS 26B131'
cd "$(dirname "$0")"
pkg=$(pwd -P)
bundle=Library/GPUBundles/PectinMetal.bundle
exe=Contents/MacOS/PectinMetal
driver=/System/Library/CoreServices/CoreTypes.bundle/Contents/Library/PectinMetal.bundle/$exe
kernel=BOOT/kernel_2712.img
[[ -L /$bundle/$exe && $(readlink "/$bundle/$exe") == "$driver" && -f $driver && ! -L $driver ]] ||
    fail 'Expected the PectinMetal link to the CoreTypes driver'
[[ ! -e /Library/Apple/usr/libexec/oah/libRosettaRuntime ]] || fail 'Intel installations require a matching Intel update'

verify_source() {
    (cd "$1" && shasum -a 256 -c "$pkg/$2" && codesign --verify --strict --all-architectures "$bundle")
}
verify_source "$pkg" SHA256SUMS
previous=$(shasum -a 256 PREVIOUS.sha256 | cut -c1-16)
saved="$HOME/Pectin-backup-26B131-$previous"
source_dir=$pkg
after=SHA256SUMS
if [[ $mode == restore ]]; then
    [[ -d $saved && ! -L $saved && -O $saved && ! -L $saved/$bundle/$exe && ! -L $saved/$kernel ]] ||
        fail 'Missing or unsafe backup directory'
    source_dir=$saved
    after=PREVIOUS.sha256
    verify_source "$saved" "$after"
fi

# Resolve both partitions through the running system on each mount.
boot=
mounted=0
pending=0
rollback_file() {
    local temporary=$1 destination=$2 expected=$3 actual
    if sudo cmp -s "$temporary/old" "$destination"; then
        sudo unlink "$temporary/old" || return 1
    else
        sudo mv -f "$temporary/old" "$destination" || return 1
    fi
    actual=$(shasum -a 256 "$destination" | cut -c1-64) || return 1
    [[ $actual == "$expected" ]] || return 1
    if sudo test -f "$temporary/new"; then
        sudo unlink "$temporary/new" || return 1
    fi
    sudo rmdir "$temporary"
}
cleanup() {
    if [[ $pending == 1 && $mounted == 1 ]]; then
        echo 'Replacement failed. Rolling back the installed files.' >&2
        local failed=0
        rollback_file "$ktmp" "$boot/kernel_2712.img" "$original_kernel" || failed=1
        if [[ -n $mtmp ]]; then
            rollback_file "$mtmp" "$driver" "$original_driver" || failed=1
        fi
        if [[ $failed != 0 ]]; then
            echo 'Rollback incomplete. Do not restart. Use the verified backup to restore.' >&2
        else
            echo 'Rollback verified. The replacement did not complete.' >&2
        fi
    fi
    if [[ $mounted == 1 ]]; then
        sudo /bin/bash -p ./pectin-boot unmount || echo 'BOOT may still be mounted. Do not restart.' >&2
    fi
}
trap cleanup EXIT
mount_boot() {
    local store uuid report
    store=$(diskutil info -plist / | plutil -extract APFSPhysicalStores.0.APFSPhysicalStore raw -)
    [[ $store =~ ^disk[0-9]+s[0-9]+$ ]] || fail 'Cannot identify the system partition'
    uuid=$(diskutil info -plist "$store" | plutil -extract DiskUUID raw -)
    [[ $uuid =~ ^[0-9a-fA-F-]{36}$ ]] || fail 'Missing system partition UUID'
    report=$(bash -p ./pectin-boot status)
    grep -qx Unmounted <<<"$report" || fail 'Close files and unmount BOOT first'
    report=$(sudo /bin/bash -p ./pectin-boot mount)
    mounted=1
    boot=$(sed -n 's/^Mounted at \(.*\) (writable: true)$/\1/p' <<<"$report")
    [[ $boot == /Volumes/* && -d $boot && ! -L $boot && -f $boot/kernel_2712.img ]] || fail 'Cannot identify BOOT'
    grep -Eiq "(^|[[:space:]])root=PARTUUID=$uuid([[:space:]]|$)" "$boot/cmdline.txt" ||
        fail 'BOOT does not select the running macOS partition'
}
unmount_boot() {
    sudo /bin/bash -p ./pectin-boot unmount
    mounted=0
}

check_installed() {
    local expected name file actual alternate
    while read -r expected name; do
        case "$name" in
            "$kernel") file=$boot/kernel_2712.img ;;
            "$bundle/$exe") file=$driver ;;
            "$bundle/Contents/"*) file=/$name ;;
            *) fail 'Unexpected manifest path' ;;
        esac
        actual=$(shasum -a 256 "$file" | cut -c1-64)
        if [[ $actual != "$expected" ]]; then
            # After power loss the two files may belong to different known versions.
            [[ $2 == recovery ]] || fail "Unexpected installed file: $name"
            alternate=$(awk -v path="$name" '$2 == path { print $1 }' SHA256SUMS)
            [[ $actual == "$alternate" ]] || fail "Unknown installed file: $name"
        fi
    done < "$1"
}

mount_boot
if [[ $mode == restore ]]; then
    check_installed PREVIOUS.sha256 recovery
else
    check_installed PREVIOUS.sha256 exact
    if [[ $mode == check ]]; then
        unmount_boot
        echo 'Verified the installed pair and the signed update. BOOT unmounted.'
        exit 0
    fi
    if [[ ! -e $saved && ! -L $saved ]]; then
        mkdir "$saved"
        mkdir -p "$saved/BOOT" "$saved/Library/GPUBundles"
        cp "$boot/kernel_2712.img" "$boot/config.txt" "$boot/cmdline.txt" "$saved/BOOT/"
        ditto "/$bundle" "$saved/$bundle"
        [[ -L $saved/$bundle/$exe ]] || fail 'Expected the saved driver link'
        unlink "$saved/$bundle/$exe"
        cp "$driver" "$saved/$bundle/$exe"
    fi
    [[ -d $saved && ! -L $saved && -O $saved && ! -L $saved/$bundle/$exe && ! -L $saved/$kernel ]] ||
        fail 'Unsafe backup directory'
    verify_source "$saved" PREVIOUS.sha256
    echo "Verified backup at $saved"
fi

# A kernel-only update must leave the installed driver and its metadata alone.
ktmp=$(sudo mktemp -d "$boot/.pectin.XXXXXXXX")
sudo cp "$source_dir/$kernel" "$ktmp/new"
sudo cmp "$source_dir/$kernel" "$ktmp/new"
sudo cp "$boot/kernel_2712.img" "$ktmp/old"
sudo cmp "$boot/kernel_2712.img" "$ktmp/old"
mtmp=
if cmp -s "$source_dir/$bundle/$exe" "$driver"; then
    echo 'Keeping the identical installed Metal driver.'
else
    [[ $? == 1 ]] || fail 'Cannot compare the installed driver'
    mtmp=$(sudo mktemp -d "$(dirname "$driver")/.pectin.XXXXXXXX")
    sudo install -o root -g wheel -m 755 "$source_dir/$bundle/$exe" "$mtmp/new"
    sudo cp -p "$driver" "$mtmp/old"
    sudo cmp "$driver" "$mtmp/old"
    sudo cmp "$source_dir/$bundle/$exe" "$mtmp/new"
fi
verify_source "$source_dir" "$after"
# The EXIT trap owns both originals until the pair has passed read-back.
original_kernel=$(shasum -a 256 "$boot/kernel_2712.img" | cut -c1-64)
original_driver=$(shasum -a 256 "$driver" | cut -c1-64)
pending=1
if [[ -n $mtmp ]]; then
    sudo mv -f "$mtmp/new" "$driver"
fi
sudo mv -f "$ktmp/new" "$boot/kernel_2712.img"
check_installed "$after" exact
pending=0
sudo unlink "$ktmp/old"
sudo rmdir "$ktmp"
unmount_boot
mount_boot
check_installed "$after" exact
unmount_boot
if [[ -n $mtmp ]]; then
    sudo unlink "$mtmp/old"
    sudo rmdir "$mtmp"
fi
echo "Verified $mode. BOOT unmounted. Restart manually when ready."
