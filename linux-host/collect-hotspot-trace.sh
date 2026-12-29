#!/usr/bin/env bash
# Run from a GNOME session with one ADB-authorized tablet connected.
set -euo pipefail

trace_dir=$(mktemp -d "$PWD/second-display-trace.XXXXXXXX")
tablet_log=
tcp_log=
cleanup() {
    for pid in "$tablet_log" "$tcp_log"; do
        if [[ -n "$pid" ]]; then
            kill "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        fi
    done
    printf 'Logs saved in %s\n' "$trace_dir"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

adb get-state
{
    date --iso-8601=seconds
    ip -br -4 address
    adb shell ip -br -4 address
    adb shell cmd wifi status | sed -n '/^Wifi is connected to /p'
} > "$trace_dir/setup.log" 2>&1

adb logcat -v threadtime -T 1 -s SDVideoTrace:I SecondDisplay:W AndroidRuntime:E > "$trace_dir/tablet.log" 2>&1 &
tablet_log=$!

python3 -u - > "$trace_dir/tcp.log" 2>&1 <<'PY' &
import subprocess
import time

while True:
    print("SD_TCP_MONOTONIC_US", time.monotonic_ns() // 1000)
    subprocess.run(["ss", "-ntiH", "state", "established", "dport", "=", ":47994"], check=True)
    time.sleep(0.25)
PY
tcp_log=$!

adb shell am force-stop dev.display.probe
adb shell am start -W -n dev.display.probe/.Launcher --ez trace_video true
printf 'Use Extend, reproduce the lag, then click Disconnect and close the Linux window.\n'
SECOND_DISPLAY_TRACE=1 /usr/bin/second-display > "$trace_dir/host.log" 2>&1
if ! grep -q '^SD_HOST_COLUMNS ' "$trace_dir/host.log"; then
    printf 'No stream trace was recorded. Close any other Second Display window before starting again.\n' >&2
    exit 1
fi
