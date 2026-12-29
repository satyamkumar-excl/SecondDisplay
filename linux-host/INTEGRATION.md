# Second Display 0.4.0 — Linux launcher

## Build and install once (on Ubuntu 26.04)

From the extracted directory:

```bash
sudo apt install build-essential cmake pkg-config libglib2.0-dev libgstreamer1.0-dev python3-gi gir1.2-gtk-4.0 gir1.2-adw-1 libssl-dev gir1.2-secret-1 python3-cryptography dpkg-dev
./build-deb.sh
sudo apt install ./second-display_0.4.0_$(dpkg --print-architecture).deb
```

The package installs the GTK4 application, the three native host executables and a desktop menu entry. The existing host still needs GNOME Wayland, the Radeon VA-API H.264 encoder, PipeWire and the matching Android receiver. Do not launch as root.

## Everyday use

1. Connect the tablet via USB and enable USB tethering.
2. Open Second Display on the tablet.
3. Open Second Display in Ubuntu's applications menu; select **USB cable** and click **Extend**.
4. Approve the GNOME portal request if prompted. Move windows to the new display. Use Disconnect or close the Linux window to stop.

The app uses the existing NetworkManager/sysfs probe to require exactly one active USB-backed interface. It checks existing protocol-v2 mDNS discovery, then falls back to the USB IPv4 gateway from NetworkManager, validated against the interface's subnet. Port 47990 is fixed. The native host binds TCP to the USB interface and negotiates protocol v2. The gateway is a candidate, not authenticated identity. No scanning, Wi-Fi, or manual IP entry is needed on the tested topology if the gateway is the tablet address. Android does not advertise mDNS in this version. If the gateway is absent or not the tablet's USB address, automatic discovery may fail. The prior manual CLI remains available for troubleshooting.

Continuous mode (`--continuous`) removes the capture/encode session duration limit and preserves existing low-latency queue, handshake and hardware encoder. The Linux mock receiver still has its original 640-second diagnostic timeout. Disconnect uses the existing SIGTERM cancellation/portal cleanup path, not the normal timed EOS/SDOK completion path. On unexpected loss after a successful handshake, the GUI optionally tries at most three reconnects, five seconds apart (plus discovery time), stopping on portal cancellation. Each attempt creates a new monitor and may prompt for permission.

## Cursor compatibility

On GNOME Wayland, the launcher offers an optional software cursor setting for users experiencing cursor freezes. Disconnect before changing it, confirm the prompt, then sign out and back in. The launcher edits only a marked block in the user's regular ~/.profile file and never restarts GNOME automatically. Undo removes that block, without changing user-managed cursor settings. No administrator privileges are required. A symlinked or ambiguous profile is left untouched. This does not guarantee that every desktop session loads ~/.profile.

The original manual workaround was validated on Ubuntu 26.04/GNOME 50.1. The new controls and their effect after relogin require hardware testing; the native host and Android streaming protocol have not changed.

## Pair a tablet and extend wirelessly

Open **Pair new device** on Linux and tap **Pair new device** on the unpaired tablet. On the same Wi-Fi, Ethernet LAN or hotspot, select the advertised tablet or enter the address shown on its screen. For USB, turn on tethering and choose **Pair by USB** instead. Compare both full SHA-256 fingerprints, computer first and tablet second. Choose **Both match** on both devices only if every group agrees. Otherwise choose **They don't match**. A tablet with a saved computer needs to forget it before accepting a new one.

For 45 seconds after the tablet tap, the app advertises its name on eligible local networks using UDP 47995 and accepts one connection on TCP 47993. A nearby device can imitate the name or occupy an attempt. Always compare both codes. Pending approvals expire on timeout or disconnect. Video over the network still requires a saved identity and mutual TLS 1.3 on TCP 47994.

The Linux identity remains in Secret Service. Verified tablet certificates are stored separately. The launcher also reads the original tablet.der and last-ip files. The selected record determines the required TLS certificate. Use the tablet menu to enter an address or forget the selected tablet. Forget on both devices before pairing again.

While running, the launcher accepts local subnet announcements on UDP 47995. It uses the datagram source as an address hint for an existing record and expires it after seven seconds. If discovery is blocked, **Extend** tries the last verified address. The native host requires pinned mutual TLS 1.3 on TCP 47994 before requesting a monitor. Only the separate **USB cable** row uses plaintext. See [test instructions](../tests/README.md).
