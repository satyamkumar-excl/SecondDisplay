#!/usr/bin/python3
"""GTK launcher; the existing native host retains USB and protocol enforcement."""
import ipaddress
import logging
import os
from pathlib import Path
import shlex
import stat
import tempfile
import subprocess
import threading

PORT = 47990
BIN = Path(os.environ.get('SECOND_DISPLAY_BIN', Path(__file__).resolve().parent))

def command(args, timeout=12):
    return subprocess.run([str(x) for x in args], capture_output=True, text=True, timeout=timeout, check=True).stdout

def discover(run=command, *, mdns=True):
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
    if mdns:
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


# Use the same per-user login file as the verified Ubuntu workaround. Only
# remove the exact block we own, never a setting added by the user.
CURSOR_VAR = b'MUTTER_DEBUG_DISABLE_HW_CURSORS'
CURSOR_BEGIN = b'# >>> SecondDisplay cursor compatibility >>>'
CURSOR_END = b'# <<< SecondDisplay cursor compatibility <<<'
CURSOR_BLOCK = (b'\n' + CURSOR_BEGIN + b'\nexport ' + CURSOR_VAR +
                b'=1\n' + CURSOR_END + b'\n')


def read_profile(path):
    if path.is_symlink():
        raise ValueError('Your login profile is a symbolic link; SecondDisplay will not modify it.')
    try:
        info = path.stat()
    except FileNotFoundError:
        return b'', None
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid()
            or info.st_nlink != 1):
        raise ValueError('Your login profile is not a regular, privately owned file.')
    return path.read_bytes(), info


def profile_cursor_state(data):
    if data.count(CURSOR_BLOCK) == 1:
        other = data.replace(CURSOR_BLOCK, b'', 1)
        if CURSOR_VAR not in other and CURSOR_BEGIN not in other and CURSOR_END not in other:
            return 'managed'
    if any(marker in data for marker in (CURSOR_VAR, CURSOR_BEGIN, CURSOR_END)):
        return 'external'
    return 'available'


def cursor_state(path):
    data, _ = read_profile(path)
    state = profile_cursor_state(data)
    if state == 'available' and CURSOR_VAR.decode() in os.environ:
        return 'external'
    return state


def set_cursor_fix(path, enable):
    original, info = read_profile(path)
    state = profile_cursor_state(original)
    if enable and state == 'managed':
        return False
    if not enable and state == 'available':
        return False
    if state == 'external':
        raise ValueError('A cursor setting already exists outside SecondDisplay. It will not be changed.')
    if enable and CURSOR_VAR.decode() in os.environ:
        raise ValueError('A cursor setting already exists outside SecondDisplay.')
    updated = original + CURSOR_BLOCK if enable else original.replace(CURSOR_BLOCK, b'', 1)
    # Atomic replacement preserves other text and existing file permissions.
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix='.second-display-profile-', delete=False) as f:
        temp = Path(f.name)
        try:
            f.write(updated)
            f.flush()
            os.fchmod(f.fileno(), stat.S_IMODE(info.st_mode) if info else 0o600)
            os.fsync(f.fileno())
            current, current_info = read_profile(path)
            if current != original or (current_info is None) != (info is None) or (
                    info and current_info and
                    (info.st_ino, info.st_dev, info.st_mtime_ns, info.st_mode) !=
                    (current_info.st_ino, current_info.st_dev, current_info.st_mtime_ns, current_info.st_mode)):
                raise ValueError('Your login profile changed. Please try again.')
            os.replace(temp, path)
        finally:
            temp.unlink(missing_ok=True)
    return True


def gnome_wayland():
    desktops = os.environ.get('XDG_CURRENT_DESKTOP', '').lower().split(':')
    return 'gnome' in desktops and os.environ.get('XDG_SESSION_TYPE') == 'wayland'


