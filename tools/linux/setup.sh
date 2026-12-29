#!/bin/bash
# Fetch the pinned Project Malum tools and run the offline tests. Installs nothing system-wide.
set -euo pipefail
source "$(dirname "$0")/env.sh"
checkout() {
    local destination=$1 url=$2 commit=$3
    if [[ ! -e $destination ]]; then
        git init -q "$destination"
        git -C "$destination" remote add origin "$url"
        git -C "$destination" fetch --depth 1 origin "$commit"
        git -C "$destination" checkout --detach "$commit"
    fi
    if [[ $(git -C "$destination" rev-parse HEAD) != "$commit" ]] ||
       ! git -C "$destination" diff --quiet HEAD --; then
        echo "Expected a clean checkout of $destination at $commit" >&2
        exit 1
    fi
}
checkout "$work/malum" https://github.com/Cam396/ProjectMalum.git 901a435483f1bc2ed115a8f4dda67b7a1987aa1f
if ! python3 -B -c 'from projects import WORK; from lzfse_decoder import LzfseDecoder; LzfseDecoder()' 2>/dev/null; then
    (
        tmp=$(mktemp -d "$work/lzfse.XXXXXXXX")
        trap 'rm -rf -- "$tmp"' EXIT
        cd "$tmp"
        apt-get download liblzfse1
        dpkg-deb -x liblzfse1_*.deb unpacked
        cp unpacked/usr/lib/*/liblzfse.so.1.0 "$work/"
        cd "$work"
    )
fi
python3 -B -c 'from projects import WORK; from lzfse_decoder import LzfseDecoder; LzfseDecoder()'
python3 -B -m unittest -v test_pectin_image
