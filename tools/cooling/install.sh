#!/bin/sh
# Run with sudo from build/fan. Uninstall with: sudo ./install.sh uninstall
set -eu
cd "$(dirname "$0")"
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
dir="/Library/Application Support/PectinFan"
daemon=/Library/LaunchDaemons/io.github.cosmo.pectin.fan.plist
pane=/Library/PreferencePanes/PectinFan.prefPane
launchctl bootout system/io.github.cosmo.pectin.fan 2>/dev/null || true
if [ "${1:-}" = uninstall ]; then
    /usr/local/libexec/pectin-fan status >/dev/null 2>&1 && printf 'schedule=0\nfrom=0\nto=0\nday=\nnight=\n' > "$dir/config" && /usr/local/libexec/pectin-fan apply
    rm -rf "$daemon" "$pane" "$dir" /usr/local/libexec/pectin-fan
    exit 0
fi
install -d -o 0 -g 0 -m 755 /usr/local/libexec "$dir" /Library/PreferencePanes
install -o 0 -g 0 -m 755 pectin-fan /usr/local/libexec/pectin-fan
[ -e "$dir/config" ] || printf 'schedule=1\nfrom=23\nto=9\nday=\nnight=60:75,68:95,74:110,78:160\n' > "$dir/config"
chown 0:80 "$dir/config"
chmod 664 "$dir/config"
rm -rf "$pane"
ditto PectinFan.prefPane "$pane"
chown -R 0:0 "$pane"
install -o 0 -g 0 -m 644 io.github.cosmo.pectin.fan.plist "$daemon"
launchctl bootstrap system "$daemon"
