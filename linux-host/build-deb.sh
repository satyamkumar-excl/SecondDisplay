#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
install -d "$stage/DEBIAN" "$stage/usr/lib/second-display" "$stage/usr/bin" "$stage/usr/share/applications"
for f in host-probe receiver-discover usb-tether-probe; do install -m755 "build/$f" "$stage/usr/lib/second-display/$f"; done
install -m755 second-display.py "$stage/usr/lib/second-display/second-display.py"
ln -s /usr/lib/second-display/second-display.py "$stage/usr/bin/second-display"
cat > "$stage/DEBIAN/control" <<EOF
Package: second-display
Version: 0.2.0~rc1
Architecture: $(dpkg --print-architecture)
Maintainer: Second Display local build <local@localhost>
Depends: python3, python3-gi, gir1.2-gtk-4.0, libglib2.0-0t64, libgstreamer1.0-0, libstdc++6, network-manager, avahi-daemon, pipewire, wireplumber, xdg-desktop-portal-gnome, gstreamer1.0-pipewire, gstreamer1.0-plugins-base, gstreamer1.0-plugins-bad, mesa-va-drivers
Description: USB tethered Android extended display for GNOME Wayland
EOF
cat > "$stage/usr/share/applications/second-display.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Second Display
Comment=Extend your desktop to an Android tablet over USB
Exec=/usr/bin/second-display
Icon=video-display
Terminal=false
Categories=Utility;
EOF
install -d "$stage/usr/share/doc/second-display"
if [[ -f ../LICENSE ]]; then install -m644 ../LICENSE "$stage/usr/share/doc/second-display/LICENSE"; install -m644 ../COPYRIGHT "$stage/usr/share/doc/second-display/copyright"; fi
dpkg-deb --root-owner-group --build "$stage" "second-display_0.2.0~rc1_$(dpkg --print-architecture).deb"
