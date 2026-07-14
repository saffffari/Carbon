#!/usr/bin/env bash
# Register 6photon as a desktop app + default opener for STEP/STL/OBJ/PLY.
set -e
cd "$(dirname "$0")"
mkdir -p ~/.local/share/applications ~/.local/share/icons/hicolor/256x256/apps ~/.local/share/icons/hicolor/512x512/apps
cp 6photon.desktop ~/.local/share/applications/
cp 6photon.png ~/.local/share/icons/hicolor/256x256/apps/6photon.png 2>/dev/null || true
cp 6photon-512.png ~/.local/share/icons/hicolor/512x512/apps/6photon.png 2>/dev/null || true
gtk-update-icon-cache ~/.local/share/icons/hicolor 2>/dev/null || true
update-desktop-database ~/.local/share/applications 2>/dev/null || true
for m in model/stl model/step application/step model/obj application/sla model/iges; do
  xdg-mime default 6photon.desktop "$m" 2>/dev/null || true
done
mkdir -p ~/.local/bin
install -m 755 6p ~/.local/bin/6p
echo "6photon registered. STEP/STL files now open with 6photon by default."
echo "Terminal shortcut installed: 6p <file>"
