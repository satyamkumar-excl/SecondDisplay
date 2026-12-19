#!/usr/bin/env bash
set -euo pipefail
port=${1:-47858}
work=$(mktemp -d)
receiver_pid= motion_pid= host_pid=
stop_process() {
    if [[ -n "$1" ]]; then
        kill -TERM "$1" 2>/dev/null || true
        wait "$1" 2>/dev/null || true
    fi
}
cleanup() {
    stop_process "$host_pid"
    stop_process "$receiver_pid"
    stop_process "$motion_pid"
    rm -f -- "$work"/*.log "$work"/va.trace.*
    rmdir -- "$work"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

wait_for() {
    local pattern=$1 file=$2 pid=$3 attempts=$4
    while (( attempts-- > 0 )); do
        if rg -q -- "$pattern" "$file"; then return 0; fi
        kill -0 "$pid" 2>/dev/null || return 1
        sleep .1
    done
    return 1
}

verify_display_removed() {
    local display
    display=$(gdctl show)
    printf '%s\n' "$display"
    [[ "$display" != *"Virtual remote monitor"* ]]
}

./build/mock-receiver --local-decode "$port" > "$work/receiver.log" 2>&1 &
receiver_pid=$!
wait_for '^Listening' "$work/receiver.log" "$receiver_pid" 50

# Check rejection and recovery before starting the valid video session.
python3 - "$port" <<'PY'
import socket
import struct
import sys
import time

port = int(sys.argv[1])
def read_exact(link, n):
    result = b""
    while len(result) < n:
        chunk = link.recv(n - len(result))
        assert chunk, "EOF before handshake reply"
        result += chunk
    return result

def check(hello, status, payload=b""):
    with socket.create_connection(("127.0.0.1", port), timeout=5) as link:
        link.sendall(hello[:7])
        time.sleep(.03)
        link.sendall(hello[7:])
        assert read_exact(link, 12) == struct.pack("!4sHHI", b"SDHA", 2, status, 0)
        if payload:
            assert status == 0
            link.sendall(payload)
        link.shutdown(socket.SHUT_WR)
        assert not link.recv(1), "receiver acknowledged invalid input"

config = struct.pack("!4s6H", b"SDSP", 2, 2000, 1200, 60, 1, 0)
bad_version = struct.pack("!4s6H", b"SDSP", 1, 2000, 1200, 60, 1, 0)
bad_dimensions = struct.pack("!4s6H", b"SDSP", 2, 1920, 1200, 60, 1, 0)
check(bad_version, 1)
check(bad_dimensions, 2)
check(config, 0, struct.pack("!IIQ", 1, 8 * 1024 * 1024 + 1, 0))
check(config, 0, struct.pack("!IIQ", 1, 64, 0) + b"\0\0\1")
with socket.create_connection(("127.0.0.1", port), timeout=5) as link:
    link.sendall(config[:7])
    assert not link.recv(1), "partial hello was accepted"
print("Version/config rejected, valid hello accepted, malformed records and partial-hello timeout verified")
PY

/usr/bin/python3 motion_test.py > "$work/motion.log" 2>&1 &
motion_pid=$!
LIBVA_TRACE="$work/va.trace" ./build/host-probe virtual-stream-local "$port" --seconds 12 > "$work/host.log" 2>&1 &
host_pid=$!
wait_for '^Negotiated stream' "$work/host.log" "$host_pid" 1300 || { cat "$work/host.log"; exit 1; }
gdctl show > "$work/active.log"
status=0
wait "$host_pid" || status=$?
host_pid=
printf '\nAnimated stream exit status: %s\n' "$status"
cat "$work/host.log" "$work/receiver.log" "$work/motion.log" "$work/active.log"
test "$status" -eq 0
rg -q '2000x1200@60.000' "$work/active.log"
rg -q '^Receiver accepted protocol=2' "$work/host.log"
rg -q '^PASS: received=' "$work/receiver.log"
rg -q 'Animation frame callbacks' "$work/motion.log"
rg -q 'unsupported TCP video configuration' "$work/receiver.log"
rg -q 'invalid TCP video record' "$work/receiver.log"
rg -q 'unexpected TCP EOF' "$work/receiver.log"
rg -a --no-filename 'VAEntrypointEncSlice' "$work"/va.trace.*
submissions=$(rg -a --no-filename 'vaEndPicture ret = VA_STATUS_SUCCESS' "$work"/va.trace.* | wc -l)
printf 'Successful VA submissions: %s\n' "$submissions"
rg -q "^PASS: received=$submissions decoded=$submissions corrupt=0 " "$work/receiver.log"
printf '\nDisplays after normal shutdown\n'
verify_display_removed

stop_process "$motion_pid"
/usr/bin/python3 motion_test.py > "$work/second-motion.log" 2>&1 &
motion_pid=$!
./build/host-probe virtual-stream-local "$port" --seconds 30 > "$work/disconnect.log" 2>&1 &
host_pid=$!
wait_for '^Negotiated stream' "$work/disconnect.log" "$host_pid" 1300 || { cat "$work/disconnect.log"; exit 1; }
sleep 2
stop_process "$receiver_pid"
receiver_pid=
status=0
wait "$host_pid" || status=$?
host_pid=
printf '\nReceiver shutdown test, host exit status: %s\n' "$status"
cat "$work/disconnect.log"
tail -n 4 "$work/receiver.log"
test "$status" -eq 5
rg -q 'disconnected|Broken pipe|reset by peer' "$work/disconnect.log"
printf '\nDisplays after peer disconnect\n'
verify_display_removed
