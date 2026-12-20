# SecondDisplay

Free and open-source software that turns an Android tablet into an extended Linux desktop over USB tethering — no Wi-Fi, subscription, or manual IP configuration.

**Status:** Linux host `v0.2.1` (cursor compatibility update); Android client `v0.2.0-rc1`. The founder reports the integrated applications work on Ubuntu 26.04 GNOME Wayland with a Samsung Galaxy Tab S6 Lite (SM-P615). Other configurations are not yet validated.

## Features

- Real extended GNOME desktop using the ScreenCast portal and PipeWire.
- H.264 hardware encoding and Android MediaCodec decoding; target 2000×1200 at 60 Hz on the tested hardware.
- GTK4 host launcher, automatic USB tether gateway discovery and Android receiver.
- Continuous streaming, embedded cursor, bounded low-latency queues and reconnect attempts.

## Requirements

Linux: GNOME Wayland, NetworkManager, PipeWire, compatible VA-API H.264 encoder (AMD Radeon 780M tested). Android: API 26+ build minimum; Android 13 on the Tab S6 Lite tested. The receiver currently expects `rndis0`, so other tether interface names may not work.

## Install

Download the Linux DEB and Android APK from [GitHub Releases](https://github.com/satyamkumar-excl/SecondDisplay/releases). Use your desktop package installer to open the DEB and Android's file manager to install the APK. The v0.2.1 host remains compatible with the existing v0.2.0-rc1 Android APK; no Android update is required.

## Build from source (developers)

### Linux (Ubuntu 26.04)

```sh
sudo apt install build-essential cmake pkg-config libglib2.0-dev libgstreamer1.0-dev python3-gi gir1.2-gtk-4.0 dpkg-dev
cd linux-host
./build-deb.sh
sudo apt install ./second-display_0.2.1_$(dpkg --print-architecture).deb
```

### Android

Install OpenJDK 17, FFmpeg, zip, Android SDK platform 35 and build-tools 35.0.0. Set `ANDROID_HOME` to the SDK directory and `JAVA_HOME` to JDK 17. Then:

```sh
cd android-client
./gradlew assembleDebug
```

Copy `build/probe/tablet-probe.apk` to the tablet and install. Debug APKs use a local signing key; independently built APKs may require uninstalling the previous version first. Never publish a private signing key.

## Usage

Connect a USB data cable, enable USB tethering on Android, open Second Display on the tablet, then open Second Display on Linux and click Connect. Approve the portal prompt if shown. Move a window to the extended monitor. Disconnect from the Linux launcher when finished.

### Cursor compatibility (GNOME Wayland)

If the tablet cursor freezes unless you click, drag, or play a video, disconnect and select **Enable cursor compatibility fix** in the Linux application. Confirm, save your work, then sign out and back in to Ubuntu. No terminal command or administrator access is needed.

The optional setting uses software cursors for the entire GNOME session and may increase compositor workload. Select **Undo cursor compatibility fix** to remove the application's own setting; sign out and back in again. An existing manually configured setting is left intact. This is a workaround for reported GNOME 50 cursor behavior, not a change to the video protocol. See the [upstream discussion](https://discourse.gnome.org/t/ubuntu-26-04-virtual-desktops-no-longer-update-wthout-damage/34987).

## Architecture

GNOME virtual monitor → PipeWire → GStreamer VA-API H.264 → TCP over USB tethering → Android MediaCodec → SurfaceView.

See [host integration](linux-host/INTEGRATION.md), [client integration](android-client/INTEGRATION.md), and [wire protocol](linux-host/PROTOCOL.md).

## Limitations

Plain TCP, no authenticated pairing or encryption; use only a trusted USB link. Touch and pen input are out of scope. Actual frame rate and latency depend on hardware and compositor activity. The host requires a single active USB-backed interface. Android tethering must be enabled manually. CI packages are development artifacts, not verified production releases.

## Community and license

Software freedom, hardware reuse and community collaboration are central to this project. Contributions are welcome; see [CONTRIBUTING](CONTRIBUTING.md) and [GOVERNANCE](GOVERNANCE.md). Original code: GPL-3.0-only, with third-party exceptions documented in [THIRD_PARTY.md](THIRD_PARTY.md). See [AUTHORS](AUTHORS.md) for attribution.
