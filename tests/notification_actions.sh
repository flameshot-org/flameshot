#!/usr/bin/env bash
# Run with a built Flameshot binary, Xvfb, dbus-run-session, xdotool and dunst.
# Keep the test off the user's display, notification bus and clipboard.
set -euo pipefail
export flameshot="$(realpath "${1:-build/src/flameshot}")"
test -x "$flameshot"
sandbox=$(mktemp -d)
trap 'rm -rf "$sandbox"' EXIT
export HOME="$sandbox" XDG_RUNTIME_DIR="$sandbox" PATH="$sandbox:$PATH"
export XDG_CONFIG_HOME="$sandbox/config" XDG_DATA_HOME="$sandbox/data"
export XDG_CACHE_HOME="$sandbox/cache" XDG_SESSION_TYPE=x11 QT_QPA_PLATFORM=xcb
unset WAYLAND_DISPLAY SESSION_MANAGER DBUS_SESSION_BUS_ADDRESS
mkdir -p "$XDG_CONFIG_HOME/flameshot" "$HOME/pics"
cat > "$XDG_CONFIG_HOME/flameshot/flameshot.ini" <<INI
[General]
disabledTrayIcon=true
checkForUpdates=false
showDesktopNotification=true
saveAfterCopy=true
savePath=$HOME/pics
INI
if ! "$flameshot" config --check >/dev/null 2>&1; then
    # Builds with DISABLE_UPDATE_CHECKER omit this setting.
    sed -i "/^checkForUpdates=/d" "$XDG_CONFIG_HOME/flameshot/flameshot.ini"
fi
cat > "$HOME/xdg-open" <<'SH'
#!/bin/sh
printf '%s\n' "$1" >> "$HOME/opened"
SH
chmod +x "$HOME/xdg-open"
touch "$HOME/opened"
timeout 30s xvfb-run -a dbus-run-session -- bash -eu <<'SESSION'
dunst &
server=$!
"$flameshot" &
daemon=$!
trap 'kill "$daemon" "$server" 2>/dev/null || true' EXIT

wait_for() {
    for i in {1..100}; do
        if "$@"; then return; fi
        sleep 0.05
    done
    echo "Timed out waiting for $*" >&2
    exit 1
}
count_is() { [[ $(dunstctl count displayed 2>/dev/null) == "$1" ]]; }
daemon_ready() { dbus-send --session --print-reply --dest=org.freedesktop.DBus \
    /org/freedesktop/DBus org.freedesktop.DBus.NameHasOwner \
    string:org.flameshot.Flameshot | grep -q true; }
wait_for daemon_ready
wait_for count_is 0

# The capture commands have exited by the time the user clicks.
"$flameshot" full -p "$HOME/one.png"
"$flameshot" full -p "$HOME/two.png"
wait_for count_is 2
dunstctl action
wait_for grep -Fq 'one.png' "$HOME/opened"
dunstctl close-all
wait_for count_is 0

# A file deleted before activation must not reach the viewer.
"$flameshot" full -p "$HOME/gone.png"
wait_for count_is 1
rm "$HOME/gone.png"
dunstctl action
dunstctl close-all
wait_for count_is 0

"$flameshot" full -c
wait_for count_is 1
saved=$(find "$HOME/pics" -name '*.png' -printf '%f')
test -n "$saved"
dunstctl action
wait_for grep -Fq "$saved" "$HOME/opened"
test "$(wc -l < "$HOME/opened")" -eq 2
dunstctl close-all

# An earlier notification closing must not terminate an active editor.
kill "$daemon"
wait "$daemon" || true
echo 'autoCloseIdleDaemon=true' >> "$XDG_CONFIG_HOME/flameshot/flameshot.ini"
"$flameshot" &
daemon=$!
wait_for daemon_ready
"$flameshot" full -p "$HOME/previous.png"
wait_for count_is 1
dbus-send --session --type=method_call --dest=org.flameshot.Flameshot \
    / org.flameshot.Flameshot.captureScreen
timeout 3s xdotool search --sync --onlyvisible --pid "$daemon" --class flameshot
dunstctl close-all
wait_for count_is 0
sleep 0.2
xdotool search --onlyvisible --pid "$daemon" --class flameshot windowfocus
xdotool key Escape
# The deferred idle shutdown can now proceed.
wait "$daemon"
SESSION
