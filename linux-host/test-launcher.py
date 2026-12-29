import runpy
import json
import lan
import usb_pairing
import os
from pathlib import Path
import stat
import tempfile
from unittest.mock import patch
import subprocess
import unittest
m = runpy.run_path('second-display.py')
class LocalAddress(unittest.TestCase):
    def test_direct_networks(self):
        for name, host, tablet in [
            ('wlan0', '172.23.20.9', '172.23.26.8'),
            ('eth0', '192.168.1.9', '192.168.1.8'),
            ('wlan0', '192.168.43.22', '192.168.43.1'),
            ('wlan0', '10.42.0.1', '10.42.0.12'),
        ]:
            data = [{'ifname': name, 'addr_info': [{'local': host, 'prefixlen': 20 if host.startswith('172.23.') else 24}]}]
            with self.subTest(host=host), patch('lan.subprocess.check_output', return_value=json.dumps(data)):
                self.assertEqual(lan.local_route(tablet), (name, host))
                for invalid in (host, 'invalid', '127.0.0.1', '0.0.0.0', '224.0.0.1', '192.0.2.1'):
                    with self.assertRaises(usb_pairing.PairingFailure):
                        lan.local_route(invalid)


class Discovery(unittest.TestCase):
    def test_gateway(self):
        def run(args):
            name = str(args[0])
            if name.endswith('usb-tether-probe'): return 'present interface="usb0" ip-interface="usb0" nm-state=100 usb="/sys/usb" address=192.168.42.2/24\n'
            if name.endswith('receiver-discover'): raise subprocess.CalledProcessError(1,args)
            return '192.168.42.1\n'
        self.assertEqual(m['discover'](run), ('usb0','192.168.42.1',47990))
    def test_mdns(self):
        def run(args):
            if str(args[0]).endswith('usb-tether-probe'): return 'present interface="usb0" ip-interface="usb0" nm-state=100 usb="/sys/usb" address=192.168.42.2/24\n'
            return 'source=mdns interface=usb0 ifindex=2 address=192.168.42.1 port=47990 name="Tablet" txtvers=1 proto=2\n'
        self.assertEqual(m['discover'](run), ('usb0','192.168.42.1',47990))
    def test_no_usb(self):
        with self.assertRaises(RuntimeError): m['discover'](lambda _: 'No USB-backed NetworkManager interfaces')
    def test_multiple_usb(self):
        with self.assertRaises(RuntimeError): m['discover'](lambda _: 'present ip-interface=usb0 nm-state=100 address=192.168.42.2\npresent ip-interface=usb1 nm-state=100 address=192.168.43.2')
class CursorCompatibility(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.profile = Path(self.directory.name) / '.profile'
        self.environment = patch.dict(os.environ, {}, clear=True)
        self.environment.start()
        self.addCleanup(self.environment.stop)

    def test_enable_undo_preserves_bytes_and_mode(self):
        original = b'# existing config\nexport EXAMPLE=1'
        self.profile.write_bytes(original)
        self.profile.chmod(0o640)
        self.assertEqual(m['cursor_state'](self.profile), 'available')
        self.assertEqual(self.profile.read_bytes(), original)
        self.assertTrue(m['set_cursor_fix'](self.profile, True))
        self.assertEqual(m['cursor_state'](self.profile), 'managed')
        self.assertEqual(self.profile.read_bytes(), original + m['CURSOR_BLOCK'])
        self.assertFalse(m['set_cursor_fix'](self.profile, True))
        self.assertEqual(stat.S_IMODE(self.profile.stat().st_mode), 0o640)
        self.assertTrue(m['set_cursor_fix'](self.profile, False))
        self.assertEqual(self.profile.read_bytes(), original)
        self.assertFalse(m['set_cursor_fix'](self.profile, False))

    def test_missing_profile_created_only_on_enable(self):
        self.assertEqual(m['cursor_state'](self.profile), 'available')
        self.assertFalse(self.profile.exists())
        self.assertFalse(m['set_cursor_fix'](self.profile, False))
        self.assertFalse(self.profile.exists())
        self.assertTrue(m['set_cursor_fix'](self.profile, True))
        self.assertEqual(stat.S_IMODE(self.profile.stat().st_mode), 0o600)
        self.assertTrue(m['set_cursor_fix'](self.profile, False))
        self.assertEqual(self.profile.read_bytes(), b'')

    def test_manual_setting_not_changed(self):
        for data in (b'export MUTTER_DEBUG_DISABLE_HW_CURSORS=1\n',
                     b'export MUTTER_DEBUG_DISABLE_HW_CURSORS=0\n',
                     m['CURSOR_BEGIN'] + b'\n',
                     m['CURSOR_BLOCK'] * 2):
            with self.subTest(data=data):
                self.profile.write_bytes(data)
                self.assertEqual(m['cursor_state'](self.profile), 'external')
                for enable in (True, False):
                    with self.assertRaises(ValueError):
                        m['set_cursor_fix'](self.profile, enable)
                self.assertEqual(self.profile.read_bytes(), data)

    def test_environment_setting_not_overridden(self):
        os.environ['MUTTER_DEBUG_DISABLE_HW_CURSORS'] = '1'
        self.assertEqual(m['cursor_state'](self.profile), 'external')
        with self.assertRaises(ValueError):
            m['set_cursor_fix'](self.profile, True)
        self.assertFalse(self.profile.exists())

    def test_undo_preserves_later_user_changes(self):
        self.profile.write_bytes(b'# initial\n')
        m['set_cursor_fix'](self.profile, True)
        with self.profile.open('ab') as f:
            f.write(b'export OTHER=2\n')
        m['set_cursor_fix'](self.profile, False)
        self.assertEqual(self.profile.read_bytes(), b'# initial\nexport OTHER=2\n')

    def test_symlink_not_modified(self):
        target = self.profile.parent / 'dotfiles'
        target.write_bytes(b'untouched')
        self.profile.symlink_to(target)
        with self.assertRaises(ValueError):
            m['set_cursor_fix'](self.profile, True)
        self.assertEqual(target.read_bytes(), b'untouched')
        self.assertTrue(self.profile.is_symlink())

    def test_gnome_wayland_detection(self):
        os.environ.update(XDG_CURRENT_DESKTOP='ubuntu:GNOME', XDG_SESSION_TYPE='wayland')
        self.assertTrue(m['gnome_wayland']())
        os.environ['XDG_SESSION_TYPE'] = 'x11'
        self.assertFalse(m['gnome_wayland']())
        os.environ.update(XDG_CURRENT_DESKTOP='KDE', XDG_SESSION_TYPE='wayland')
        self.assertFalse(m['gnome_wayland']())

if __name__ == '__main__': unittest.main()
