#!/usr/bin/python3
"""Run from the project checkout on the GNOME Wayland host with one authorized USB tablet."""
import contextlib
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / 'linux-host'
PACKAGE = 'dev.display.probe.usbcheck'
CASES = ['Cancel pairing', 'Pairing expiry', 'Linux first', 'Pairing success', 'Forget',
         'USB streaming', 'Tablet Stop', 'Monitor removed after Stop', 'Reconnect',
         'Monitor removed after Disconnect']
LAN_ONLY = '--lan-only' in sys.argv
HOTSPOT = '--host-hotspot' in sys.argv
WIRELESS = '--wireless-pair' in sys.argv
if WIRELESS:
    CASES = ['Pairing closed', 'Pairing expiry', 'Manual address', 'Tablet mismatch',
             'Computer mismatch', 'Wireless discovery', 'Pairing success', 'Forget']
if LAN_ONLY:
    PACKAGE = 'dev.display.probe'
    CASES = []
CASES += ['Pause and Resume', 'Discovery', 'Saved address', 'Wrong address', 'LAN Cancel', 'LAN streaming', 'LAN network loss (simulated)',
          'LAN reconnect', 'LAN monitor removal']
if not LAN_ONLY:
    CASES.append('Forgotten tablet')
if HOTSPOT:
    CASES.append('Linux hotspot route')
logs = Path(tempfile.mkdtemp(prefix='second-display-gui-'))
results = {}
app = None
installed = False


def report(name, outcome='PASS', detail=''):
    results[name] = outcome
    print(outcome, name, detail, file=sys.__stdout__, flush=True)


def run(*args, timeout=15):
    result = subprocess.run(args, text=True, capture_output=True, timeout=timeout)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or result.stdout.strip() or str(args[0]))
    return result.stdout


def adb(*args, timeout=15):
    return run('adb', *args, timeout=timeout)


def setup(work):
    global installed, app, GLib, Gtk
    import gi
    gi.require_version('Gtk', '4.0')
    from gi.repository import GLib, Gtk
    adb('get-state')
    if not LAN_ONLY and PACKAGE in adb('shell', 'pm', 'list', 'packages', PACKAGE):
        raise RuntimeError('Previous test package still installed. Remove Second Display USB Check and retry.')
    os.environ['SECOND_DISPLAY_BIN'] = str(HOST / 'build')
    sys.path.insert(0, str(HOST))
    launcher = runpy.run_path(str(HOST / 'second-display.py'), run_name='usbcheck')
    # Check that the normal host can identify exactly one active USB tether.
    run('cmake', '-S', HOST, '-B', HOST / 'build', timeout=90)
    print(run('cmake', '--build', HOST / 'build', '--parallel', timeout=180))
    if not LAN_ONLY:
        if WIRELESS:
            if 'rndis0' in adb('shell', 'ip', '-br', '-4', 'addr'):
                raise RuntimeError('Disable USB tethering for the wireless pairing test')
        else:
            launcher['discover'](mdns=False)
        source = ROOT / 'android-client'
        shutil.copytree(source / 'src/main/java', work / 'src/main/java')
        manifest = (source / 'src/main/AndroidManifest.xml').read_text()
        manifest = manifest.replace('package="dev.display.probe"', f'package="{PACKAGE}"')
        manifest = manifest.replace('android:name=".', 'android:name="dev.display.probe.')
        manifest = manifest.replace('android:label="Second Display"', 'android:label="Second Display USB Check"')
        (work / 'src/main/AndroidManifest.xml').write_text(manifest)
        assets = work / 'src/main/assets'
        assets.mkdir()
        shutil.copytree(source / 'src/main/assets/display', assets / 'display')
        fixture = source / 'src/main/assets/target.mp4'
        if fixture.exists():
            shutil.copy(fixture, assets)
        shutil.copy(source / 'generate-fixture.sh', work)
        shutil.copy(source / 'build-debug.sh', work)
        os.environ.setdefault('ANDROID_HOME', str(Path.home() / 'Android/Sdk'))
        os.environ.setdefault('JAVA_HOME', '/usr/lib/jvm/java-17-openjdk-amd64')
        os.environ['PATH'] = os.environ['JAVA_HOME'] + '/bin:' + os.environ['PATH']
        if 'GRADLE_HOME' in os.environ:
            lib = Path(os.environ['GRADLE_HOME']) / 'lib'
        else:
            lib = next(Path.home().glob('.gradle/wrapper/dists/gradle-8.13-bin/*/gradle-8.13/lib'), None)
            if not lib:
                raise RuntimeError('Set GRADLE_HOME to Gradle 8.13')
        os.environ['PROBE_KOTLIN_LIB'] = str(lib)
        print(run('bash', work / 'build-debug.sh', timeout=180))
        print(adb('install', '--no-incremental', work / 'build/probe/tablet-probe.apk', timeout=120))
        installed = True
    adb('shell', 'am', 'start', '-W', '-n', PACKAGE + '/dev.display.probe.Launcher')
    # Isolate trust records, retaining the normal desktop Secret Service and GTK settings.
    if not LAN_ONLY:
        os.environ['XDG_DATA_HOME'] = str(work / 'trust')
    app = launcher['create_app']()
    app.set_application_id('dev.seconddisp.UsbCheck')
    app.register(None)
    app.activate()
    app.window.set_title('Second Display USB Check')
    app.reconnect.set_active(False)
    wait(lambda: button('Connection help' if LAN_ONLY else 'Pair new device'), 15)


