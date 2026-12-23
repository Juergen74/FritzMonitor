#!/bin/sh
# Runs a test with its own GNOME Keyring: call it through dbus-run-session.
# The daemon quits with that private bus.
# The keyring lives in a throwaway home directory and is unlocked with a
# fixed test password, so the user's real keyring is never touched.
set -eu
home="$(mktemp -d)"
trap 'rm -rf "$home"' EXIT
export HOME="$home" XDG_DATA_HOME="$home/.local/share" XDG_RUNTIME_DIR="$home/run"
mkdir -p "$XDG_DATA_HOME" "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"
eval "$(printf 'fritzmonitor-test' | gnome-keyring-daemon --unlock --components=secrets)"
export GNOME_KEYRING_CONTROL
"$@"
