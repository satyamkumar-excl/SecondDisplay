#!/usr/bin/env bash
set -euo pipefail
out=$(realpath "${1:?Supply an output APK path}")
cd "$(dirname "$0")/.."
sdk=${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}
sdkjar="$sdk/platforms/android-35/android.jar"
bt="$sdk/build-tools/35.0.0"
lib="${GRADLE_HOME:?Set GRADLE_HOME to Gradle 8.13}/lib"
stdlib="$lib/kotlin-stdlib-2.0.21.jar"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
java -cp "$lib/*" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -no-stdlib -no-reflect \
    -jvm-target 1.8 -classpath "$sdkjar:$stdlib" -d "$work/code.jar" \
    src/main/java/dev/display/probe/{SessionTransport,Handshake,VideoWire}.kt \
    tests/{TlsLoopback,TlsInstrumentation}.kt
"$bt/d8" --min-api 29 --lib "$sdkjar" --output "$work" "$work/code.jar" "$stdlib"
"$bt/aapt2" link --manifest tests/TlsAndroidManifest.xml -I "$sdkjar" -o "$work/base.apk"
(cd "$work" && zip -q base.apk classes*.dex)
"$bt/zipalign" -f 4 "$work/base.apk" "$work/aligned.apk"
keytool -genkeypair -keystore "$work/apk-signing.p12" -storepass android -keypass android \
    -alias tlstest -keyalg RSA -keysize 2048 -validity 365 -dname CN=SecondDisplayTlsTest
"$bt/apksigner" sign --ks "$work/apk-signing.p12" --ks-pass pass:android --out "$out" "$work/aligned.apk"
"$bt/apksigner" verify "$out"
