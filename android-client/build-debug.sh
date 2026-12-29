#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
sdk=${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK directory}
sdkjar="$sdk/platforms/android-35/android.jar"
bt="$sdk/build-tools/35.0.0"
lib=${PROBE_KOTLIN_LIB:?Run the assembleDebug Gradle task}
[[ -s src/main/assets/target.mp4 ]] || bash generate-fixture.sh
out=build/probe
mkdir -p "$out"
tmp=$(mktemp -d "$out/work.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
stdlib="$lib/kotlin-stdlib-2.0.21.jar"
java -cp "$lib/*" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -no-stdlib -no-reflect \
    -jvm-target 1.8 -classpath "$sdkjar:$stdlib" -d "$tmp/code.jar" src/main/java/dev/display/probe/*.kt
"$bt/d8" --min-api 26 --lib "$sdkjar" --output "$tmp" "$tmp/code.jar" "$stdlib"
mkdir -p "$tmp/assets"
cp -r src/main/assets/display "$tmp/assets/"
cp src/main/assets/target.mp4 "$tmp/assets/"
if [[ -f ../LICENSE ]]; then cp ../LICENSE ../COPYRIGHT ../AUTHORS.md ../THIRD_PARTY.md ../LICENSES/Apache-2.0.txt "$tmp/assets/"; fi
"$bt/aapt2" link -A "$tmp/assets" -0 mp4 --manifest src/main/AndroidManifest.xml -I "$sdkjar" -o "$tmp/base.apk"
(cd "$tmp" && zip -q base.apk classes*.dex)
"$bt/zipalign" -f 4 "$tmp/base.apk" "$tmp/aligned.apk"
keydir="${ANDROID_USER_HOME:-$HOME/.android}"
mkdir -p "$keydir"
key="$keydir/probe-debug.keystore"
if [[ ! -f "$key" ]]; then
    keytool -genkeypair -keystore "$tmp/key" -storepass android -keypass android \
        -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 -dname CN=AndroidDebug
    ln "$tmp/key" "$key" 2>/dev/null || { [[ -f "$key" ]] || cp -n "$tmp/key" "$key"; }
fi
"$bt/apksigner" sign --ks "$key" --ks-pass pass:android --out "$tmp/tablet-probe.apk" "$tmp/aligned.apk"
"$bt/apksigner" verify --verbose "$tmp/tablet-probe.apk"
mv "$tmp/tablet-probe.apk" "$out/tablet-probe.apk"
