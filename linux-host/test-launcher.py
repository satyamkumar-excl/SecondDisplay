import runpy
import subprocess
import unittest
m = runpy.run_path('second-display.py')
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
if __name__ == '__main__': unittest.main()
