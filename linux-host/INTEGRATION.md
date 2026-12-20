# Second Display 0.2.1 — Linux launcher

## Build and install once (on Ubuntu 26.04)

From the extracted directory:

```bash
sudo apt install build-essential cmake pkg-config libglib2.0-dev libgstreamer1.0-dev python3-gi gir1.2-gtk-4.0 dpkg-dev
./build-deb.sh
sudo apt install ./second-display_0.2.1_$(dpkg --print-architecture).deb
```

The package installs the GTK4 application, the three native host executables and a desktop menu entry. The existing host still needs GNOME Wayland, the Radeon VA-API H.264 encoder, PipeWire and the matching Android receiver. Do not launch as root.

## Everyday use

1. Connect the tablet via USB and enable USB tethering.
2. Open Second Display on the tablet (version 0.2.0-rc1; formerly 0.6).
3. Open Second Display in Ubuntu's applications menu; select Connect.
4. Approve the GNOME portal request if prompted. Move windows to the new display. Use Disconnect or close the Linux window to stop.

The app uses the existing NetworkManager/sysfs probe to require exactly one active USB-backed interface. It checks existing protocol-v2 mDNS discovery, then falls back to the USB IPv4 gateway from NetworkManager, validated against the interface's subnet. Port 47990 is fixed. The native host binds TCP to the USB interface and negotiates protocol v2. The gateway is a candidate, not authenticated identity. No scanning, Wi-Fi, or manual IP entry is needed on the tested topology if the gateway is the tablet address. Android does not advertise mDNS in this version. If the gateway is absent or not the tablet's USB address, automatic discovery may fail. The prior manual CLI remains available for troubleshooting.

Continuous mode (`--continuous`) removes the capture/encode session duration limit and preserves existing low-latency queue, handshake and hardware encoder. The Linux mock receiver still has its original 640-second diagnostic timeout. Disconnect uses the existing SIGTERM cancellation/portal cleanup path, not the normal timed EOS/SDOK completion path. On unexpected loss after a successful handshake, the GUI optionally tries at most three reconnects, five seconds apart (plus discovery time), stopping on portal cancellation. Each attempt creates a new monitor and may prompt for permission.

## Cursor compatibility (v0.2.1)

On GNOME Wayland, the launcher offers an optional software cursor setting for users experiencing cursor freezes. Disconnect before changing it, confirm the prompt, then sign out and back in. The launcher edits only a marked block in the user's regular ~/.profile file and never restarts GNOME automatically. Undo removes that block, without changing user-managed cursor settings. No administrator privileges are required. A symlinked or ambiguous profile is left untouched. This does not guarantee that every desktop session loads ~/.profile.

The original manual workaround was validated on Ubuntu 26.04/GNOME 50.1. The new controls and their effect after relogin require hardware testing; the native host and Android streaming protocol have not changed.

## Validation and limitations

- Host C++ argument tests passed, including continuous mode and rejecting mixed duration flags.
- Python discovery tests passed: mDNS, DHCP gateway, no USB and multiple USB interfaces. Python syntax and shell syntax checks passed.
- Full CMake configuration was blocked by unavailable gio-unix-2.0 and GStreamer development modules in the build environment. No compiled DEB was produced here. GTK UI, actual gateway discovery, >10-minute playback, reconnection and monitor removal remain unverified on hardware.
- Test the full flow after installation: connect, move a terminal, run beyond 11 minutes, disconnect, check that the extra monitor disappears, reconnect, unplug/replug, verify Wi-Fi-only refuses connection.
- Existing protocol is plain TCP, without authentication or encryption. Use a trusted USB link.

The original README retains diagnostic build and CLI instructions.
