#!/bin/sh
# Tries the desktop in a window of your present one, with its own settings folder.
# Needs xserver-xephyr. SIZE=1600x900 changes the size.
set -e
here=$(readlink -f "${0%/*}/..")
command -v Xephyr >/dev/null || { echo "Please install xserver-xephyr first." >&2; exit 1; }
n=20; while [ -e /tmp/.X11-unix/X$n ]; do n=$((n+1)); done
try=$here/build/try; mkdir -p "$try/config" "$try/run"; chmod 700 "$try/run"
Xephyr :$n -screen "${SIZE:-1280x800}" -resizeable -no-host-grab -title "Cheetah" & x=$!
trap 'kill $x 2>/dev/null' EXIT INT TERM
sleep 1
mkdir -p "$try/config/cheetah"
# your own programs are running already; do not start them twice
[ -e "$try/config/cheetah/cheetah.conf" ] || printf '[session]\nautostart=false\n' > "$try/config/cheetah/cheetah.conf"
unset DBUS_SESSION_BUS_ADDRESS XDG_SESSION_ID WAYLAND_DISPLAY GTK_MODULES
DISPLAY=:$n XDG_RUNTIME_DIR=$try/run XDG_CONFIG_HOME=$try/config CHEETAH_DRY_RUN=1 CHEETAH_NO_POLKIT=1 "$here/bin/cheetah-session"
