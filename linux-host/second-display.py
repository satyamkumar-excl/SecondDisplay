#!/usr/bin/python3
"""GTK launcher; the existing native host retains USB and protocol enforcement."""
import ipaddress
import os
from pathlib import Path
import shlex
import subprocess
import threading

PORT = 47990
BIN = Path(os.environ.get('SECOND_DISPLAY_BIN', Path(__file__).resolve().parent))

def command(args, timeout=12):
    return subprocess.run([str(x) for x in args], capture_output=True, text=True, timeout=timeout, check=True).stdout

def discover(run=command):
    # Only trust interfaces identified by the existing NetworkManager/sysfs probe.
    candidates = {}
    for line in run([BIN/'usb-tether-probe']).splitlines():
        if not line.startswith('present '):
            continue
        fields = dict(x.split('=', 1) for x in shlex.split(line)[1:] if '=' in x)
        if fields.get('nm-state') == '100' and fields.get('addresses') != 'none':
            addresses = [x.split('=', 1)[1] for x in shlex.split(line) if x.startswith('address=')]
            candidates.setdefault(fields['ip-interface'], []).extend(addresses)
    if len(candidates) != 1:
        raise RuntimeError('Enable USB tethering on one tablet; exactly one connected USB network is required.')
    iface = next(iter(candidates))
    try:
        text = run([BIN/'receiver-discover', '--stream', '--interface', iface])
        fields = dict(x.split('=', 1) for x in shlex.split(text.strip()) if '=' in x)
        if fields.get('interface') == iface and fields.get('proto') == '2' and int(fields['port']) == PORT:
            return iface, fields['address'], PORT
    except (subprocess.SubprocessError, ValueError, KeyError):
        pass
    # Android tethering normally provides its own USB IPv4 as DHCP gateway.
    gateway = run(['nmcli', '-g', 'IP4.GATEWAY', 'device', 'show', iface]).strip()
    try:
        addr = ipaddress.IPv4Address(gateway)
        local = [ipaddress.ip_interface(x) for x in candidates[iface]]
        if addr.is_unspecified or addr.is_loopback or addr.is_multicast or not any(
                item.version == 4 and addr in item.network and addr not in (item.ip, item.network.network_address, item.network.broadcast_address)
                for item in local):
            raise ValueError()
    except ValueError:
        raise RuntimeError('USB tethering has no usable IPv4 gateway; check tethering and retry.') from None
    return iface, str(addr), PORT

def main():
    import gi
    gi.require_version('Gtk', '4.0')
    from gi.repository import Gtk, GLib
    class App(Gtk.Application):
        def __init__(self):
            super().__init__(application_id='dev.seconddisp.Host')
            self.process = None
            self.cancel = threading.Event()
            self.busy = False
        def do_activate(self):
            if self.get_active_window():
                self.get_active_window().present(); return
            self.window = Gtk.ApplicationWindow(application=self, title='Second Display')
            self.window.set_default_size(440, 300)
            box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14)
            for side in ('top','bottom','start','end'): getattr(box, 'set_margin_'+side)(24)
            title = Gtk.Label(label='Second Display'); title.add_css_class('title-1'); box.append(title)
            box.append(Gtk.Label(label='USB extended display · 2000 × 1200 · 60 Hz'))
            self.status = Gtk.Label(label='Enable USB tethering and open Second Display on the tablet.', wrap=True)
            box.append(self.status)
            self.connect_button = Gtk.Button(label='Connect'); self.connect_button.add_css_class('suggested-action'); box.append(self.connect_button)
            self.disconnect = Gtk.Button(label='Disconnect', sensitive=False); box.append(self.disconnect)
            self.connect_button.connect('clicked', self.start_session)
            self.disconnect.connect('clicked', lambda *_: self.stop_session())
            self.reconnect = Gtk.CheckButton(label='Retry after an unexpected disconnect', active=True)
            box.append(self.reconnect)
            self.window.connect('close-request', self.close_window)
            self.window.set_child(box); self.window.present()
        def update(self, message):
            self.status.set_text(message); return False
        def start_session(self, *_):
            if self.busy: return
            self.busy = True; self.cancel.clear(); self.connect_button.set_sensitive(False); self.disconnect.set_sensitive(True)
            self.retry_enabled = self.reconnect.get_active()
            self.reconnect.set_sensitive(False)
            self.update('Finding tablet over USB…')
            threading.Thread(target=self.session, daemon=True).start()
        def session(self):
            message = 'Disconnected.'
            retries = 0
            had_connection = False
            try:
                while not self.cancel.is_set():
                    try:
                        iface, address, port = discover()
                        if self.cancel.is_set(): break
                        GLib.idle_add(self.update, 'USB endpoint found. Approve the GNOME display request if prompted.')
                        self.process = subprocess.Popen([str(BIN/'host-probe'), 'virtual-stream', iface, address, str(port), '--continuous', '--low-latency'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
                        if self.cancel.is_set(): self.process.terminate()
                        last = ''
                        with self.process.stdout as output:
                            for line in output:
                                last = line.strip() or last
                                if 'Receiver accepted' in line:
                                    had_connection = True
                                    GLib.idle_add(self.update, 'Connected — move a window onto the extended display.')
                                print(line, end='', flush=True)
                        code = self.process.wait()
                        if not code or code in (3, 130): break
                        message = 'Connection ended. Check USB tethering and tap Connect again.\n'+last[:250]
                    except Exception as e:
                        message = str(e) or 'Connection failed.'
                    finally:
                        self.process = None
                    if self.cancel.is_set() or not self.retry_enabled or not had_connection or retries >= 3: break
                    # Bounded retries; don't reopen portal indefinitely or retry a denied request.
                    retries += 1
                    GLib.idle_add(self.update, f'Connection lost. Retrying ({retries}/3)…')
                    if self.cancel.wait(5): break
            finally:
                GLib.idle_add(self.finished, 'Disconnected.' if self.cancel.is_set() else message)
        def finished(self, message):
            self.busy = False; self.update(message); self.connect_button.set_sensitive(True); self.disconnect.set_sensitive(False); self.reconnect.set_sensitive(True)
            if getattr(self, 'closing', False): self.window.destroy()
            return False
        def stop_session(self):
            self.cancel.set(); self.update('Disconnecting…'); self.disconnect.set_sensitive(False)
            process = self.process
            if process and process.poll() is None:
                try: process.terminate()
                except ProcessLookupError: pass
        def close_window(self, *_):
            if not self.busy: return False
            self.closing = True; self.stop_session(); return True
    return App().run(None)

if __name__ == '__main__':
    main()
