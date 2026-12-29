"""Offline checks for untrusted discovery hints and per-tablet identity selection."""
import ipaddress
import os
from pathlib import Path
import runpy
import socket
import ssl
import tempfile
import threading
import unittest
from unittest.mock import patch

import devices
import lan
import usb_pairing


class DeviceTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        env = patch.dict(os.environ, {'XDG_DATA_HOME': tmp.name})
        env.start()
        self.addCleanup(env.stop)
        self.key = devices.add(b'paired')
        self.records = devices.saved()
        self.tablet = self.records[self.key]
        self.networks = [ipaddress.IPv4Interface('192.168.42.8/24')]
        self.packet = f'SDD1 {self.key} Studio tablet'.encode()

    def hint(self, packet, ip='192.168.42.15'):
        return devices.hint(packet, ip, self.records, self.networks, 1)

    def test_pairing_hints_are_local_and_separate(self):
        packet = b'SDPAIR1 Studio tablet'
        self.assertEqual(devices.pairing_hint(packet, '192.168.42.15', self.networks), 'Studio tablet')
        for source in ['192.168.42.8', '192.168.43.2', '192.168.42.255']:
            self.assertIsNone(devices.pairing_hint(packet, source, self.networks))
        self.assertFalse(self.hint(packet))
        self.assertIsNone(devices.pairing_hint(self.packet, '192.168.42.15', self.networks))
        self.assertFalse(self.tablet.address)

    def test_wifi_and_ethernet_only(self):
        with patch('devices.subprocess.check_output', return_value='ap0:wifi\neth0:ethernet\nwwan0:gsm\ntun0:tun\nwg0:wireguard\n'):
            self.assertEqual(devices.lan_interfaces(), {'ap0','eth0'})

    def test_malformed_or_unknown(self):
        for data in [self.packet[:63], self.packet + b'\xff', self.packet + b'x'*241,
                     self.packet.replace(b'SDD1', b'SDD2'), b'SDD1 ' + b'0'*64 + b' Fake']:
            self.assertFalse(self.hint(data))
        for source in ['192.168.42.255', '192.168.42.8', '192.168.42.0', '224.0.0.1', '192.168.43.2']:
            self.assertFalse(self.hint(self.packet, source))
        self.assertFalse(self.tablet.address)

    def test_name_and_expiry(self):
        self.assertTrue(self.hint(self.packet + b'\n\x00'))
        self.assertEqual(self.tablet.name, 'Studio tablet')
        self.assertEqual(self.tablet.last, '')
        self.assertTrue(self.tablet.expire(1 + devices.TTL))
        self.assertEqual(self.tablet.address, '')

    def test_legacy_and_multiple(self):
        usb_pairing.save_peer(b'legacy')
        usb_pairing.peer_path().with_name('last-ip').write_text('192.168.42.11')
        self.tablet.remember('192.168.42.15', 'Test')
        with self.assertRaises(FileExistsError):
            devices.add(b'legacy')
        records = devices.saved()
        self.assertEqual(len(records), 2)
        self.assertEqual(records[self.key].last, '192.168.42.15')
        records[self.key].forget()
        self.assertEqual(next(iter(devices.saved().values())).last, '192.168.42.11')
        self.assertFalse(devices.hint(self.packet, '192.168.42.15', devices.saved(), self.networks, 2))

    def test_missing_or_replaced_pin(self):
        self.tablet.path.write_bytes(b'different')
        with self.assertRaises(usb_pairing.PairingFailure):
            lan.start(None, '192.168.42.15', None, None, self.tablet)
        self.tablet.forget()
        with self.assertRaises(usb_pairing.PairingFailure):
            lan.start(None, '192.168.42.15', None, None, self.tablet)

    def test_impostor_hint_rejected_by_native_sender(self):
        host = Path(__file__).resolve().parent
        identity = runpy.run_path(str(host / 'test-pairing.py'))['new_identity']
        pin, _, _ = identity('Tablet')
        _, client, _ = identity('Computer')
        _, impostor, _ = identity('Tablet')
        key = devices.add(pin)
        records = devices.saved()
        self.assertTrue(devices.hint(f'SDD1 {key} Test'.encode(), '192.168.42.15', records, self.networks, 2))
        tablet = records[key]
        pem = self.root / 'impostor.pem'
        pem.write_bytes(impostor)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(pem)
        # Redirect only the test's network route and desktop keyring to local fixtures.
        # The real sender receives the actual selected pin through the normal descriptor path.
        with socket.socket() as server:
            server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            server.bind(('127.0.0.1', 0))
            server.listen()
            server.settimeout(5)
            connect = socket.socket.connect

            def redirect(sock, target):
                self.assertEqual(target, (tablet.address, 47994))
                connect(sock, server.getsockname())

            with patch.object(socket.socket, 'connect', redirect), \
                    patch.object(lan, 'local_route', return_value=('lo', '127.0.0.1')), \
                    patch.object(usb_pairing, 'identity', return_value=(None, client)):
                proc = lan.start(host / 'build/host-probe', tablet.address, threading.Event(), None, tablet)
            with proc, server.accept()[0] as peer:
                peer.settimeout(5)
                with self.assertRaises(ssl.SSLError):
                    context.wrap_socket(peer, server_side=True)
                output, _ = proc.communicate(timeout=5)
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn('certificate verify failed', output)
                self.assertNotIn('Authenticated LAN receiver', output)
                self.assertFalse(tablet.last)


if __name__ == '__main__':
    unittest.main()
