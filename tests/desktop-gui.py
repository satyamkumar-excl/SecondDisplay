#!/usr/bin/python3
"""Exercise real libadwaita controls locally, with temporary records and no tablet."""
import os
from pathlib import Path
import runpy
import sys
import tempfile
import time
from unittest.mock import patch

HOST = Path(__file__).resolve().parents[1] / 'linux-host'
sys.path.insert(0, str(HOST))
import devices
import usb_pairing
from gi.repository import GLib


def pump(seconds=0.2):
    context = GLib.MainContext.default()
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        while context.pending():
            context.iteration(False)
        time.sleep(.01)


def click(widget):
    assert widget.get_sensitive()
    widget.emit('clicked')
    pump()


def response(dialog, text):
    def find(widget):
        if getattr(widget, 'get_label', lambda: None)() == text and hasattr(widget, 'set_label') and hasattr(widget, 'get_has_frame'):
            return widget
        child = widget.get_first_child()
        while child:
            match = find(child)
            if match:
                return match
            child = child.get_next_sibling()
    widget = find(dialog)
    assert widget is not None, text
    click(widget)


def checks():
    os.environ['SECOND_DISPLAY_BIN'] = str(HOST / 'build')
    app = runpy.run_path(str(HOST / 'second-display.py'), run_name='desktop_check')['create_app']()
    app.set_application_id('dev.seconddisp.DesktopCheck')
    app.register(None)
    app.activate()
    try:
        pump(.5)
        assert app.window.get_visible() and app.connect_button.get_label() == 'Pair new device'
        assert not app.options.get_visible()
        print('PASS Empty state')
        for _ in range(2):
            click(app.preferences_button)
            assert app.prefs.get_visible()
            app.prefs.close()
            pump()
        print('PASS Preferences')
        # Synthetic dialog content. Never approve a pairing.
        app.pairing = attempt = usb_pairing.UsbPairing()
        from gi.repository import Gio
        app.pairing_cancellable = Gio.Cancellable()
        app.wait_for_approval(False)
        pump()
        app.show_fingerprints(attempt, usb_pairing.fingerprint(b'linux'), usb_pairing.fingerprint(b'android'))
        pump()
        assert [label.get_text().replace(' ', '').replace('\n', '') for label in app.codes] == [
            devices.identifier(key).upper() for key in [b'linux', b'android']]
        response(app.pair_dialog, 'Cancel')
        assert attempt.cancelled.is_set()
        app.pairing_finished(attempt, 'Pairing cancelled.', None)
        print('PASS Both full codes and cancellation (synthetic fingerprints)')
        usb_pairing.save_peer(b'old tablet')
        first = devices.identifier(b'old tablet')
        second = devices.add(b'new tablet')
        app.tablets = devices.saved()
        app.wired = True
        app.select(first)
        click(app.device_buttons['usb'])
        assert app.selected == 'usb' and not app.options.get_visible()
        click(app.device_buttons[second])
        assert app.options.get_visible()
        print('PASS Cable and per-tablet selection (simulated devices)')
        click(app.address_button)
        app.address.set_text('999.0.0.1')
        assert not app.address_dialog.get_response_enabled('extend')
        app.address.set_text('192.168.1.3')
        assert app.address_dialog.get_response_enabled('extend')
        response(app.address_dialog, 'Cancel')
        print('PASS Address validation and Cancel')
        tablet = app.tablets[second]
        tablet.remember('192.168.1.22', 'My tablet')
        with patch.object(app, 'start_session') as start:
            click(app.connect_button)
            start.assert_called_once_with('192.168.1.22')
            tablet.address, tablet.seen = '192.168.1.30', time.monotonic()
            app.render()
            click(app.connect_button)
            start.assert_called_with('192.168.1.30')
        click(app.address_button)
        assert app.address.get_text() == '192.168.1.22'
        response(app.address_dialog, 'Cancel')
        print('PASS Extend prefers discovery and falls back to saved address (simulated transport)')
        click(app.forget_button)
        response(app.forget_dialog, 'Cancel')
        assert len(devices.saved()) == 2
        click(app.forget_button)
        response(app.forget_dialog, 'Forget')
        assert list(devices.saved()) == [first] and not tablet.address_file.exists()
        print('PASS Forget confirmation and isolation')
    finally:
        app.window.close()
        pump()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as storage:
        os.environ['XDG_DATA_HOME'] = storage
        checks()