def pump():
    context = GLib.MainContext.default()
    while context.pending():
        context.iteration(False)


def wait(predicate, seconds=12):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        pump()
        result = predicate()
        if result:
            return result
        time.sleep(0.1)
    raise TimeoutError('Timed out. Linux status: ' + app.status.get_text())


def pause(seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        pump()
        time.sleep(0.05)


def ui():
    path = '/data/local/tmp/second-display-usbcheck.xml'
    adb('shell', 'uiautomator', 'dump', path)
    tree = ET.fromstring(adb('exec-out', 'cat', path))
    nodes = [n.attrib for n in tree.iter('node') if n.get('package') == PACKAGE]
    if not nodes:
        raise RuntimeError('Unlock the tablet and keep Second Display USB Check in the foreground.')
    print('Tablet', [node['text'] for node in nodes if node.get('text')], flush=True)
    return nodes


def button(label, nodes=None):
    return next((n for n in (ui() if nodes is None else nodes)
                 if label.casefold() in (n['text'].casefold(), n.get('content-desc', '').casefold()) and n['enabled'] == 'true'), None)


def tap(label, nodes=None):
    node = button(label, nodes)
    if not node:
        raise RuntimeError('Tablet button unavailable: ' + label)
    x, y, right, bottom = map(int, re.findall(r'\d+', node['bounds']))
    adb('shell', 'input', 'tap', str((x + right) // 2), str((y + bottom) // 2))


def click(widget):
    if not widget.get_sensitive():
        raise RuntimeError('Disabled GTK button: ' + widget.get_label())
    widget.emit('clicked')
    pump()


def response(dialog, label):
    # Walk the real Adw response area so disabled buttons stay disabled.
    def find(widget):
        if isinstance(widget, Gtk.Button) and widget.get_label() == label:
            return widget
        child = widget.get_first_child()
        while child:
            found = find(child)
            if found:
                return found
            child = child.get_next_sibling()
    target = find(dialog)
    if not target:
        raise RuntimeError('Missing dialog button: ' + label)
    click(target)


def fingerprints(nodes):
    text = '\n'.join(n['text'] for n in nodes)
    groups = r'((?:[A-F0-9]{4}\s+){15}[A-F0-9]{4})'
    match = re.search(r'Computer\s+' + groups + r'\s+Tablet\s+' + groups, text)
    if not match:
        raise ValueError('Missing full comparison codes')
    values = tuple(''.join(value.split()) for value in match.groups())
    if values[0] == values[1]:
        raise ValueError('Duplicate fingerprints')
    return values


def pairing():
    global case
    if WIRELESS:
        wireless_pairing()
    else:
        cable_pairing()
    after_pairing()


def cable_pairing():
    global case
    for case in CASES[:3]:
        print('Testing', case, '— leave both apps untouched', file=sys.__stdout__, flush=True)
        click(app.pair_button)
        click(app.usb_pair)
        pause(1.5)
        if not app.status.get_text().startswith('Waiting for tablet') or app.pair_dialog:
            raise RuntimeError('Linux did not wait for the tablet')
        tap('Pair new device')
        wait(lambda: app.pair_dialog)
        nodes = ui()
        tablet = fingerprints(nodes)
        linux = tuple(''.join(label.get_text().split()) for label in app.codes)
        if tablet != linux:
            raise RuntimeError('Full fingerprints differ. Refusing approval.')
        if case == 'Linux first':
            report(case)
            case = 'Pairing success'
            tap('Both match', nodes)
            response(app.pair_dialog, 'Both match')
            wait(lambda: app.forget_button.get_sensitive())
            wait(lambda: button('Connection help'))
            report(case)
            break
        if case == 'Cancel pairing':
            tap('Cancel', nodes)
        else:
            print('Waiting for the real 45-second expiry…', file=sys.__stdout__, flush=True)
        wait(lambda: app.pairing is None, 50)
        if case == 'Pairing expiry' and 'timed out' not in app.status.get_text():
            raise RuntimeError(app.status.get_text())
        if case == 'Pairing expiry':
            wait(lambda: button('Close'))
            tap('Close')
        if app.forget_button.get_sensitive() or not button('Pair new device'):
            raise RuntimeError('Unexpected saved pairing or pending approval')
        report(case)



def wireless_pairing():
    global case
    case = 'Pairing closed'
    def listening():
        return adb('shell', 'ss', '-ltn')
    if any(port in listening() for port in (':47993 ', ':47994 ')):
        raise RuntimeError('Unexpected pairing or video listener')
    report(case)
    case = 'Pairing expiry'
    tap('Pair new device')
    wait(lambda: ':47993 ' in listening())
    wait(lambda: ':47993 ' not in listening(), 50)
    tap('Close')
    report(case)
    ip = re.search(r'inet ([0-9.]+)/', adb('shell','ip','-4','addr','show','wlan0'))[1]
    for case in ('Tablet mismatch', 'Computer mismatch', 'Pairing success'):
        click(app.pair_button)
        tap('Pair new device')
        if case == 'Tablet mismatch':
            app.pair_address.set_text(ip)
            click(app.manual_pair)
        else:
            wait(lambda: ip in app.nearby)
            click(app.nearby[ip])
        wait(lambda: app.pair_dialog)
        nodes = ui()
        if fingerprints(nodes) != tuple(''.join(label.get_text().split()) for label in app.codes):
            raise RuntimeError('Different full fingerprints')
        if any(port in listening() for port in (':47993 ', ':47994 ')):
            raise RuntimeError('Listener still open during comparison')
        attempt = app.pairing
        if attempt.approved.is_set():
            raise RuntimeError('Unexpected approval before comparison')
        if case == 'Pairing success':
            report('Wireless discovery')
            tap('Both match', nodes)
            response(app.pair_dialog, 'Both match')
            wait(lambda: app.forget_button.get_sensitive())
            wait(lambda: button('Connection help'))
        else:
            if case == 'Tablet mismatch':
                report('Manual address')
                tap("They don't match", nodes)
            else:
                response(app.pair_dialog, "They don't match")
                wait(lambda: button('Close'))
                tap('Close')
            wait(lambda: app.pairing is None)
            if attempt.approved.is_set() or app.tablets or not button('Pair new device'):
                raise RuntimeError('Unexpected saved pairing')
        report(case)


def after_pairing():
    global case
    try:
        lan_checks()
    except Exception as error:
        traceback.print_exc()
        report(case, 'FAIL', str(error))
        if app.busy:
            app.stop_session()
            wait(lambda: not app.busy)
        adb('shell', 'am', 'start', '-W', '-n', PACKAGE + '/dev.display.probe.Launcher')
        pause(2)
    case = 'Forget'
    click(app.forget_button)
    response(app.forget_dialog, 'Forget')
    tap('More options')
    tap('Forget computer…')
    tap('Forget')
    tap('Resume')
    if app.forget_button.get_sensitive() or not button('Pair new device'):
        raise RuntimeError('Forget did not clear both pairings')
    report(case)
    case = 'Forgotten tablet'
    if app.tablets or app.options.get_visible() or virtual():
        raise RuntimeError('Wireless device is still selectable')
    try:
        sockets = adb('shell', 'ss', '-ltn')
        if ':47994 ' in sockets:
            raise AssertionError('A wireless listener is open after Forget')
        if not WIRELESS and ':47990 ' not in sockets:
            raise RuntimeError('Android did not expose listening sockets')
    except RuntimeError as error:
        report(case, 'SKIPPED', str(error))
    else:
        report(case)


def hotspot_route(addresses):
    # Match the tablet's Wi-Fi address to a local access point, even while
    # tethering is active. Never treat an ordinary router run as hotspot proof.
    wifi = adb('shell', 'ip', '-4', 'addr', 'show', 'wlan0')
    for ip in addresses:
        if f'inet {ip}/' not in wifi:
            continue
        route = json.loads(run('ip', '-j', '-4', 'route', 'get', ip))[0]
        iface = route['dev']
        profile = run('nmcli', '-g', 'GENERAL.CON-UUID', 'device', 'show', iface).strip()
        mode = run('nmcli', '-g', '802-11-wireless.mode', 'connection', 'show', profile).strip()
        if mode == 'ap' and 'gateway' not in route:
            return ip, iface, route['prefsrc']
    raise RuntimeError('Connect the tablet to the Linux hotspot and try again.')


def presented_frames():
    """Most recent presentation time on the app's video layer, when supported."""
    times = []
    try:
        for layer in adb('shell', 'dumpsys', 'SurfaceFlinger', '--list').splitlines():
            if not layer.startswith(f'SurfaceView[{PACKAGE}/') or '(BLAST)' not in layer:
                continue
            output = adb('shell', 'dumpsys SurfaceFlinger --latency ' + shlex.quote(layer))
            for line in output.splitlines():
                fields = line.split()
                if len(fields) == 3 and fields[1].isdigit():
                    timestamp = int(fields[1])
                    if 0 < timestamp < 2**63 - 1:
                        times.append(timestamp)
    except (RuntimeError, subprocess.TimeoutExpired):
        return None
    return max(times, default=0)


def lan_checks():
    global case
    case = 'Pause and Resume'
    tap('Pause')
    wait(lambda: button('Resume'))
    wait(lambda: not any(t.address for t in app.tablets.values()))
    tap('Resume')
    wait(lambda: button('Connection help'))
    report(case)
    case = 'Discovery'
    tap('Connection help')
    nodes = ui()
    addresses = re.findall(r'\b(?:\d{1,3}\.){3}\d{1,3}\b', ' '.join(n['text'] for n in nodes))
    tap('Close', nodes)
    if not addresses:
        raise RuntimeError('No local tablet address')
    if HOTSPOT:
        case = 'Linux hotspot route'
        ip, iface, source = hotspot_route(addresses)
        addresses = [ip]
        case = 'Discovery'
    def discovered():
        return next((t for t in app.tablets.values() if t.address in addresses and t.model), None)
    try:
        tablet = wait(discovered, 9)
        report(case, detail=tablet.name)
    except TimeoutError:
        report(case, 'SKIPPED', 'No local broadcast received. Testing address fallback.')
        if len(app.tablets) != 1:
            raise RuntimeError('Cannot select among multiple saved devices without a discovery match')
        tablet = next(iter(app.tablets.values()))
    ip = tablet.address if tablet.address in addresses else addresses[0]
    print(run('ip', 'route', 'get', ip))
    click(app.device_buttons[tablet.key])
    case = 'Wrong address'
    click(app.address_button)
    app.address.set_text('999.0.0.1')
    if app.address_dialog.get_response_enabled('extend') or not app.address_note.get_text():
        raise RuntimeError('Invalid address was accepted')
    app.address.set_text('127.0.0.1')
    response(app.address_dialog, 'Extend')
    wait(lambda: not app.busy)
    if 'address' not in app.status.get_text() or virtual():
        raise RuntimeError(app.status.get_text())
    report(case)
    case = 'LAN Cancel'
    click(app.address_button)
    app.address.set_text(ip)
    response(app.address_dialog, 'Extend')
    click(app.connect_button)
    wait(lambda: not app.busy)
    if 'cancelled' not in app.status.get_text() or virtual():
        raise RuntimeError(app.status.get_text())
    report(case)
    for attempt in range(2):
        case = 'LAN reconnect' if attempt else 'LAN streaming'
        pause(2)
        prior_frame = presented_frames()
        print('Approve GNOME sharing for', case, file=sys.__stdout__, flush=True)
        if not attempt and tablet.address != ip:
            click(app.address_button)
            app.address.set_text(ip)
            response(app.address_dialog, 'Extend')
        else:
            click(app.connect_button)
        wait(lambda: app.connected or not app.busy, 110)
        pause(3)
        if not app.busy or not virtual() or tablet.last != ip:
            raise RuntimeError(app.status.get_text())
        latest_frame = presented_frames()
        print('Tablet video presentation timestamps before/after', prior_frame, latest_frame)
        if latest_frame and prior_frame is not None and latest_frame <= prior_frame:
            raise RuntimeError('No new tablet video frame was presented')
        if HOTSPOT:
            connections = run('ss', '-4ntH', 'state', 'established', 'dport', '=', ':47994')
            print(connections)
            # iproute2 includes %interface for sockets bound with SO_BINDTODEVICE.
            if not any(len(fields) >= 4 and fields[-2].rsplit(':', 1)[0] in (source, f'{source}%{iface}')
                       and fields[-1] == f'{ip}:47994'
                       for fields in map(str.split, connections.splitlines())):
                raise RuntimeError('No established wireless video socket on the hotspot')
            if not attempt:
                report('Linux hotspot route', detail=f'{iface} {source} → {ip}')
        report(case)
        if attempt:
            case = 'LAN monitor removal'
            click(app.connect_button)
        else:
            case = 'LAN network loss (simulated)'
            adb('shell', 'am', 'force-stop', PACKAGE)
        wait(lambda: not app.busy)
        wait(lambda: not virtual())
        report(case)
        if not attempt:
            case = 'Saved address'
            click(app.address_button)
            if app.address.get_text() != ip:
                raise RuntimeError('Missing last verified address')
            response(app.address_dialog, 'Cancel')
            report(case)
            adb('shell', 'am', 'start', '-W', '-n', PACKAGE + '/dev.display.probe.Launcher')
            wait(lambda: button('Connection help'))
    pause(2)


def virtual():
    state = run('gdctl', 'show')
    print(state, flush=True)
    return 'Virtual remote monitor' in state


def stream():
    global case
    if virtual():
        raise RuntimeError('A virtual monitor already exists. Close other sessions before testing.')
    for attempt in range(2):
        case = 'Reconnect' if attempt else 'USB streaming'
        if attempt:
            tap('Resume')
        wait(lambda: 'usb' in app.device_buttons)
        click(app.device_buttons['usb'])
        pause(1)
        print('Approve the GNOME display request when prompted.', file=sys.__stdout__, flush=True)
        click(app.connect_button)
        wait(lambda: app.connected or not app.busy, 100)
        if not app.busy:
            raise RuntimeError(app.status.get_text())
        pause(3)
        if not virtual() or not app.process or app.process.poll() is not None:
            raise RuntimeError('Stream or virtual monitor missing')
        report(case)
        if not attempt:
            case = 'Tablet Stop'
            size = adb('shell', 'wm', 'size')
            width, height = map(int, re.findall(r'(\d+)x(\d+)', size)[-1])
            adb('shell', 'input', 'tap', str(max(width, height)//2), str(min(width, height)//2))
            tap('Stop')
            wait(lambda: not app.busy)
            report(case)
            case = 'Monitor removed after Stop'
        else:
            case = 'Monitor removed after Disconnect'
            click(app.connect_button)
            wait(lambda: not app.busy)
        wait(lambda: not virtual())
        report(case)


def main():
    global case
    print('Logs', logs, flush=True)
    with tempfile.TemporaryDirectory() as directory, (logs / 'run.log').open('w', buffering=1) as output, \
            contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
        case = 'Setup'
        try:
            setup(Path(directory))
            if LAN_ONLY:
                lan_checks()
                return 0
            try:
                pairing()
            except Exception as error:
                traceback.print_exc()
                report(case, 'FAIL', str(error))
                if app.pairing:
                    app.cancel_pairing()
                    wait(lambda: app.pairing is None)
                adb('shell', 'am', 'force-stop', PACKAGE)
                adb('shell', 'am', 'start', '-W', '-n', PACKAGE + '/dev.display.probe.Launcher')
                wait(lambda: button('Pause'))
            if not WIRELESS:
                case = 'USB streaming'
                stream()
        except Exception as error:
            traceback.print_exc()
            report(case, 'FAIL', str(error))
            if installed:
                with contextlib.suppress(Exception):
                    print(adb('logcat', '-d', '-t', '300', '-s', 'SecondDisplayPairing', 'AndroidRuntime'))
        finally:
            for name in CASES:
                if name not in results:
                    report(name, 'SKIPPED', 'prerequisite failed')
            report('Physical unplug', 'SKIPPED', 'requires cable removal')
            if app:
                if app.pairing:
                    app.cancel_pairing()
                if app.busy:
                    app.stop_session()
                    with contextlib.suppress(Exception):
                        wait(lambda: not app.busy)
                app.window.close()
            if installed:
                try:
                    adb('shell', 'rm', '-f', '/data/local/tmp/second-display-usbcheck.xml')
                    adb('uninstall', PACKAGE, timeout=60)
                except Exception as error:
                    report('Cleanup', 'FAIL', str(error))
    return int('FAIL' in results.values())


if __name__ == '__main__':
    sys.exit(main())
