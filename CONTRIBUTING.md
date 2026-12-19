# Contributing

Open an issue before large architectural changes. For a bug, include OS, desktop/compositor, tablet model, Android version and reproducible steps; redact addresses, identifiers and secrets. Keep patches focused and add regression tests. Do not commit build outputs or private keys.

Run `ctest --test-dir linux-host/build --output-on-failure` after building the host, and `python3 test-launcher.py` inside linux-host. For Android, build the APK and run `tests/check-video.sh` with GRADLE_HOME pointing to Gradle 8.13 and FFmpeg available. Hardware-dependent claims must identify the tested configuration.

By submitting a contribution, you offer it under GPL-3.0-only and confirm you have permission to do so. You retain copyright; no copyright assignment is required. Be respectful, constructive and inclusive.
