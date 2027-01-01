# Sourced by the build scripts. Everything they create goes to Pectin's ignored build directory.
cd "$(dirname "${BASH_SOURCE[0]}")"
umask 077
if [[ $EUID == 0 ]]; then echo 'Run as a regular user.' >&2; exit 1; fi
root=$(cd ../.. && pwd)
work=$root/build/linux
if [[ $root =~ [[:space:],\'] ]]; then echo 'Use a checkout path without spaces, commas or single quotes.' >&2; exit 1; fi
mkdir -p "$work"

# Pectin's own build scripts say which patches there are and in which order.
pectin_patches() {
    local line PROJECT=$root project=$root DEPS=$root/third_party/mesa
    line=$(grep -E '^patches=\(.*\)$' "$root/third_party/$1/build.sh") || { echo "No patch list for $1" >&2; return 1; }
    eval "$line"
}
