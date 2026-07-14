# 6Photon

The sixth in the xPhoton line: an extremely fast, NVIDIA-GPU-accelerated CAD
viewer and light editor with a Rhino-ish workflow and a Teenage Engineering
OP-1 face. Built as the default opener for STEP/STL/OBJ/PLY that can also
nudge a face or two — not a parametric modeler (see [DESIGN.md](DESIGN.md)).

**C++20 / Vulkan 1.3**, dynamic rendering + sync2, hardware ray tracing on RTX.
Core engine cherry-picked from [Photon](../Photon).

## Build & run

```sh
cmake -S . -B build -G Ninja     # first run fetches deps (vk-bootstrap, VMA, ImGui, ...)
cmake --build build -j
./build/6photon data/bracket.step
./build/6photon model.stl --shot         # headless: save a PNG to progress/, exit
./build/6photon model.stl --mode wire    # start in a specific display mode
./build/edit_test                        # headless self-test of the mesh/snap core
```

System deps: `vulkan-devel glfw glm cmake ninja` (shaderc for glslc).

**STEP import** needs OpenCASCADE. A minimal project-local build (no
visualization, no Tcl — ~15 min) is preferred over a system install:

```sh
git clone --depth 1 --branch V7_9_1 https://github.com/Open-Cascade-SAS/OCCT third_party/occt-src
cmake -S third_party/occt-src -B third_party/occt-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$PWD/third_party/occt \
  -DBUILD_MODULE_Draw=OFF -DBUILD_MODULE_Visualization=OFF -DBUILD_MODULE_DETools=OFF \
  -DUSE_OPENGL=OFF -DUSE_FREETYPE=OFF -DUSE_TCL=OFF -DUSE_TK=OFF
cmake --build third_party/occt-build -j && cmake --install third_party/occt-build
cmake -S . -B build && cmake --build build -j   # reconfigure picks it up
```

**Default opener**: `packaging/install.sh` registers the desktop entry, icon,
and MIME defaults so STEP/STL files open in 6photon from your file manager.

## Controls

The left sidebar owns a quarter of the window (240px minimum): identity, the
command line, edit/display modes, snap, the object tree, environment, and a
status readout (display · snap · ortho · tris · fps). Its `<` chevron (or `H`)
collapses it to a tiny tab on the left edge — the model stays optically
centered in whatever viewport space remains, collapsed or not.

| Input | Action |
|---|---|
| RMB / MMB drag | orbit (double-RMB re-pivots under cursor) |
| Shift + RMB/MMB | pan |
| scroll | dolly · `F` zoom to cursor · `Z`/`Home` frame all |
| `O` | orthographic toggle (view cube: RMB the invader) |
| view cube | click face = ortho preset · double = opposite · RMB = iso |
| `Tab` | edit mode: OBJ → PNT → EDG → FACE (selection clears) |
| `Ctrl+Tab` | display: WIREFRAME → GHOSTED → SHADED → RENDERED |
| LMB | select (Shift adds) · advances the active command |
| `M` / `C` | Move / Copy (copy = object mode) |
| `R` / `Alt+R` | Rotate (world-Z) / Rotate3D (picked axis) |
| `S` / `Alt+S` | Scale / Scale1D |
| `P` | PushPull the hovered or selected face |
| type digits + `Enter` | exact distance / degrees / factor mid-command |
| `Shift` (during drag) | detents (90° rings, 0.05 scale, 0.1 pushpull) |
| LMB drag (empty space) | marquee: left-to-right = window select, right-to-left = crossing |
| `Esc` | cancel command / clear selection · `Del` delete |
| `Ctrl+Z` / `Ctrl+Shift+Z` | undo / redo |
| `Ctrl+S` / `Ctrl+Shift+S` | export `<stem>-edit.stl` / `.ply` |
| `H` | collapse/expand the sidebar (same as the `<` / `>` chevron) |
| `F12` | screenshot to `progress/` |

Snapping is **always on**: END > MID > CEN > on-edge > on-face > plane,
one screen-space tolerance, zero setup. Blue glyphs show what grabbed.

## Architecture

- `EditMesh` (`edit_mesh.*`) — the CAD source of truth: welded verts, logical
  faces (exact B-rep ids for STEP, crease-angle regions for meshes), feature
  edges, solids. Render soup + feature-edge lines are derived views.
- Live edits preview on the GPU: moving verts are flagged in the VBO and the
  vertex shaders apply a push-constant matrix — zero re-uploads while dragging;
  confirm bakes on the CPU and rebuilds topology.
- Display modes: contour+edge wireframe · ghosted (depth prepass + translucent
  shell) · shaded (SH-irradiance IBL from the active HDRI + SSAO + ink edges) ·
  RENDERED (hardware path tracer, 4 bounces, progressive accumulation).
- HDRIs: drop `.hdr` files in `assets/hdri` or `~/.config/6photon/hdri`
  (Poly Haven studios ship in-repo, CC0).
