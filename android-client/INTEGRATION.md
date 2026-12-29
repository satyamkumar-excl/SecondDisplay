# Second Display 0.2.0-rc1 — Android receiver

## Build and install once

Use the original build environment: OpenJDK 17, FFmpeg, Android SDK Platform 35, Build Tools 35.0.0, Bash and zip. Set ANDROID_HOME to the Android SDK directory. From this extracted directory:

```bash
./gradlew assembleDebug
adb install -r build/probe/tablet-probe.apk
```

Alternatively copy `build/probe/tablet-probe.apk` to the tablet and install it there. If the existing debug app has a different signing key, Android will reject an update; use the original key or uninstall the old app before installing the new one. The archive contains revised source only, not a stale APK.

## Everyday use

Enable USB tethering, then launch **Second Display**. The launcher opens the streaming receiver directly. It automatically listens on the verified `rndis0` IPv4 address at TCP port 47990 and retries every 1.5 seconds while foregrounded, including after a disconnection or while waiting for tethering. No IP or port input is required. The video uses the existing hardware decoder and fullscreen surface. Tap the video to reveal the controls, then Stop to pause automatic listening; tap Listen to resume. Leaving the app stops the listener. USB tethering must still be enabled manually.

The host finds the tablet via its USB tether gateway. No mDNS advertiser was added. The old receiver protocol v2, decoder settings, 8-picture limit and partial-record receive timeout are preserved; the fixed 640-second session window has been removed. Waiting between records continues to check the USB path and decoder. The original diagnostics remain in source but are no longer the main launcher.

## Validation

All 12 JVM handshake cases and 13 video cases passed, including the bundled 600-access-unit AVC stream with byte-for-byte comparison. Android manifest parsed successfully. Full Android build and signing were blocked by the missing SDK in the integration environment; the UI and lifecycle changes require device testing. On your tablet verify auto-listening after launch, streaming longer than 11 minutes, Stop/Listen, background/resume and cable removal/reconnection.

The original README retains historical diagnostic instructions.
