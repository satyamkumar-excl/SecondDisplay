# Second Display 0.4.0 — Android receiver

## Build and install once

Use the original build environment: OpenJDK 17, FFmpeg, Android SDK Platform 35, Build Tools 35.0.0, Bash and zip. Set ANDROID_HOME to the Android SDK directory. From this extracted directory:

```bash
./gradlew assembleDebug
adb install -r build/probe/tablet-probe.apk
```

Alternatively copy `build/probe/tablet-probe.apk` to the tablet and install it there. If the existing debug app has a different signing key, Android will reject an update; use the original key or uninstall the old app before installing the new one. The archive contains revised source only, not a stale APK.

## Everyday use

Open the app to accept a cable connection and, after pairing, a wireless connection. **Pause** stops both listeners and discovery. **Resume** starts them again. Tap the extended desktop to show **Stop**, which pauses the receiver. Leaving the foreground closes connections.

For cable video enable USB tethering. The app uses the existing rndis0 address on TCP 47990. This connection is plaintext.

## Pair a computer

Open **Pair new device** on Linux and tap **Pair new device** on the unpaired tablet. On the same Wi-Fi, Ethernet LAN or hotspot, select the advertised tablet or enter the address shown on its screen. For USB, turn on tethering and choose **Pair by USB** instead. Compare both full SHA-256 fingerprints, computer first and tablet second. Choose **Both match** on both devices only if every group agrees. Otherwise choose **They don't match**. A tablet with a saved computer needs to forget it before accepting a new one.

For 45 seconds after the tablet tap, the app advertises its name on eligible local networks using UDP 47995 and accepts one connection on TCP 47993. A nearby device can imitate the name or occupy an attempt. Always compare both codes. Pending approvals expire on timeout or disconnect. Video over the network still requires a saved identity and mutual TLS 1.3 on TCP 47994.

Once paired, the foreground receiver listens only on eligible local addresses for wireless sessions on TCP 47994. It sends the device name and public certificate fingerprint to the local broadcast address on UDP 47995. Use **Connection help** to see or copy local addresses when discovery is blocked. Wireless sessions require the saved computer certificate over mutual TLS 1.3. A single active session owns the decoder. Use the menu to forget the computer, then forget the tablet on Linux before pairing again.
