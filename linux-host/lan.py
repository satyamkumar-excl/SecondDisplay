"""Connect a local IPv4 socket and hand it to the native TLS sender."""
import ipaddress
import json
import os
import socket
import ssl
import subprocess
from contextlib import ExitStack

import usb_pairing
import devices


def local_route(text):
    try:
        target = ipaddress.IPv4Address(text)
        if target.is_loopback or target.is_multicast or target.is_unspecified:
            raise ValueError()
        interfaces = json.loads(subprocess.check_output(['ip', '-j', '-4', 'addr', 'show', 'up'], timeout=3))
        matches = []
        for device in interfaces:
            for addr in device['addr_info']:
                local = ipaddress.IPv4Interface(f"{addr['local']}/{addr['prefixlen']}")
                if target == local.ip:
                    raise ValueError()
                if target in local.network and target not in (local.network.network_address, local.network.broadcast_address):
                    matches.append((device['ifname'], str(local.ip)))
        if len(matches) != 1:
            raise ValueError()
        return matches[0]
    except ValueError:
        raise usb_pairing.PairingFailure('Check the tablet address and connect both devices to the same network.') from None


def start(binary, text, cancelled, cancellable, tablet):
    try:
        cert = tablet.path.read_bytes()
        if devices.identifier(cert) != tablet.key:
            raise usb_pairing.PairingFailure('The saved tablet changed. Open Second Display again.')
    except FileNotFoundError:
        raise usb_pairing.PairingFailure('Pair the tablet over USB first.') from None
    interface, source = local_route(text)
    _, credentials = usb_pairing.identity(cancellable)
    with ExitStack() as stack:
        sock = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_STREAM))
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, interface.encode() + b'\0')
        # Detect a lost Wi-Fi route even when the desktop is idle and produces no new pictures.
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPIDLE, 4)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPINTVL, 1)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPCNT, 3)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_USER_TIMEOUT, 8000)
        sock.bind((source, 0))
        sock.settimeout(3)
        if cancelled.is_set():
            raise InterruptedError()
        sock.connect((text, 47994))
        fds = [sock.fileno()]
        for data in (ssl.DER_cert_to_PEM_cert(cert).encode('ascii'), credentials):
            file = stack.enter_context(os.fdopen(os.memfd_create('second-display'), 'wb'))
            file.write(data)
            file.flush()
            fds.append(file.fileno())
        if cancelled.is_set():
            raise InterruptedError()
        return subprocess.Popen([str(binary), 'virtual-stream-lan', *map(str, fds)], pass_fds=fds,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
