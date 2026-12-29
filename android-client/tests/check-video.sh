#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
[[ -s src/main/assets/target.mp4 ]] || bash generate-fixture.sh
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
lib="${GRADLE_HOME:?Set GRADLE_HOME to the Gradle 8.13 installation}/lib"
stdlib="$lib/kotlin-stdlib-2.0.21.jar"
ffmpeg -v error -i src/main/assets/target.mp4 -map 0:v -c copy -bsf:v h264_mp4toannexb -f h264 "$work/in.h264"
ffprobe -v error -show_packets -show_entries packet=size -of csv=p=0 "$work/in.h264" > "$work/sizes"
java -cp "$lib/*" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -no-stdlib -no-reflect -classpath "$stdlib" -d "$work/checks.jar" \
    src/main/java/dev/display/probe/{UsbListener,SessionTransport,Handshake,VideoWire,UsbPairing,Discovery}.kt tests/{HandshakeChecks,VideoChecks,DiscoveryChecks}.kt
java -cp "$work/checks.jar:$stdlib" dev.display.probe.DiscoveryChecksKt
java -cp "$work/checks.jar:$stdlib" dev.display.probe.HandshakeChecksKt
java -cp "$work/checks.jar:$stdlib" dev.display.probe.VideoChecksKt "$work/in.h264" "$work/sizes" "$work/out.h264"
cmp "$work/in.h264" "$work/out.h264"
ffprobe -v error -count_frames -show_entries stream=width,height,nb_read_frames "$work/out.h264"
