#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
if [[ "${1:-}" != "--skip-tests" ]]; then
    ctest --test-dir build --output-on-failure
fi
version=${SECOND_DISPLAY_DEB_VERSION:-0.4.0}
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
install -d "$stage/DEBIAN" "$stage/usr/lib/second-display" "$stage/usr/bin" "$stage/usr/share/applications"
for f in host-probe receiver-discover usb-tether-probe; do install -m755 "build/$f" "$stage/usr/lib/second-display/$f"; done
install -m755 second-display.py "$stage/usr/lib/second-display/second-display.py"
install -m644 devices.py "$stage/usr/lib/second-display/devices.py"
cp -r ../android-client/src/main/assets/display "$stage/usr/lib/second-display/"
install -Dm644 ../android-client/src/main/assets/display/logo.png "$stage/usr/share/pixmaps/second-display.png"
install -m644 lan.py "$stage/usr/lib/second-display/lan.py"
install -m644 usb_pairing.py "$stage/usr/lib/second-display/usb_pairing.py"
ln -s /usr/lib/second-display/second-display.py "$stage/usr/bin/second-display"
cat > "$stage/DEBIAN/control" <<EOF
Package: second-display
Version: $version
Architecture: $(dpkg --print-architecture)
Maintainer: Second Display local build <local@localhost>
Depends: iproute2, libssl3t64, python3, python3-gi, python3-cryptography, gir1.2-secret-1, gir1.2-gtk-4.0, gir1.2-adw-1 (>= 1.2), libglib2.0-0t64, libgstreamer1.0-0, libstdc++6, network-manager, avahi-daemon, pipewire, wireplumber, xdg-desktop-portal-gnome, gstreamer1.0-pipewire, gstreamer1.0-plugins-base, gstreamer1.0-plugins-bad, mesa-va-drivers
Description: Wired and wireless Android extended display for GNOME Wayland
EOF
cat > "$stage/usr/share/applications/second-display.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Second Display
Comment=Extend your desktop to an Android tablet over USB or Wi-Fi
Exec=/usr/bin/second-display
Icon=second-display
Terminal=false
Categories=Utility;
EOF
install -d "$stage/usr/share/doc/second-display"
if [[ -f ../LICENSE ]]; then install -m644 ../LICENSE "$stage/usr/share/doc/second-display/LICENSE"; install -m644 ../COPYRIGHT "$stage/usr/share/doc/second-display/copyright"; fi
install -m644 ../THIRD_PARTY.md ../AUTHORS.md "$stage/usr/share/doc/second-display/"
dpkg-deb --root-owner-group --build "$stage" "second-display_${version}_$(dpkg --print-architecture).deb"
