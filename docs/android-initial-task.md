# Task 001 — Device capability probe

Build a minimal Kotlin Android diagnostic app. Do not implement production streaming. Deliver a reproducible Gradle build, installable debug APK if build succeeds, and instructions for running the probe.

## Implement

1. Show Android API level, OS release, manufacturer and model identifier. Avoid collecting serial numbers or personal data.
2. Enumerate AVC decoders. Show codec name, hardware classification where supported, profile/levels, alignment, 2000×1200 at 60 support, low-latency feature and optional performance estimates. Handle missing values.
3. Provide a foreground diagnostic screen observing ConnectivityManager callbacks and link properties. Show transport and local-network capability where available, interface name and addresses, plus NetworkInterface diagnostics. Clearly mark tethering as unconfirmed when evidence is insufficient. Use INTERNET and ACCESS_NETWORK_STATE; account for local-network permission requirements on applicable OS/target combinations.
4. Add a copyable report and instructions to compare USB unplugged, plugged with tethering off, and tethering on. Do not change system tethering settings or require root.
5. Add a minimal SurfaceView screen with immersive controls and active-session keep-screen-on behavior. Record surface lifecycle events. No network video yet.

## Acceptance

- Build succeeds with documented JDK, SDK, Gradle and command, or report exact build blocker.
- Probe works without Linux host and handles missing capabilities without crashing.
- Owner can export three network snapshots and codec report from the actual tablet. Record tablet generation from Settings if model identifier is ambiguous.
- Report observed network visibility and permission behavior separately from assumptions. No claim of sustained decoding based on capability flags.
- Stop callbacks when screen stops. Include source, test results and explicit untested items in handoff.

Return results to the client director for review before implementing playback or transport.
