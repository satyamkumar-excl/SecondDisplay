# SecondDisplay v0.4.0 pre-release

SecondDisplay extends a GNOME Wayland desktop to an Android tablet. This pre-release is intended for testing on the Ubuntu and Galaxy Tab S6 Lite setup described in the [README](../README.md).

## Highlights

- Pair over Wi-Fi, a hotspot or USB. Select a discovered tablet or enter its address manually. Verify both complete SHA-256 fingerprints before approving on both screens.
- Extend over local Wi-Fi using mutual TLS 1.3. Linux remembers verified addresses for networks where discovery is unreliable. USB tethering remains available for cable streaming.
- Use the Linux device list and Android Pause, Resume and Stop controls to manage connections. Forget removes the saved pairing.
- The stream targets 2000×1200 at 60 Hz with hardware H.264 encoding and decoding.

## Verified and known limits

Wireless pairing, reconnect and monitor cleanup were exercised on a laptop-hosted hotspot with a Galaxy Tab S6 Lite (SM-P615) on Android 13. USB streaming and monitor cleanup were exercised on the same model. The Linux host expects GNOME Wayland and a Radeon 780M VA-API encoder.

Wireless motion can still stutter. The measured hotspot workload presented about 33 fps on the tablet. Cable video uses plaintext TCP. Touch and pen input are unavailable. Short-code pairing is outside this pre-release.

## Downloads

- `second-display_0.4.0_amd64.deb` for Ubuntu 26.04 amd64.
- `SecondDisplay-v0.4.0-android-debug.apk` for Android tablets. A matching signer is required to update an existing APK in place.
- `SHA256SUMS` for download verification.

See the [installation and pairing guide](../README.md). Report issues with your Linux distribution, GNOME version, GPU and Android model. Redact personal device names, network identifiers and addresses before sharing logs.
