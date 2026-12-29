# Sourced by the build scripts. Everything they create goes to Pectin's ignored build directory.
cd "$(dirname "${BASH_SOURCE[0]}")"
umask 077
if [[ $EUID == 0 ]]; then echo 'Run as a regular user.' >&2; exit 1; fi
root=$(cd ../.. && pwd)
work=$root/build/linux
if [[ $root =~ [[:space:],\'] ]]; then echo 'Use a checkout path without spaces, commas or single quotes.' >&2; exit 1; fi
mkdir -p "$work"
