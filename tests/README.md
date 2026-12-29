# USB GUI checks

On the GNOME Wayland host, connect one unlocked, ADB-authorized tablet with USB tethering enabled. Close other display sessions. From the project root run:

```sh
./tests/usb-gui.py
```

Keep the tablet unlocked and the test app in front. Let the harness operate the buttons. Approve the normal GNOME display requests when they appear. The expiry case deliberately waits for 45 seconds. The test uses the project build dependencies, ADB, UI Automator, gdctl, GTK4, libadwaita, Secret Service, and the host's Python cryptography package. It looks for JDK 17, the Android SDK in ~/Android/Sdk and Gradle 8.13 in the wrapper cache. JAVA_HOME, ANDROID_HOME and GRADLE_HOME override those locations.

The harness builds the current Android sources in a separate package, uses the normal Linux keyring identity and keeps the test tablet certificate in a temporary directory. It compares both full fingerprints before pressing the approval buttons. It removes the temporary package on exit. Results and logs go to a private directory under /tmp. A failure returns a nonzero exit code. Screen contents, physical cable removal and long-session stability need manual verification.

The full run now also checks the shared LAN using a temporary pairing, before Forget and the USB streaming cases. Keep USB tethering active and both devices on the same LAN. For the network-loss simulation the test force-stops the receiver, checks GNOME monitor removal, reopens the app and connects again. Each successful video connection can trigger a GNOME permission prompt.

To repeat the LAN checks without a cable, pair the regular current builds once over USB, connect wireless debugging through ADB, and run `./tests/usb-gui.py --lan-only`. Select the intended device with ANDROID_SERIAL if multiple ADB transports are present. This mode uses the installed paired app and skips destructive Forget checks. Repeat on each network. When the tablet offers several local addresses, choose the shared interface. Keep the ADB link alive during the run.

## Interface and discovery

For a laptop hosting the hotspot, connect the tablet to that hotspot and keep USB tethering enabled for pairing. Run `./tests/usb-gui.py --host-hotspot`. This mode checks the tablet's wlan0 address, the NetworkManager access point profile and the established video socket on both connection attempts. It does not change any network settings. To repeat only the wireless checks against the installed, already paired apps, use `./tests/usb-gui.py --host-hotspot --lan-only`.

The device run uses the new menus and checks Pause, Resume, device discovery, wrong address validation, saved address, Forget, Stop and reconnect. Broadcast filtering can cause discovery to report SKIPPED while manual address checks continue. Network loss uses a forced app stop. Physical unplugging still needs manual verification.

Run these checks without a tablet from the project root in a local GNOME session. Set GRADLE_HOME to the Gradle 8.13 installation. The video test needs ffmpeg and ffprobe.

```sh
bash linux-host/build-deb.sh
(cd linux-host && /usr/bin/python3 test-launcher.py && /usr/bin/python3 test-pairing.py && /usr/bin/python3 test-devices.py)
/usr/bin/python3 tests/desktop-gui.py
bash android-client/tests/check-video.sh
```

The desktop GUI test uses temporary trust records and a simulated connection action. The impostor test uses a real native host against a local TLS server with a different certificate. Neither test approves a GNOME prompt.

### Wireless pairing on a Linux hotspot

Connect the tablet to the laptop hotspot, turn **USB tethering off**, and leave USB debugging connected. Run `./tests/usb-gui.py --wireless-pair --host-hotspot`. The isolated test package checks closed listeners, real expiry, manual entry, rejection from either screen, discovery, full-code comparison, pairing, streaming, simulated app loss, reconnect and Forget. Approve the two GNOME screen-sharing prompts. USB video is intentionally outside this run.
