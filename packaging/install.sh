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

# Pin to the KDE Plasma taskbar (best effort; skipped on other desktops).
if command -v qdbus6 > /dev/null 2>&1 && [ "${XDG_CURRENT_DESKTOP:-}" = "KDE" ]; then
  qdbus6 org.kde.plasmashell /PlasmaShell org.kde.PlasmaShell.evaluateScript '
    for (var i in panels()) { var p = panels()[i];
      for (var j in p.widgets()) { var w = p.widgets()[j];
        if (w.type.indexOf("taskmanager") >= 0 || w.type.indexOf("icontasks") >= 0) {
          w.currentConfigGroup = ["General"];
          var l = w.readConfig("launchers", "").split(",").filter(function(s){return s.length});
          if (l.indexOf("applications:6photon.desktop") < 0) {
            l.push("applications:6photon.desktop");
            w.writeConfig("launchers", l.join(","));
            w.reloadConfig();
          } } } }' > /dev/null 2>&1 && echo "Pinned 6photon to the Plasma taskbar."
fi
