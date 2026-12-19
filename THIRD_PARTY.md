# Third-party materials

- Gradle wrapper scripts and wrapper JAR under android-client/gradle and android-client/gradlew*: Apache-2.0; existing notices retained, license in LICENSES/Apache-2.0.txt. Upstream: https://github.com/gradle/gradle (Gradle 8.13 distribution pinned in wrapper properties). Verify the wrapper against upstream before publishing.
- Android SDK and build tools are separately installed and are not bundled here.
- The Android build uses the Kotlin standard library from the Gradle distribution (Apache-2.0). Its license is also in LICENSES/Apache-2.0.txt; review upstream notices before distributing APKs.
- Linux links to system GLib/GIO and GStreamer; their respective LGPL licenses and runtime plugins apply. No system libraries are vendored here.
- The diagnostic video is generated locally using FFmpeg testsrc2 and libx264; the generation command is in android-client/generate-fixture.sh.

This is an initial inventory, not a legal audit. Check original authorship and all upstream notices before publication. Codec patent obligations, if any, are separate from copyright licensing.
