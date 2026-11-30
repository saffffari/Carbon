#!/usr/bin/env bash
# Register carbon as a desktop app + default opener for every format it loads:
# STL / OBJ / PLY / STEP / STP / IGES / IGS / FBX / 3DM / glTF / GLB / DAE /
# USD / USDA / USDC / USDZ / 3MF.
# Also: desktop shortcut, Plasma taskbar pin, `carbon` + `6p` CLI wrappers.
# Idempotent — safe to re-run after every rebuild or branch switch.
set -e
cd "$(dirname "$0")"

mkdir -p ~/.local/share/applications \
         ~/.local/share/mime/packages \
         ~/.local/share/icons/hicolor/256x256/apps \
         ~/.local/share/icons/hicolor/512x512/apps \
         ~/.local/share/icons/hicolor/scalable/apps \
         ~/.local/bin

# Migration: 6Photon became Carbon; the old entry points at a deleted path.
rm -f ~/.local/share/applications/6photon.desktop

cp carbon.desktop ~/.local/share/applications/
cp carbon-mime.xml ~/.local/share/mime/packages/
cp carbon-256.png ~/.local/share/icons/hicolor/256x256/apps/carbon.png
cp carbon-512.png ~/.local/share/icons/hicolor/512x512/apps/carbon.png
cp carbon.svg ~/.local/share/icons/hicolor/scalable/apps/carbon.svg

update-mime-database ~/.local/share/mime 2>/dev/null || true
gtk-update-icon-cache ~/.local/share/icons/hicolor 2>/dev/null || true
update-desktop-database ~/.local/share/applications 2>/dev/null || true

# Default handler for every MIME type Carbon can open. Includes the types our
# carbon-mime.xml defines (.step .ply .fbx .3dm globs, *.obj outranking tgif)
# and application/x-tgif for systems whose stale DB still maps .obj to tgif.
for m in model/stl model/x.stl-binary model/x.stl-ascii application/sla \
         model/step application/step application/x-step \
         model/iges application/iges \
         model/obj application/x-tgif model/mesh \
         model/x-ply model/x-fbx model/x-3dm model/gltf-binary model/gltf+json \
         model/vnd.collada+xml model/x-usd model/vnd.usdz+zip model/3mf \
         application/vnd.ms-3mfdocument application/x-aluframe; do
  xdg-mime default carbon.desktop "$m" 2>/dev/null || true
done

# Terminal shortcuts: `carbon <file>` (canonical) and `6p <file>` (muscle memory).
install -m 755 carbon ~/.local/bin/carbon
install -m 755 6p ~/.local/bin/6p

# Desktop shortcut (Plasma wants the file executable to trust it).
desk="$(xdg-user-dir DESKTOP 2>/dev/null || echo "$HOME/Desktop")"
if [ -d "$desk" ]; then
  cp carbon.desktop "$desk/carbon.desktop"
  chmod +x "$desk/carbon.desktop"
fi

# Refresh KDE's application/mime cache so defaults apply without relogin.
command -v kbuildsycoca6 >/dev/null 2>&1 && kbuildsycoca6 > /dev/null 2>&1 || true

echo "carbon registered. STL/OBJ/PLY/STEP/IGES/FBX/3DM/glTF/DAE/USD/3MF now open with carbon."
echo "Terminal shortcuts installed: carbon <file>, 6p <file>"

# Pin to the KDE Plasma taskbar (best effort; skipped on other desktops).
# Also drops any stale 6photon launcher while it's in there.
if command -v qdbus6 > /dev/null 2>&1 && [ "${XDG_CURRENT_DESKTOP:-}" = "KDE" ]; then
  qdbus6 org.kde.plasmashell /PlasmaShell org.kde.PlasmaShell.evaluateScript '
    for (var i in panels()) { var p = panels()[i];
      for (var j in p.widgets()) { var w = p.widgets()[j];
        if (w.type.indexOf("taskmanager") >= 0 || w.type.indexOf("icontasks") >= 0) {
          w.currentConfigGroup = ["General"];
          var l = w.readConfig("launchers", "").split(",").filter(function(s){
            return s.length && s.indexOf("6photon.desktop") < 0; });
          if (l.indexOf("applications:carbon.desktop") < 0) {
            l.push("applications:carbon.desktop");
          }
          w.writeConfig("launchers", l.join(","));
          w.reloadConfig();
        } } }' > /dev/null 2>&1 && echo "Pinned carbon to the Plasma taskbar."
fi
