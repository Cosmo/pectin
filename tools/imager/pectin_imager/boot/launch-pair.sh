#!/bin/bash
# Pectin Imager BOOT launcher v1
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C
unset CDPATH
umask 077
folder='@FOLDER@'
expected='@SHA256@'

fail() { printf 'Pectin: %s\n' "$*" >&2; exit 1; }
[[ $# == 1 && $1 =~ ^(check|install|restore)$ ]] || fail 'Use check, install or restore'
boot=$(cd -P "$(dirname "$0")" && pwd -P)
if [[ $1 != check ]]; then
    case "$(pwd -P)/" in
        "$boot/"*) fail 'Run cd ~ in Terminal first so BOOT can be unmounted.' ;;
    esac
fi
file=$boot/$folder/update.sh
[[ ! -L $boot/$folder && -f $file && ! -L $file ]] || fail 'Staged installer is missing'
[[ $(wc -c < "$file") -le 65536 ]] || fail 'Unexpected installer size'

# Preserve the final newline and execute exactly the verified bytes from memory.
script=$(cat "$file" && printf .)
script=${script%.}
[[ $(printf '%s' "$script" | shasum -a 256 | cut -c1-64) == "$expected" ]] ||
    fail 'Installer checksum mismatch. Check the drive in Pectin Imager.'
cd /
exec /bin/bash -p -c "$script" Pectin-Pair "$1"
