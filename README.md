# SecondDisplay

SecondDisplay turns an Android tablet into an extended GNOME Wayland desktop over USB tethering or a local network. Version 0.4.0 is a pre-release for early testers.

## Requirements

- **Linux host:** Ubuntu 26.04 amd64 with GNOME Wayland, NetworkManager, PipeWire and a working AMD Radeon 780M VA-API H.264 encoder. The current build expects that encoder. Other GPUs and desktop environments are unverified.
- **Android tablet:** Android 10 or later with a compatible hardware H.264 decoder. The APK can install on Android 8 or later. The streaming setup requires Android 10 APIs.
- **Tested hardware:** Samsung Galaxy Tab S6 Lite (SM-P615) on Android 13 and a GNOME Wayland host with AMD Radeon 780M. USB tethering support currently expects the tablet's `rndis0` interface.

## Download

| Platform | Installer |
|---|---|
| Linux (amd64) | [Download DEB](https://github.com/satyamkumar-excl/SecondDisplay/releases/download/v0.4.0/second-display_0.4.0_amd64.deb) |
| Android | [Download APK](https://github.com/satyamkumar-excl/SecondDisplay/releases/download/v0.4.0/SecondDisplay-v0.4.0-android-debug.apk) |

## Install

Download `second-display_0.4.0_amd64.deb` and `SecondDisplay-v0.4.0-android-debug.apk` from the [GitHub pre-release](https://github.com/satyamkumar-excl/SecondDisplay/releases/tag/v0.4.0).

```sh
sudo apt install ./second-display_0.4.0_amd64.deb
```

Open the APK with the tablet's file manager and allow installation from that source if prompted. Alternatively, enable USB debugging and run `adb install -r SecondDisplay-v0.4.0-android-debug.apk`. Android updates in place when the signing certificate matches. An APK signed by another builder can require uninstalling the existing app, which clears its pairing data. The pre-release APK is debug-signed.

## Extend your desktop

**Over Wi-Fi or a hotspot**

1. Connect the host and tablet to the same IPv4 network. Internet access is optional. Open Second Display on both devices.
2. Tap **Pair new device** on the tablet. Within 45 seconds choose **Pair new device** on Linux and select the tablet. If discovery is blocked, enter the address shown on the tablet. For USB pairing instead, enable USB tethering and select **Pair by USB**.
3. Compare both full SHA-256 fingerprints, computer first and tablet second. Select **Both match** on both devices only if every group agrees. Otherwise choose **They don't match**.
4. Select the paired tablet and choose **Extend**. Approve GNOME's screen-sharing request. If the tablet is unavailable in discovery, Linux tries the last verified address. To enter a new one, open **Connection help** on Android and choose **Enter address** in the Linux tablet menu.

**Over a cable**

Connect a USB data cable, turn on USB tethering in Android settings and open the tablet app. Select **USB cable** and click **Extend** on Linux. Cable video uses plaintext TCP. Use a trusted cable and tablet.

Use **Disconnect** on Linux, or tap the tablet display and choose **Stop**. **Pause** and **Resume** control tablet availability. **Forget** removes a saved pairing. To pair the same devices again, forget the pairing on both devices.

## Security and network behavior

Network video requires mutual TLS 1.3 with the saved device certificates. Discovery only supplies an address hint. A nearby device can imitate the advertised name, so compare both full fingerprints before saving a pairing. The tablet broadcasts its name on the local network during pairing. It broadcasts its name and public certificate fingerprint while available after pairing.

Discovery uses UDP 47995, pairing uses TCP 47993, and encrypted video uses TCP 47994. Cable video uses TCP 47990.

## Known limitations

- The stream targets 2000×1200 at 60 Hz. Delivered frame rate and latency vary with hardware, screen activity and network conditions. In a hotspot motion test, the tablet presented about 33 fps and visible pauses persisted even with a lower test bitrate or an Android low-latency WifiLock. The experiments were rolled back.
- Some hotspots, firewalls and isolated Wi-Fi networks block broadcast discovery or peer connections. Use manual address entry when only discovery is blocked.
- Touch and pen input are outside the scope of this release.
- If the pointer freezes, the optional **Preferences → Enable software pointer** setting applies to the whole GNOME session and requires signing out and in. It can be undone from the same menu.

## Build from source

On Ubuntu 26.04, with the project checked out:

```sh
sudo apt install build-essential cmake pkg-config libssl-dev libglib2.0-dev libgstreamer1.0-dev dpkg-dev
bash linux-host/build-deb.sh
```

For Android, install OpenJDK 17, FFmpeg with libx264, zip, Android SDK platform 35 and Build Tools 35.0.0. Set `JAVA_HOME` and `ANDROID_HOME`. Then build the debug APK.

```sh
cd android-client
bash gradlew assembleDebug
```

The APK is written to `android-client/build/probe/tablet-probe.apk` relative to the repository root. Keep the signing key outside the repository.

See [host integration](linux-host/INTEGRATION.md), [Android integration](android-client/INTEGRATION.md), [wire protocol](linux-host/PROTOCOL.md) and [testing](tests/README.md).

## License

Original SecondDisplay code is licensed under GPL-3.0-only. See [LICENSE](LICENSE), [AUTHORS](AUTHORS.md), [COPYRIGHT](COPYRIGHT) and [THIRD_PARTY.md](THIRD_PARTY.md). Contributions are welcome. See [CONTRIBUTING](CONTRIBUTING.md).
