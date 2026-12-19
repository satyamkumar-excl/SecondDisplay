#!/usr/bin/env python3
"""Send one TCP test message over the Linux USB tether interface."""
import ipaddress
import json
from pathlib import Path
import socket
import subprocess
import sys


def run(target):
    target = ipaddress.IPv4Address(target)
    matches = []
    for device in Path("/sys/class/net").iterdir():
        driver = (device / "device/driver").resolve().name
        if driver not in {"rndis_host", "cdc_ncm", "cdc_ether"}:
            continue
        data = subprocess.check_output(["ip", "-j", "-4", "addr", "show", "dev", device.name])
        for item in json.loads(data)[0]["addr_info"]:
            addr = ipaddress.IPv4Interface(f"{item['local']}/{item['prefixlen']}")
            if target in addr.network and target != addr.ip:
                matches.append((device.name, str(addr.ip)))
    if len(matches) != 1:
        raise ValueError("No unique matching USB network. Check tethering and the tablet IP.")
    name, local = matches[0]
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.settimeout(5)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, name.encode() + b"\0")
        sock.bind((local, 0))
        print(f"Testing {name} ({local}) → {target}:47991")
        sock.connect((str(target), 47991))
        sock.sendall(b"PING\n")
        with sock.makefile("rb") as stream:
            reply = stream.readline(6)
        if reply != b"PONG\n":
            raise ValueError(f"Unexpected response: {reply!r}")
        print("PONG received. USB TCP test passed.")


if __name__ == "__main__":
    try:
        run(sys.argv[1] if len(sys.argv) == 2 else input("IPv4 address shown on tablet: ").strip())
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        sys.exit(f"Test stopped: {exc}")
