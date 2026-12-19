#!/usr/bin/env python3
"""Test the v2 handshake over the Linux USB tether interface."""
import ipaddress
import json
from pathlib import Path
import socket
import subprocess
import sys
import struct
import time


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
        print(f"Testing {name} ({local}) → {target}:47990")
        sock.connect((str(target), 47990))
        hello = struct.pack(">4s6H", b"SDSP", 2, 2000, 1200, 60, 1, 0)
        sock.settimeout(3)
        for chunk in (hello[:3], hello[3:9], hello[9:]):
            sock.sendall(chunk)
            time.sleep(0.01)
        with sock.makefile("rb") as stream:
            reply = stream.read(12)
        if len(reply) != 12:
            raise ValueError(f"Incomplete SDHA: {reply.hex(' ')}")
        magic, version, status, reserved = struct.unpack(">4sHHI", reply)
        if (magic, version, reserved) != (b"SDHA", 2, 0):
            raise ValueError(f"Invalid SDHA: {reply.hex(' ')}")
        if status:
            raise ValueError(f"Receiver rejected hello (status {status})")
        print("Accepted: SDHA version 2, status 0. Handshake complete.")



if __name__ == "__main__":
    try:
        run(sys.argv[1] if len(sys.argv) == 2 else input("IPv4 address shown on tablet: ").strip())
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        sys.exit(f"Test stopped: {exc}")
