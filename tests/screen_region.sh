#!/bin/sh
# Run with tests/screen_region.sh /path/to/flameshot on Linux.
# Requires Xvfb, timeout and ImageMagick.
set -eu

if [ "$#" -eq 1 ]; then
    exec xvfb-run -a -s '-screen 0 1280x720x24 -nolisten tcp' \
        sh "$0" "$1" --inside-xvfb
fi
[ "$#" -eq 2 ] && [ "$2" = --inside-xvfb ] || exit 1
bin=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unset WAYLAND_DISPLAY QT_SCREEN_SCALE_FACTORS HYPRLAND_INSTANCE_SIGNATURE
export DBUS_SESSION_BUS_ADDRESS="unix:path=$tmp/no-bus"
export HOME="$tmp" XDG_CONFIG_HOME="$tmp/config" XDG_CACHE_HOME="$tmp/cache"
export XDG_RUNTIME_DIR="$tmp" XDG_SESSION_TYPE=x11 QT_QPA_PLATFORM=xcb
mkdir -p "$XDG_CONFIG_HOME/flameshot"
printf '[General]\nuseX11LegacyScreenshot=true\n' > "$XDG_CONFIG_HOME/flameshot/flameshot.ini"

capture() {
    timeout 15 "$bin" screen --raw "$@" > "$tmp/result.png"
}

check_size() {
    expected=$1
    shift
    capture "$@"
    actual=$(magick identify -format '%wx%h' "$tmp/result.png")
    if [ "$actual" != "$expected" ]; then
        echo "scale $QT_SCALE_FACTOR $*: expected $expected, got $actual" >&2
        exit 1
    fi
}

for QT_SCALE_FACTOR in 2 1.25 1; do
    export QT_SCALE_FACTOR
    check_size 1280x720 -n 0
    check_size 80x60 -n 0 --region 80x60+850+510
    # On a single monitor the implicit selection must work too.
    check_size 1280x720
    check_size 20x20 --region 80x60+1260+700
    status=0
    capture --region 80x60+1280+720 || status=$?
    # E_ABORTED, with no image on stdout.
    if [ "$status" -ne 2 ] || [ -s "$tmp/result.png" ]; then
        echo "Expected an out-of-bounds capture to abort at scale $QT_SCALE_FACTOR" >&2
        exit 1
    fi
done