def create_app():
    import gi
    gi.require_version('Gtk', '4.0')
    gi.require_version('Adw', '1')
    from gi.repository import Adw, Gio, Gtk, GLib, Gdk, Pango, GdkPixbuf
    import usb_pairing
    import lan
    import devices
    import time

    root = Path(__file__).resolve().parent
    art = root / 'display'
    if not art.exists():
        art = root.parent / 'android-client/src/main/assets/display'

    def column(spacing=0, **kwargs):
        return Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=spacing, **kwargs)

    def margin(widget, horizontal, vertical):
        widget.set_margin_start(horizontal)
        widget.set_margin_end(horizontal)
        widget.set_margin_top(vertical)
        widget.set_margin_bottom(vertical)
        return widget

    def button(text, callback, style='flat'):
        widget = Gtk.Button(label=text)
        widget.add_css_class(style)
        widget.connect('clicked', callback)
        return widget

    def menu(icon, title, *items):
        popup = Gtk.Popover()
        box = column(2)
        for item in items:
            item.set_halign(Gtk.Align.FILL)
            item.connect('clicked', lambda *_: popup.popdown())
            box.append(item)
        popup.set_child(box)
        toggle = Gtk.MenuButton(icon_name=icon, popover=popup, tooltip_text=title)
        toggle.add_css_class('flat')
        return toggle

    class App(Adw.Application):
        def __init__(self):
            super().__init__(application_id='dev.seconddisp.Host')
            self.process = None
            self.cancel = threading.Event()
            self.busy = self.connected = self.closing = False
            self.pairing = self.pair_dialog = self.wait_dialog = None
            self.wired = False
            self.networks = {}
            self.probing = False
            self.note = ''
            self.tablets = devices.saved()
            self.selected = next(iter(self.tablets), None)
            self.search_until = time.monotonic() + 4

        def do_activate(self):
            if self.get_active_window():
                self.get_active_window().present()
                return
            self.window = Adw.ApplicationWindow(application=self, title='Second Display')
            self.window.set_default_size(760, 490)
            css = Gtk.CssProvider()
            css.load_from_data(b"""
                .device-list { background: alpha(currentColor, 0.045); }
                .device { padding: 11px 12px; border-radius: 11px; }
                .chosen { background: alpha(#33b79a, 0.20); }
                .primary { background: #00766c; color: white; }
                .primary:hover { background: #00675e; }
                .primary:disabled { opacity: 0.55; }
                .good { color: #199769; }
                .pair { color: #168f80; font-weight: bold; }
                .code { font-family: monospace; font-size: 11pt; }
            """)
            Gtk.StyleContext.add_provider_for_display(Gdk.Display.get_default(), css, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
            split = Gtk.Box()
            sidebar = column(width_request=244, hexpand=False)
            sidebar.add_css_class('device-list')
            split.append(sidebar)
            split.append(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))
            handle = Gtk.WindowHandle()
            header = Gtk.Box(height_request=46)
            title = Gtk.Label(label='Second Display', hexpand=True, xalign=0)
            title.add_css_class('heading')
            header.append(margin(title, 16, 0))
            self.preferences_button = button('Preferences', self.preferences)
            header.append(margin(menu('open-menu-symbolic', 'Main menu', self.preferences_button), 8, 5))
            handle.set_child(header)
            sidebar.append(handle)
            self.rows = column(4)
            scroll = Gtk.ScrolledWindow(vexpand=True, hscrollbar_policy=Gtk.PolicyType.NEVER)
            scroll.set_child(margin(self.rows, 10, 12))
            sidebar.append(scroll)
            sidebar.append(margin(Gtk.Separator(), 14, 0))
            self.pair_button = button('＋  Pair new device', self.start_pairing)
            self.pair_button.add_css_class('pair')
            sidebar.append(margin(self.pair_button, 10, 14))
            right = column(hexpand=True)
            split.append(right)
            header = Adw.HeaderBar(show_start_title_buttons=False)
            header.set_title_widget(Gtk.Label())
            header.add_css_class('flat')
            self.address_button = button('Enter address…', self.enter_address)
            self.forget_button = button('Forget tablet…', self.forget_tablet)
            self.forget_button.add_css_class('error')
            self.options = menu('view-more-symbolic', 'Tablet options', self.address_button, self.forget_button)
            header.pack_end(self.options)
            right.append(header)
            center = column(14, valign=Gtk.Align.CENTER, vexpand=True)
            right.append(margin(center, 18, 0))
            center.set_margin_bottom(60)
            self.hero = Gtk.Picture(halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER)
            self.hero.set_size_request(300, 155)
            self.hero.set_margin_bottom(12)
            self.hero.set_content_fit(Gtk.ContentFit.CONTAIN)
            self.hero_name = None
            illustration = Gtk.Box(halign=Gtk.Align.CENTER)
            illustration.append(self.hero)
            center.append(illustration)
            self.title = Gtk.Label(ellipsize=Pango.EllipsizeMode.END, max_width_chars=24)
            self.title.add_css_class('title-1')
            center.append(self.title)
            self.status = Gtk.Label(wrap=True, justify=Gtk.Justification.CENTER, max_width_chars=44)
            self.status.add_css_class('dim-label')
            center.append(self.status)
            self.connect_button = button('Extend', self.action, 'pill')
            self.connect_button.set_halign(Gtk.Align.CENTER)
            self.connect_button.set_size_request(160, 44)
            self.connect_button.set_margin_top(18)
            center.append(self.connect_button)
            self.reconnect = Gtk.Switch(active=True, valign=Gtk.Align.CENTER)
            self.cursor_profile = Path.home() / '.profile'
            self.toasts = Adw.ToastOverlay()
            self.toasts.set_child(split)
            self.window.set_content(self.toasts)
            self.window.connect('close-request', self.close_window)
            self.discovery = devices.Discovery()
            self.render()
            self.window.present()
            self.probe()
            GLib.timeout_add_seconds(4, self.probe)
            GLib.timeout_add(400, self.poll)

        def probe(self):
            if self.closing:
                return False
            if self.probing or self.busy:
                return True
            self.probing = True
            def work():
                try:
                    networks = devices.local_networks()
                except (OSError, ValueError, subprocess.SubprocessError):
                    networks = {}
                try:
                    discover(mdns=False)
                    wired = True
                except (RuntimeError, OSError, subprocess.SubprocessError):
                    wired = False
                GLib.idle_add(self.probed, wired, networks)
            threading.Thread(target=work, daemon=True).start()
            return True

        def probed(self, wired, networks):
            self.probing = False
            self.networks = networks
            if not self.closing:
                self.discovery.configure(networks)
            if self.closing or self.busy or wired == self.wired:
                return False
            self.wired = wired
            if not wired and self.selected == 'usb':
                self.selected = next(iter(self.tablets), None)
                self.note = ''
            self.render()
            return False

        def poll(self):
            if self.closing:
                return False
            changed = self.discovery.poll(self.tablets, self.networks)
            if self.search_until and time.monotonic() >= self.search_until:
                self.search_until = 0
                changed = True
            if changed and not self.busy:
                self.render()
            return True

        def select(self, key):
            if self.busy or self.pairing:
                return
            self.selected = key
            self.note = ''
            self.render()

        def render(self):
            while self.rows.get_first_child():
                self.rows.remove(self.rows.get_first_child())
            self.device_buttons = {}
            def heading(text):
                label = Gtk.Label(label=text, xalign=0)
                label.add_css_class('heading')
                label.add_css_class('dim-label')
                self.rows.append(margin(label, 8, 9))
            def row(key, title, available):
                selected = self.selected == key
                item = button('', lambda *_: self.select(key))
                item.add_css_class('device')
                if selected:
                    item.add_css_class('chosen')
                content = Gtk.Box(spacing=12)
                if key == 'usb':
                    icon = Gtk.Image(icon_name='drive-removable-media-symbolic', pixel_size=28)
                else:
                    icon = Gtk.Image.new_from_file(str(art / 'mini.png'))
                    icon.set_pixel_size(37)
                content.append(icon)
                text = column(3)
                label = Gtk.Label(label=title, xalign=0, max_width_chars=18, ellipsize=Pango.EllipsizeMode.END)
                label.add_css_class('heading')
                text.append(label)
                caption = 'Available' if available else ('Looking…' if self.search_until else 'Not found')
                if selected and self.busy:
                    caption = 'In use' if self.connected else 'Connecting…'
                line = Gtk.Box(spacing=6)
                dot = Gtk.Label(label='●')
                dot.add_css_class('good' if available else 'dim-label')
                line.append(dot)
                line.append(Gtk.Label(label=caption))
                line.add_css_class('caption')
                text.append(line)
                content.append(text)
                item.set_child(content)
                item.set_tooltip_text(title)
                item.set_sensitive(not self.busy)
                self.rows.append(item)
                self.device_buttons[key] = item
            heading('Paired devices')
            if not self.tablets:
                self.rows.append(margin(Gtk.Label(label='No paired devices yet.', xalign=0), 8, 6))
            for key, tablet in self.tablets.items():
                name = tablet.name
                if sum(t.name == name for t in self.tablets.values()) > 1:
                    name += ' · ' + key[:5].upper()
                row(key, name, bool(tablet.address))
            if self.wired:
                heading('Wired')
                row('usb', 'USB cable', True)
            current = self.tablets.get(self.selected)
            self.options.set_visible(current is not None)
            self.address_button.set_sensitive(not self.busy)
            self.forget_button.set_sensitive(current is not None and not self.pairing)
            self.pair_button.set_sensitive(not self.busy and not self.pairing)
            self.reconnect.set_sensitive(not self.busy)
            self.connect_button.set_sensitive(not self.pairing and not (self.busy and self.cancel.is_set()))
            action = 'Extend'
            picture = 'tablet'
            if current:
                title = current.name
                message = 'Ready to extend'
                if not current.address:
                    picture = 'away'
                    message = ('Looking for your tablet…' if self.search_until else
                               'Not found. Try the last address or enter a new one.' if current.last else
                               'Open Second Display on the tablet or enter its address.')
            elif self.selected == 'usb':
                title = 'USB cable'
                message = 'This cable connection is unencrypted.'
            else:
                picture = 'pair'
                action = 'Pair new device'
                title = 'Pair your first tablet'
                message = 'Pair over Wi-Fi or use a USB cable.'
            if self.busy:
                action = 'Disconnect' if self.connected else 'Cancel'
                if self.connected:
                    picture = 'active'
                self.connect_button.remove_css_class('primary')
            else:
                self.connect_button.add_css_class('primary')
            if picture != self.hero_name:
                self.hero_name = picture
                texture = Gdk.Texture.new_for_pixbuf(GdkPixbuf.Pixbuf.new_from_file_at_scale(
                    str(art / (picture + '.png')), 300, 155, True))
                self.hero.set_paintable(texture)
            self.title.set_text(title)
            self.connect_button.set_label(action)
            self.status.set_text(self.note or message)

        def preferences(self, *_):
            dialog = Adw.Window(transient_for=self.window, modal=True, title='Preferences',
                                default_width=450, default_height=325)
            box = column(16)
            box.append(Adw.HeaderBar())
            group = Adw.PreferencesGroup(title='Cable')
            row = Adw.ActionRow(title='Reconnect automatically', subtitle='Try again if the cable disconnects.')
            row.add_suffix(self.reconnect)
            row.set_activatable_widget(self.reconnect)
            group.add(row)
            box.append(margin(group, 24, 0))
            if gnome_wayland():
                group = Adw.PreferencesGroup(title='Pointer')
                self.cursor_note = Gtk.Label(wrap=True, xalign=0)
                self.cursor_button = button('', self.confirm_cursor_fix, 'raised')
                self.refresh_cursor_fix()
                group.add(self.cursor_note)
                group.add(margin(self.cursor_button, 0, 10))
                box.append(margin(group, 24, 0))
            dialog.set_content(box)
            def closed(*_):
                row.remove(self.reconnect)
                return False
            dialog.connect('close-request', closed)
            self.prefs = dialog
            dialog.present()

        def enter_address(self, *_):
            if self.busy or self.selected not in self.tablets:
                return
            tablet = self.tablets[self.selected]
            self.address_dialog = dialog = Adw.MessageDialog(
                transient_for=self.window, heading='Enter tablet address',
                body='Open Connection help on the tablet to find its current address.')
            field = column(8)
            self.address = Gtk.Entry(text=tablet.last, placeholder_text='Tablet address', activates_default=True)
            field.append(self.address)
            self.address_note = Gtk.Label(label='Last used address' if tablet.last else '', wrap=True)
            field.append(self.address_note)
            dialog.set_extra_child(field)
            dialog.add_response('cancel', 'Cancel')
            dialog.add_response('extend', 'Extend')
            dialog.set_default_response('extend')
            dialog.set_close_response('cancel')
            dialog.set_response_appearance('extend', Adw.ResponseAppearance.SUGGESTED)
            def validate(*_):
                try:
                    ipaddress.IPv4Address(self.address.get_text().strip())
                    valid = True
                except ValueError:
                    valid = False
                dialog.set_response_enabled('extend', valid)
                self.address_note.set_text('Enter four numbers from 0 to 255, separated by dots.'
                    if not valid and self.address.get_text() else
                    'Last used address' if valid and self.address.get_text() == tablet.last else '')
            self.address.connect('changed', validate)
            validate()
            def response(_, result):
                if result == 'extend' and self.selected == tablet.key:
                    self.start_session(self.address.get_text().strip())
            dialog.connect('response', response)
            dialog.present()

        def forget_tablet(self, *_):
            tablet = self.tablets.get(self.selected)
            if not tablet:
                return
            self.forget_dialog = dialog = Adw.MessageDialog(
                transient_for=self.window, heading=f'Forget {tablet.name}?',
                body='This ends sharing. To connect wirelessly again, pair again.')
            dialog.add_response('cancel', 'Cancel')
            dialog.add_response('forget', 'Forget')
            dialog.set_response_appearance('forget', Adw.ResponseAppearance.DESTRUCTIVE)
            dialog.set_close_response('cancel')
            def response(_, result):
                if result != 'forget':
                    return
                if self.busy:
                    self.stop_session()
                try:
                    tablet.forget()
                except OSError:
                    self.update('Could not forget the tablet. Check your file permissions.')
                    return
                self.tablets.pop(tablet.key, None)
                self.selected = next(iter(self.tablets), None)
                self.note = ''
                self.render()
                self.toasts.add_toast(Adw.Toast(title='Tablet forgotten'))
            dialog.connect('response', response)
            dialog.present()

        def start_pairing(self, *_):
            if self.busy or self.pairing:
                return
            dialog = self.picker = Adw.MessageDialog(transient_for=self.window,
                heading='Pair new device', body='Tap Pair new device on your tablet. Choose it below or enter its address.')
            box = column(8)
            self.nearby = {}
            rows = column(4)
            scroll = Gtk.ScrolledWindow(min_content_height=90)
            scroll.set_child(rows)
            box.append(scroll)
            self.pair_address = Gtk.Entry(placeholder_text='Tablet address')
            box.append(self.pair_address)
            self.manual_pair = button('Pair by address', lambda *_: choose(self.pair_address.get_text().strip()), 'raised')
            box.append(self.manual_pair)
            note = Gtk.Label(wrap=True)
            box.append(note)
            self.usb_pair = button('Pair by USB', lambda *_: choose(None), 'raised')
            box.append(self.usb_pair)
            dialog.set_extra_child(box)
            dialog.add_response('cancel', 'Cancel')
            dialog.set_close_response('cancel')

            def choose(ip):
                if ip is not None:
                    try:
                        ipaddress.IPv4Address(ip)
                    except ValueError:
                        note.set_text('Enter the address shown on the tablet.')
                        return
                dialog.destroy()
                self.begin_pairing(ip)

            def refresh():
                if not dialog.get_visible():
                    return False
                for ip in list(self.nearby):
                    if ip not in self.discovery.candidates:
                        rows.remove(self.nearby.pop(ip))
                for ip, (name, _) in self.discovery.candidates.items():
                    if ip not in self.nearby:
                        item = button(f'{name}  ·  {ip}', lambda _, target=ip: choose(target), 'raised')
                        rows.append(item)
                        self.nearby[ip] = item
                return True
            dialog.present()
            refresh()
            GLib.timeout_add(300, refresh)

        def begin_pairing(self, target):
            if self.busy or self.pairing:
                return
            pairing = usb_pairing.UsbPairing()
            self.pairing = pairing
            self.pairing_cancellable = cancellable = Gio.Cancellable()
            self.render()
            self.update('Waiting for tablet…')
            self.wait_for_approval(False)
            def work():
                stage = 'usb'
                key = None
                def save(der):
                    nonlocal key
                    key = devices.add(der)
                try:
                    if target is None:
                        interface, address, _ = discover(mdns=False)
                    else:
                        stage = 'network'
                        interface, source = lan.local_route(target)
                        if interface not in devices.lan_interfaces():
                            raise ValueError()
                        address = target
                    stage = 'keyring'
                    der, credentials = usb_pairing.identity(cancellable)
                    stage = 'pairing'
                    pairing.run(interface, address, der, credentials,
                                lambda linux, tablet: GLib.idle_add(self.show_fingerprints, pairing, linux, tablet),
                                save=save, source=source if target else None)
                    if target and key:
                        try:
                            devices.saved()[key].remember(target, '')
                        except OSError:
                            logging.warning('Could not save verified pairing address')
                    message = 'Tablet paired' 
                except Exception as error:
                    if pairing.cancelled.is_set():
                        message = 'Pairing cancelled.'
                    elif stage == 'network':
                        message = 'Check the tablet address and join the same network.'
                    elif stage == 'usb':
                        message = 'Connect one tablet by cable and turn on USB tethering. Then try again.'
                    elif stage == 'keyring':
                        message = 'Unlock the desktop keyring and try pairing again.'
                    else:
                        logging.warning('Pairing failed', exc_info=True)
                        message = usb_pairing.user_error(error)
                GLib.idle_add(self.pairing_finished, pairing, message, key)
            threading.Thread(target=work, daemon=True, name='usb-pairing').start()

        def countdown(self, dialog, label):
            def tick():
                if dialog not in (self.wait_dialog, self.pair_dialog):
                    return False
                remaining = max(0, int(self.pairing.deadline - time.monotonic() + 0.99))
                label.set_text(f'Pairing ends in {remaining} seconds')
                return True
            tick()
            GLib.timeout_add_seconds(1, tick)

        def wait_for_approval(self, approved):
            self.wait_dialog = dialog = Adw.MessageDialog(
                transient_for=self.window, heading='Waiting for approval' if approved else 'Pair new device',
                body='Confirm both codes on your tablet.' if approved else
                     'Tap Pair new device on the tablet.\n\nWaiting for tablet…')
            label = Gtk.Label()
            dialog.set_extra_child(label)
            self.countdown(dialog, label)
            dialog.add_response('cancel', 'Cancel')
            dialog.set_close_response('cancel')
            dialog.connect('response', lambda d, _: self.cancel_pairing() if d is self.wait_dialog else None)
            dialog.present()

        def show_fingerprints(self, pairing, linux, tablet):
            if self.pairing is not pairing or pairing.cancelled.is_set():
                return False
            self.wait_dialog.destroy()
            self.wait_dialog = None
            self.pair_dialog = dialog = Adw.MessageDialog(
                transient_for=self.window, heading='Do both codes match?',
                body='Compare every group on both screens.\nIf anything differs, cancel pairing.')
            box = column(10)
            self.codes = []
            for name, code in [('Computer', linux), ('Tablet', tablet)]:
                card = column(5)
                card.add_css_class('card')
                title = Gtk.Label(label=name, xalign=0)
                title.add_css_class('heading')
                card.append(margin(title, 14, 6))
                digits = code.replace(':', '')
                text = '\n'.join(' '.join(digits[i:i+4] for i in range(k,k+32,4)) for k in (0,32))
                label = Gtk.Label(label=text)
                label.add_css_class('code')
                self.codes.append(label)
                card.append(margin(label, 14, 8))
                box.append(card)
            label = Gtk.Label()
            box.append(label)
            self.countdown(dialog, label)
            dialog.set_extra_child(box)
            dialog.add_response('cancel', 'Cancel')
            dialog.add_response('mismatch', "They don't match")
            dialog.set_response_appearance('mismatch', Adw.ResponseAppearance.DESTRUCTIVE)
            dialog.add_response('approve', 'Both match')
            dialog.set_close_response('cancel')
            dialog.set_response_appearance('approve', Adw.ResponseAppearance.SUGGESTED)
            def response(current, result):
                if self.pair_dialog is not current:
                    return
                self.pair_dialog = None
                if result == 'approve':
                    pairing.approved.set()
                    self.wait_for_approval(True)
                else:
                    self.cancel_pairing()
            dialog.connect('response', response)
            dialog.present()
            return False

        def dismiss_pairing(self):
            for dialog in [self.pair_dialog, self.wait_dialog]:
                if dialog:
                    dialog.destroy()
            self.pair_dialog = self.wait_dialog = None

        def cancel_pairing(self):
            self.pairing_cancellable.cancel()
            self.pairing.cancel()
            self.dismiss_pairing()

        def pairing_finished(self, pairing, message, key):
            if self.pairing is not pairing:
                return False
            self.dismiss_pairing()
            self.pairing = None
            if self.closing:
                return False
            if key:
                self.tablets[key] = devices.saved()[key]
                self.selected = key
                self.search_until = time.monotonic() + 4
                self.note = ''
                self.toasts.add_toast(Adw.Toast(title=message))
            else:
                self.note = message
            self.render()
            return False

        def refresh_cursor_fix(self, message=None):
            if not hasattr(self, 'cursor_button'):
                return
            try:
                state = cursor_state(self.cursor_profile)
                self.cursor_button.set_label('Undo software pointer' if state == 'managed'
                                             else 'Enable software pointer')
                self.cursor_button.set_sensitive(not self.busy and state != 'external')
                explanations = {
                    'available': 'Try a software pointer if the pointer freezes.',
                    'managed': 'Cursor compatibility configured. Sign out and back in after changes.',
                    'external': 'Cursor setting configured outside SecondDisplay; left unchanged.',
                }
                self.cursor_note.set_text(message or explanations[state])
            except (OSError, ValueError) as e:
                self.cursor_button.set_sensitive(False)
                self.cursor_note.set_text(f'Cursor setting unavailable: {e}')

        def confirm_cursor_fix(self, *_):
            if self.busy:
                return
            try:
                state = cursor_state(self.cursor_profile)
            except (OSError, ValueError):
                self.refresh_cursor_fix()
                return
            if state == 'external':
                self.refresh_cursor_fix()
                return
            enable = state == 'available'
            dialog = Gtk.MessageDialog(
                transient_for=self.prefs, modal=True,
                buttons=Gtk.ButtonsType.OK_CANCEL,
                text='Enable cursor compatibility?' if enable else 'Undo cursor compatibility?',
                secondary_text=(
                    'This changes your GNOME login configuration for all displays, not just the tablet. '
                    'Software cursors may increase compositor workload. Save your work and sign out and back in '
                    'after applying. SecondDisplay will not restart your session automatically.'
                    if enable else
                    'This removes only the setting added by SecondDisplay. Save your work and sign out and back in '
                    'for the change to take effect.'))
            dialog.set_default_response(Gtk.ResponseType.CANCEL)

            def response(d, result):
                d.destroy()
                if result != Gtk.ResponseType.OK or self.busy:
                    return
                try:
                    set_cursor_fix(self.cursor_profile, enable)
                    self.refresh_cursor_fix('Saved. Sign out and back in to apply the change.')
                except (OSError, ValueError) as e:
                    self.refresh_cursor_fix(f'Could not change cursor compatibility: {e}')

            dialog.connect('response', response)
            dialog.present()

        def update(self, message):
            self.note = message
            self.status.set_text(message)
            return False

        def action(self, *_):
            if self.busy:
                self.stop_session()
            elif self.selected is None:
                self.start_pairing()
            elif self.selected == 'usb':
                self.start_session(None)
            else:
                tablet = self.tablets[self.selected]
                address = tablet.address or tablet.last
                if address:
                    self.start_session(address)
                else:
                    self.enter_address()

        def start_session(self, address):
            if self.busy or self.pairing:
                return
            self.target = self.tablets.get(self.selected)
            if (address is None and self.selected != 'usb') or (address is not None and not self.target):
                return
            self.lan_ip = address
            self.model = self.target.model if self.target and self.target.address == address else ''
            self.busy = True
            self.cancel.clear()
            self.session_cancel = Gio.Cancellable()
            self.retry_enabled = address is None and self.reconnect.get_active()
            self.note = 'Finding tablet…' if address is None else 'Checking your tablet…'
            self.render()
            threading.Thread(target=self.session, daemon=True).start()

        def verified(self):
            if not self.cancel.is_set() and self.target.key in self.tablets:
                try:
                    self.target.remember(self.lan_ip, self.model)
                except OSError:
                    logging.warning('Could not remember tablet address')
                self.update('Tablet verified. Allow screen sharing if asked.')
            return False

        def connection_state(self, connected, message):
            if not self.cancel.is_set():
                self.connected = connected
                self.note = message
                self.render()
            return False
        def session(self):
            message = 'Disconnected.'
            retries = 0
            had_connection = False
            try:
                while not self.cancel.is_set():
                    try:
                        authenticated = False
                        if self.lan_ip is not None:
                            self.process = lan.start(BIN/'host-probe', self.lan_ip, self.cancel, self.session_cancel, self.target)
                        else:
                            iface, address, port = discover()
                            if self.cancel.is_set(): break
                            GLib.idle_add(self.update, 'Allow screen sharing if asked.')
                            self.process = subprocess.Popen([str(BIN/'host-probe'), 'virtual-stream', iface, address, str(port), '--continuous', '--low-latency'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
                        if self.cancel.is_set(): self.process.terminate()
                        with self.process.stdout as output:
                            for line in output:
                                if line.startswith('Authenticated LAN receiver'):
                                    authenticated = True
                                    GLib.idle_add(self.verified)
                                if 'Receiver accepted' in line:
                                    had_connection = True
                                    GLib.idle_add(self.connection_state, True, 'Your desktop is extended')
                                print(line, end='', flush=True)
                        code = self.process.wait()
                        if code == 3:
                            message = 'Screen sharing cancelled.'
                            break
                        if not code or code == 130: break
                        if self.lan_ip is not None:
                            message = ('Network connection lost. Check the tablet and reconnect.' if authenticated else
                                       'Tablet not recognized. Check the address and pairing.')
                            break
                        message = 'Connection ended. Check the cable and try again.'
                    except Exception as e:
                        if self.lan_ip is not None and not isinstance(e, usb_pairing.PairingFailure):
                            logging.warning('LAN connection failed', exc_info=True)
                            message = 'Could not reach the tablet. Open Second Display and check its address.'
                        else:
                            message = str(e) or 'Connection failed.'
                    finally:
                        self.process = None
                    if self.cancel.is_set() or not self.retry_enabled or not had_connection or retries >= 3: break
                    # Bounded retries; don't reopen portal indefinitely or retry a denied request.
                    retries += 1
                    GLib.idle_add(self.connection_state, False, f'Connection lost. Retrying ({retries}/3)…')
                    if self.cancel.wait(5): break
            finally:
                if self.cancel.is_set():
                    message = 'Disconnected.' if had_connection else 'Connection cancelled.'
                GLib.idle_add(self.finished, message)

        def finished(self, message):
            self.busy = self.connected = False
            if self.closing:
                self.window.destroy()
                return False
            self.note = '' if message == 'Disconnected.' else message
            self.render()
            return False

        def stop_session(self):
            self.session_cancel.cancel()
            self.cancel.set(); self.update('Disconnecting…'); self.connect_button.set_sensitive(False)
            process = self.process
            if process and process.poll() is None:
                try: process.terminate()
                except ProcessLookupError: pass
        def close_window(self, *_):
            self.closing = True
            self.discovery.close()
            if self.pairing:
                self.cancel_pairing()
            if not self.busy: return False
            self.closing = True; self.stop_session(); return True
    return App()

if __name__ == '__main__':
    create_app().run(None)
