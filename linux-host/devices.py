"""Saved tablet identities and short-lived, untrusted local address hints."""
from dataclasses import dataclass
import hashlib
import ipaddress
import json
import logging
from pathlib import Path
import socket
import subprocess
import time

import usb_pairing

PORT = 47995
TTL = 7


def identifier(der):
    return hashlib.sha256(der).hexdigest()


def name_hint(value):
    return ' '.join(''.join(c for c in value if c.isalnum() or c in " ._-()'").split())[:40]


@dataclass
class Tablet:
    path: Path
    key: str
    address: str = ''
    model: str = ''
    seen: float = 0

    @property
    def address_file(self):
        if self.path == usb_pairing.peer_path():
            return self.path.with_name('last-ip')
        return self.path.with_suffix('.ip')

    def read(self, file):
        try:
            return file.read_text().strip()
        except (OSError, UnicodeError):
            return ''

    @property
    def last(self):
        return self.read(self.address_file)

    @property
    def name(self):
        return (name_hint(self.read(self.path.with_suffix('.name'))) or self.model
                or 'Tablet · ' + self.key[:6].upper())

    def remember(self, address, model):
        # A label is cosmetic, never a credential. Persist only after mutual TLS.
        if self.path.exists():
            self.address_file.write_text(address)
            if model:
                self.path.with_suffix('.name').write_text(model)

    def forget(self):
        self.path.unlink(missing_ok=True)
        self.address_file.unlink(missing_ok=True)
        self.path.with_suffix('.name').unlink(missing_ok=True)

    def expire(self, now):
        if self.address and now - self.seen >= TTL:
            self.address = ''
            return True
        return False


def saved():
    legacy = usb_pairing.peer_path()
    records = {}
    for path in [legacy, *sorted(legacy.parent.glob('tablet-*.der'))]:
        if path.is_file():
            key = identifier(path.read_bytes())
            records[key] = Tablet(path, key)
    return records


def add(der):
    key = identifier(der)
    if key in saved():
        raise FileExistsError()
    path = usb_pairing.peer_path().with_name('tablet-' + key + '.der')
    usb_pairing.save_peer(der, path)
    return key


def lan_interfaces():
    lines = subprocess.check_output(['nmcli', '-t', '-f', 'DEVICE,TYPE', 'device'], timeout=3, text=True)
    return {line.rpartition(':')[0] for line in lines.splitlines()
            if line.rpartition(':')[2] in ('wifi', 'ethernet')}


def local_networks():
    interfaces = lan_interfaces()
    data = subprocess.check_output(['ip', '-j', '-4', 'addr', 'show', 'up'], timeout=3)
    return {d['ifname']: [ipaddress.IPv4Interface(f"{a['local']}/{a['prefixlen']}")
                          for a in d['addr_info'] if a['scope'] == 'global']
            for d in json.loads(data) if d['ifname'] in interfaces}


def hint(data, source, records, networks, now):
    if len(data) > 240:
        return False
    try:
        header, key, value = data.decode('utf8').split(' ', 2)
        sender = ipaddress.IPv4Address(source)
    except ValueError:
        return False
    tablet = records.get(key)
    if header != 'SDD1' or tablet is None or sender.is_multicast or sender.is_loopback:
        return False
    if not any(sender in n.network and sender not in
               (n.ip, n.network.broadcast_address, n.network.network_address) for n in networks):
        return False
    changed = not tablet.address or tablet.address != source or not tablet.model
    tablet.address, tablet.seen = source, now
    tablet.model = tablet.model or name_hint(value)
    return changed


class Discovery:
    def __init__(self):
        self.candidates = {}
        self.sockets = {}

    def configure(self, networks):
        for name in list(self.sockets):
            if not networks.get(name):
                self.sockets.pop(name).close()
        for name, addresses in networks.items():
            if not addresses or name in self.sockets:
                continue
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            try:
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, name.encode() + b'\0')
                sock.setblocking(False)
                sock.bind(('', PORT))
                self.sockets[name] = sock
            except OSError:
                sock.close()
                logging.warning('Discovery unavailable on %s', name)

    def close(self):
        self.configure({})

    def poll(self, tablets, networks):
        now = time.monotonic()
        self.candidates = {ip: item for ip, item in self.candidates.items() if now - item[1] < 3}
        changed = False
        for tablet in tablets.values():
            changed |= tablet.expire(now)
        for interface, sock in self.sockets.items():
            local = networks.get(interface, [])
            for _ in range(32):
                try:
                    data, (source, _) = sock.recvfrom(241)
                except OSError:
                    break
                label = pairing_hint(data, source, local)
                if label and (source in self.candidates or len(self.candidates) < 32):
                    self.candidates[source] = (label, now)
                changed |= hint(data, source, tablets, local, now)
        return changed


def pairing_hint(data, source, networks):
    """Public, ephemeral hints. No advertised value is a trusted identity."""
    if not data.startswith(b'SDPAIR1 ') or len(data) > 180:
        return None
    try:
        sender = ipaddress.IPv4Address(source)
        label = name_hint(data[8:].decode('utf8'))
    except ValueError:
        return None
    if label and any(sender in n.network and sender not in
                     (n.ip, n.network.broadcast_address, n.network.network_address) for n in networks):
        return label
    return None
