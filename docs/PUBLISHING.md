# Preparing the v0.4.0 GitHub pre-release

Use [the source file manifest](RELEASE-FILES-v0.4.0.txt) for the commit and [the release notes](RELEASE-NOTES-v0.4.0.md) for the GitHub pre-release body. Keep build output, local editor settings, trace folders, credentials, signing keys and internal design review files outside the commit.

Before publishing:

1. Confirm the desired public author name or handle and fill in AUTHORS.md and COPYRIGHT. Preserve GPL-3.0-only and the existing third-party terms and attribution.
2. Review the real Git index and history for previously tracked secrets and local files. Keep the matching tagged source available alongside the binary release.
3. Confirm ownership and continuity of the APK signing key and review third-party notices. Use a maintained signing identity for public APKs. CI debug builds use disposable signing keys.
4. Build from the final tagged source, verify the package contents and checksums, and smoke-test both installers on the target hardware. CI verifies compilation and selected tests. Installing the Ubuntu 24.04 CI build on hardware requires a separate compatibility check.
5. When publishing is approved, mark v0.4.0 as a pre-release and attach the two installers and their checksum file. Do not attach CI test APKs, trace builds or private keys.
