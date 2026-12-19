# Before publishing

1. Replace `[YOUR PUBLIC NAME OR HANDLE]` in AUTHORS.md and COPYRIGHT with the desired public attribution. Confirm rights to license all original material. Review THIRD_PARTY.md, including upstream Gradle wrapper integrity and Kotlin notices for binary distribution.
2. Create an empty GitHub repository named SecondDisplay (no generated README or license). Initially private is useful for verifying builds. Enable private vulnerability reporting when public.
3. From the repository root, initialize Git and push using your own GitHub account. Use GitHub's private no-reply email if desired. Never commit private keys.
4. Check the Actions tab. The workflow builds a debug APK and an Ubuntu 24.04 build-test DEB; the latter is not a validated Ubuntu 26.04 package. Download the artifacts and validate on target hardware. Debug keys are generated on each runner, so updates may require uninstalling. Establish stable signing and complete third-party notices before official binary releases.
5. After verification, make the repository public, enable issues, and tag v0.2.0-rc1. Publish releases only with corresponding source and appropriate notices. Do not treat CI success as hardware verification.
