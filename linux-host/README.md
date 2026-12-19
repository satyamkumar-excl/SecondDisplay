# SecondDisp Linux host

**Integrated GUI release:** see [INTEGRATION.md](INTEGRATION.md) for one-time packaging and daily use. The remaining instructions describe the original diagnostic CLI.

Use an Android tablet as a wired extended display for GNOME Wayland. The host creates a virtual monitor through the ScreenCast portal and streams H.264 at 2000×1200, up to 60 frames/s, over USB tethering.

## Requirements

- A Linux desktop running GNOME Wayland, with its ScreenCast portal, PipeWire, and NetworkManager.
- An AMD Radeon 780M with Mesa VA-API H.264 encoding support. This release candidate currently requires the 780M encoder.
- A USB data cable and an Android tablet with USB tethering and a **SecondDisp TCP protocol v2 receiver**. The tested receiver is the Android display probe v0.5 (`dev.display.probe`), using its **Protocol v2 Handshake** screen. Obtain the receiver build separately. The receiver repository link will be added here when a public URL is available.

## Build

From the root of a fresh checkout, install the dependencies. Package names below are for Ubuntu 26.04 LTS. Run the host as your logged-in desktop user.

```bash
sudo apt install build-essential cmake pkg-config libglib2.0-dev libgstreamer1.0-dev \
  pipewire wireplumber xdg-desktop-portal xdg-desktop-portal-gnome network-manager \
  gstreamer1.0-tools gstreamer1.0-pipewire gstreamer1.0-plugins-base \
  gstreamer1.0-plugins-bad gstreamer1.0-libav mesa-va-drivers vainfo
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The host needs `pipewiresrc`, `vah264enc`, and `h264parse` at runtime. The local decoder checks and Linux mock also need `avdec_h264`. Use `gst-inspect-1.0 vah264enc` to confirm the encoder is available under your desktop account.

## First USB session

1. Plug the unlocked tablet into the host with a USB data cable. On the tablet, turn on **USB tethering**. On the tested Samsung tablet, this is in **Settings → Connections → Mobile Hotspot and Tethering**. Give NetworkManager a moment to assign an address.
2. On the tablet, open the receiver's **Protocol v2 Handshake** screen, then tap **Listen for USB Video**. Note the USB address and port shown by the app. Use that address and port rather than the host's address or the tablet's Wi-Fi address.
3. On Linux, run `./build/usb-tether-probe` and note the USB interface with an assigned address. Use its interface name in the command below. Automatic discovery is optional. If the receiver advertises protocol v2 and Avahi is running on Linux, `./build/receiver-discover --stream --interface IFACE` shows the advertised tablet address and port.
4. Copy this command, then enter the interface, tablet IP, and tablet port separated by spaces. The first session runs for 30 seconds.

```bash
read -r -p 'USB interface, tablet IP, tablet port: ' USB_IFACE TABLET_IP TABLET_PORT && ./build/host-probe virtual-stream "$USB_IFACE" "$TABLET_IP" "$TABLET_PORT" --seconds 30
```

Approve the virtual display request if GNOME prompts. Move a window onto the new monitor. On normal completion, the tablet acknowledges the decoded frame count and the host removes the virtual monitor. Press Ctrl+C to abort. Restart the tablet listener before the next session if it has stopped listening. Use `--seconds` to select an interval from 1 to 600 seconds.

### Queue modes

The default low-latency mode holds two raw frames and drops the oldest one when the queue fills. Add `--baseline` to use the eight-frame blocking queue. The explicit `--low-latency` flag also selects the default policy. Encoded frames use the same bounded transport and acknowledgment rules in both modes.

## Tested hardware and results

- Host: Ubuntu 26.04.1 LTS, GNOME 50.1 Wayland, GStreamer 1.28.2, AMD Radeon 780M with Mesa VA-API.
- Tablet: Samsung Galaxy Tab S6 Lite (SM-P615), Android 13, with the v2 receiver. Physical USB tethering, extended display playback, and the embedded cursor were verified. Other combinations remain untested.
- In the animated USB comparison without artificial load, low-latency mode averaged **21.8 ms host-side**, versus **33.3 ms host-side** for baseline. It dropped six stale raw frames in a 16-second run and the tablet acknowledged all 956 encoded frames. These figures run from arrival in the host's PipeWire pipeline to completion of the socket write. They exclude network transit, tablet decode, rendering, and panel scanout.

## Protocol and limitations

- [TCP protocol v2](PROTOCOL.md) requires receiver acceptance before any video and a decoded-frame count at normal completion. The receiver must support v2.
- **Plain TCP without peer authentication or encryption.** USB binding restricts network routing. Run on a trusted USB link and explicitly select the receiver endpoint.
- Streaming is video-only, at a fixed 2000×1200 with nominal 60 fps and a 20 Mbps CBR target. Delivered cadence and bitrate depend on the workload. There is no audio, tablet input forwarding, automatic reconnect, or automatic resolution switching.
- Portal capture requires support for a virtual monitor. The host requests an embedded cursor when available. If USB binding or the portal request fails, the CLI exits and reports the error.
- The manual USB endpoint was verified on the tested tablet. Receiver discovery depends on mDNS advertisement. Physical cable removal during streaming remains unverified.

For diagnostics, use `./build/host-probe --help`. The build also provides a Linux mock receiver and a standalone VA-API encoding probe.
