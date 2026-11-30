# Carbon

> Open anything. Select the problem. Type the change. Save. Never "enter CAD."

Carbon (formerly 6Photon — six protons, same nucleus) is element six of the
2photon table: an extremely fast, NVIDIA-GPU-accelerated CAD modeler and
geometry viewer with flat near-black instrument controls, built on the
shared Photon engine.

**Since 2026-11-29 Carbon is both Rhino and Fusion.** Exact documents are a
Fusion-style timeline (constrained sketches on faces, extrude / revolve /
sweep / loft, fillet / chamfer / shell / draft / hole, booleans, patterns,
named parameters, a rollback marker, retype anything later) and a
Rhino-style modeler (a command line that takes Rhino and Fusion command
names, NURBS curves through points, loft / sweep / patch / planar surfaces,
join, cap, thicken, direct moves) over exact B-rep bodies evaluated by
OpenCASCADE, exported as exact STEP. It is still the fastest opener for
existing geometry and the quickest way to make a small change to it.

The product and geometry contracts are defined in:

- [GEOMETRY.md](GEOMETRY.md) — authoritative modeling scope, architecture,
  operation semantics, validation rules, and implementation order.
- [DESIGN.md](DESIGN.md) — product interaction and visual language.
- [docs/WORKSHOP.md](docs/WORKSHOP.md) — sourced components, pins, wiring checks,
  electrical light state and purchasing records.
- [docs/DRAWINGS.md](docs/DRAWINGS.md) — mesh-based SVG/PDF drawing sheets and
  native 5K technical views.
- [docs/MCP.md](docs/MCP.md) — opt-in local automation of the actual application.
- [docs/CARBON_RESEARCH.md](docs/CARBON_RESEARCH.md) — cited workflow and
  implementation research; recommendations remain separate from shipped status.
- [BLENDER.md](BLENDER.md) — rendering hand-off package, topology policy,
  Cycles setup, and verified limits.
- [AGENTS.md](AGENTS.md) — repository rules for coding agents and contributors.

**C++20 / Vulkan 1.3**, dynamic rendering + synchronization2, hardware ray
tracing on RTX. The core renderer was cherry-picked from
[Photon](../Photon).

## Product contract

Carbon optimizes three loops. Modeling, Fusion's way: sketch on a plane or a
face, constrain, extrude / revolve / sweep / loft, fillet, shell, and retype
any number later from the timeline. Modeling, Rhino's way: type a command,
click points, curves into surfaces, surfaces into solids, move things
directly. And the original one, editing what already exists:

1. Open an existing part immediately.
2. Select a face, edge, hole, body, or lightweight 2D profile.
3. Drag for an instant preview or type an exact value.
4. Commit one reversible change.
5. Export without touching the source file.

In a mesh document (STL, OBJ, PLY, or a STEP file opened for viewing) the
vocabulary is intentionally small:

- Move, rotate, scale, copy, and delete bodies or sub-objects.
- Draw polylines, rectangles, circles, arcs, and slots on a work plane.
- Detect and offset closed profiles.
- Extrude profiles as Add, Cut, or Intersect.
- Push or pull supported faces by an exact distance.
- Create and modify common holes, pockets, slots, bosses, and tabs.
- Chamfer supported straight edges.
- Perform robust booleans on valid solid meshes.
- Mirror and pattern bodies; split a body with a plane; inset or delete a face.

The September 2026 scope explicitly adds bounded native NURBS surfaces, static
sourced assemblies, electronics inspection and technical drawing hand-off.
These serve smaller workshop jobs without introducing a general constraint
solver, arbitrary trimmed-surface solid modeling, CAM or deep parametric
history. Parasolid remains an optional backend; Carbon's interaction model
does not depend on it.

On 2026-11-21 Alex asked for a Fusion-style loop (pick a plane, sketch,
constrain, extrude, sketch on the result, repeat) and that one bounded
parametric path now exists: a 2D sketch with solved relations and a flat list
of replayable sketch features. It is described under "Working now" and
specified in [GEOMETRY.md](GEOMETRY.md) "Parametric sketch features". It is
not a feature tree, and the direct tools have no history. On 2026-11-29 the
exact timeline superseded it for new work (above); `.carbon-part` documents
still open and replay as before.

## Status

### Working now: the exact modeler (Rhino + Fusion)

- **Exact documents** (`.carbon`, [GEOMETRY.md](GEOMETRY.md) "Exact modeling
  core"): a blank window is one. The timeline is the document; every change
  is a feature evaluated by OpenCASCADE and published as one undo step.
- **Command line** (`Space`): type any command, Rhino or Fusion name
  (`box`, `fillet`, `interpcrv`, `booleanunion`, `loftsrf`, ...), with
  completions; an empty Enter repeats; values may be expressions
  (`len / 2`); `name = expression` defines a parameter.
- **Timeline** along the bottom: a chip per feature, the rollback marker and
  `|< < > >|`; click to edit, double-click a sketch to reopen it, right-click
  to suppress, roll back or delete. Failed features are red and say why.
- **Feature editor**: every number of a feature is a text cell that takes
  numbers or expressions; settings are rows of words. Enter replays; faces
  and edges are found again by topological name, so a fillet survives
  retyping the box under it (`cad_test`, `--scenario cad`).
- **Solids**: sketch on an origin plane or a flat face (it follows the face),
  extrude (distance, symmetric, two sides, through all, taper; new body,
  join, cut, intersect), revolve, sweep, loft, fillet, chamfer, shell (with
  a fallback for faces tangent to fillets), draft, hole (counterbore,
  countersink), press pull, delete face (remove and heal), split, combine,
  mirror, linear and circular pattern, move/copy, box / cylinder / sphere /
  cone / torus.
- **Curves and surfaces**: NURBS curve through points, control-point curve,
  3D polyline, circle, helix; loft, sweep1/2, revolve, extrude-curve, planar,
  patch, edge surface, offset; join (closed becomes a solid), cap, thicken.
- **Exchange**: exact STEP AP214 / IGES / BREP export, STL from the exact
  bodies, exact STEP/IGES import as a timeline feature (a STEP file opens in
  the fast viewer first; the first exact tool makes it exact). Catalog items
  inserted into an exact document arrive as exact imports.
- **Snapping** (zero-config, every command that places a point): END >
  MID > CEN > QUAD on the bodies (exact documents snap to B-rep vertices,
  true edge midpoints, circle centres and quadrants, planar face centroids,
  not to tessellation facets) > INT where two tracking lines cross > X / Y / Z
  tracking lines through the command's own points and through any snap point
  the pointer rests on for a moment (dashed line, distance readout, whole grid
  steps when near one) > on an edge > on a face > the grid: a grid point of
  the decade on screen when the pointer is near one, free in between. Hold
  `Alt` for a free point. The sketcher keeps its own inference.
- **Grid**: one endless plane per view, drawn per pixel: it reaches the
  horizon, fills the screen at every zoom and never depends on the far clip
  plane; decades follow the zoom and the distance.
- **Drag and drop**: a file dropped on the window lands where it was dropped,
  on the face under the pointer or on the grid, footprint centred, resting on
  it, selected with the gumball. In an exact document STEP / IGES / BREP are
  read off the main thread and become an Import plus a Move (one undo step;
  retype the Move later); glTF / GLB / COLLADA / USD / 3MF / FBX / 3DM / OBJ /
  STL / PLY become mesh bodies, one per object and material, wearing the
  file's materials (kept in `.carbon`).
  Mesh bodies move, hide and export; the kernel does not cut them. A
  `.carbon`, or anything dropped on an empty window, opens instead.
- **Headless**: `build/cad_check part.carbon [--trace] [--step out.step]`
  replays a document and prints its timeline and bodies.
- **Speed**: `CARBON_TRACE=1 build/carbon` prints the time of every step of
  an edit (evaluate, model, tessellate, upload, snap) and every frame over
  8.4 ms. Geometry uploads never wait for the GPU, unchanged bodies keep
  their derived data across edits, and every ray cast (hover, snap,
  occlusion) goes through a BVH.

Not yet: arcs/tangency/splines in the sketch solver, live feature previews,
off-thread evaluation (heavy fillets and shells still take 10-30 ms on
commit), exact drawings, exact bodies inside Workshop assemblies, textures
on screen (imported textures are flattened to their mean colour), units for
unitless meshes (an OBJ is read in millimetres). See AGENTS.md "Immediate
implementation priority".

### Working now: the mesh editor and workshop

- STEP/IGES import through OpenCASCADE when available; B-rep face and solid
  identities seed Carbon's logical mesh topology.
- Mesh import (open, command-line argument, double-click, drop), every one a
  tessellation, never exact geometry. Sizes convert from the file's declared
  unit to millimetres and its up axis to +Z; unitless STL / OBJ / PLY / OFF
  read as millimetres.

  | Format | Materials | Units / axes |
  | --- | --- | --- |
  | glTF 2.0 `.gltf` (external or data-URI buffers), `.glb` | PBR metallic-roughness (base colour × texture mean, metallic-roughness and emissive maps, emissive strength, alpha), legacy specular-glossiness | metres, +Y up; node hierarchy, skins in their authored pose, morph weights, GPU instancing |
  | COLLADA `.dae` | lambert / phong / blinn / constant: diffuse colour or texture mean, emission, shininess, transparency | `<unit meter>`, `<up_axis>`; matrix / translate / rotate / scale / lookat, `instance_node`, skins in bind shape |
  | USD `.usd` `.usda` `.usdc` `.usdz` | UsdPreviewSurface (diffuse colour or texture mean, metallic, roughness, emission, opacity), GeomSubset binds, `displayColor` | `metersPerUnit` (unauthored: centimetres, the USD fallback), `upAxis`; sublayers / references / payloads / variants composed |
  | 3MF `.3mf` | base materials, colour groups, texture groups (mean), composites | `unit` attribute; build items, components, production-extension parts |
  | FBX `.fbx` | every shading model through ufbx's PBR maps | the file's unit and axes |
  | Rhino `.3dm` | render material (PBR or legacy), else the object's display colour | model units; B-reps need saved render meshes (openNURBS does not tessellate) |
  | PLY `.ply` | vertex or face colours, one material per colour, at most 237 (the rest merged by colour) | millimetres |
  | OBJ `.obj` + MTL, STL, OFF | MTL (below); none | millimetres |

  Draco- or meshopt-compressed glTF is refused by name; animation is ignored
  (the static pose is imported).
- An OBJ that comes with an MTL keeps its materials, with no prompt or
  setting: `mtllib` / `usemtl` per face; `Kd`, `Ks`, `Ns`, `d`/`Tr`, `Ke`,
  `illum`, `Pr`/`Pm` and `map_Kd`. They are read-only imported materials
  beside the presets (the sidebar shows their names; applying a preset
  replaces one). `map_Kd` is flattened to the texture's mean colour (no UVs
  reach the renderer); opacity is kept but drawn opaque. A missing or broken
  MTL or texture never fails the load: the material falls back (DEFAULT, or
  its `Kd` for a texture) and the hint says what was missing.
- Unit-aware box, cylinder, sphere, cone, and plane creation.
- Object, point, edge, and logical-face selection. Object selection reveals its
  folder path and row in the left tree and shows a right-side details panel
  with name, group, material preset, source, and visibility/lock state.
- Move, copy, 2D/3D rotate, uniform/axis scale, delete, and PushPull.
- Typed solid operations through the Photon Geometry boundary
  (`src/geom/`, Manifold-evaluated, validated, one undo step each):
  boolean union/subtract/intersect, extrude Add/Cut, hole (through/blind),
  inset/pocket/boss, straight-edge chamfer, split by face plane, mirror,
  and linear/polar patterns. Planar PushPull commits lower to the exact
  offset-face operation and fall back to the mesh cap edit when the body is
  not a closed solid.
- Work-plane profile sketching in the viewport: polyline, rectangle, circle,
  arc, slot, reference construction paths, plane-local intersections,
  orthogonal/numeric helpers, profile offset and trim (Clipper2), extruded as Add or Cut.
- **Parametric sketch features (first slice).** `Q` asks for a plane: an
  origin plane, a flat face, or either at a typed offset; it stays pinned for
  the whole sketch. Lines, rectangles, circles and slots are entities with
  names. Resting on one (or on a second after clicking a first) shows what
  can be said about it and applies it with one key or a typed number;
  every relation is also an editable text row (`distance L1 305`,
  `dx O C1 12.35`, `equal L1 L3`) and a viewport glyph, kept in step both
  ways, with the remaining degrees of freedom stated. `E` extrudes as NEW
  BODY, ADD, CUT or INTERSECT to a typed depth or THROUGH. `Q` on a face of
  the result starts the next sketch there, and the reference follows that
  face when an earlier dimension is retyped. Every feature's depth, mode and
  dimensions stay editable in the FEATURES list; retyping one replays the
  list as a single undo step, or changes nothing and names the feature that
  refused. `.carbon-part` saves the list. Not included: arcs and tangency in
  the solver, reordering, features from the direct tools (using one detaches
  the list and says so), and saving features drawn on an imported body.
- F5 opens the bounded native NURBS control-net editor. Untrimmed rational
  surfaces retain double-precision control data and derive a display mesh;
  they are separate from imported STEP/IGES B-reps. Save surface copy requires
  a new `.carbon-surface` path and preserves existing source files and links.
- Exact numeric input, snapping, GPU-resident live previews, undo/redo,
  recovery autosave, and STL/PLY export.
- Wireframe, ghosted, shaded, and RTX-rendered display modes.
- Persistent wire colors and operation-colored previews; a collapsible bottom
  Materials & Lighting drawer contains the HDRI library, rotation, strength,
  backdrop, ground-projection controls and a rendered denoise toggle. Ground
  dimensions are explicitly relative to model size.
- Nineteen material presets preserve the original eight IDs and add three
  relative-radiance emitters plus eight non-emitting wire insulation colors.
  Imported materials take ids 19–255 in a per-document table; SHADED,
  GHOSTED and RENDERED all draw them, and undo, recovery, `.carpart`
  snapshots and the Blender package keep them. Other exports are geometry
  only (OBJ export writes no MTL; PLY carries their colours).
- Home opens searchable, editable shortcuts with saved bindings and duplicate
  conflict checks. Grid visibility and face/view-aligned grid orientation are
  independent of geometry; the object inspector reports mesh-derived dimensions.
- **Aluframe** ([ALUFRAME.md](ALUFRAME.md)): parametric
  item-compatible T-slot rails (`W`), butt-joint detection with angle-bracket
  seating (`J`), mounting imported parts onto slots by their bolt holes
  (`N`), named component folders and version-2 `.aluframe` projects that save
  freely placed imported geometry in project-owned mesh snapshots, and a live
  rail-record BOM with vendor article
  numbers exported as quick-order CSV + cut-list Markdown.
- **Component tree (first slice).** When a Workshop assembly is shown in the
  viewport the sidebar lists it as one tree of components. Nesting means
  "carried by"; each part is held `RIGID`, `REVOLUTE` or `SLIDER` inside its
  parent, and that is the whole relationship model. One component is active:
  a click selects among its children, a second click or `Enter` goes in,
  `Esc` comes back out, and everything outside it is a ghost that clicks
  pass through. `J` holds a part: a flat face on the part that moves, then
  what holds it, then the word. A part that can move is moved by typing a
  value; limits refuse instead of clamping. Alike siblings stack into one row
  with a count, and a made part lists its sketch features while it is
  active. Records and geometry share one undo step and the view stays bound.
  Not included: dragging parts, joint axes from anything but a flat face,
  closed loops, more joint kinds. See [DESIGN.md](DESIGN.md) "One tree".
- **Workshop** (`F8`, [docs/WORKSHOP.md](docs/WORKSHOP.md)): richer component
  records, pins, nets, routes, sourced BOMs and evidence checks. Explicit
  background materialization links selectable viewport solids to components;
  recorded powered lights can toggle emission on an explicitly identified
  source solid. Recorded cable routes display at their actual diameter with
  rounded bends and pin-endpoint checks. Shared routes are labeled bundle
  envelopes; conductor packing, fan-outs and manufacturing clearance remain
  unverified. Missing component geometry blocks incomplete assembly publication;
  invalid cable displays are omitted with reported reasons.
- **Technical drawings** (`F7`, [docs/DRAWINGS.md](docs/DRAWINGS.md)): visible
  mesh edges, aligned front/top/right views and overall dimensions in new
  11 x 17 inch PDF/SVG sheets, plus a 5120 x 2880 technical view. Optional
  title-block identity fields remain blank unless supplied. These are review
  drawings, not automatically accepted manufacturing instructions.
- **Local MCP** ([docs/MCP.md](docs/MCP.md)): opt-in same-user automation of the
  running app with typed operation validation and revision checks. Full native
  Workshop metadata can be read and replaced as one validated, undoable record
  transaction; revised geometry is published only on explicit request.
- Mesh export to STL, PLY, OBJ, OFF, GLB and 3MF. The new exchange paths are
  geometry-focused; full scene hierarchy/material metadata round-trip is not
  implied by their file extensions.
- **Blender hand-off** ([BLENDER.md](BLENDER.md)): one-click non-destructive
  scene packages with shared translated instances, Carbon and item24 metadata,
  material provenance, and a generated Blender importer for Cycles materials,
  conservative render bevels, procedural imperfections, camera, and lights.
  Evaluated triangles are preserved honestly; generic quad retopology and
  automatic subdivision are not claimed.

Current STEP handling is import-only; edits export as mesh geometry. Boolean
results are exact manifold meshes, not analytic B-rep; commits run on the
interaction thread (worker offload for slow cases is planned).

### Next geometry vertical slice

1. `.6p` operation persistence and 3MF manufacturing-mesh export.
2. Analytic STEP face/edge metadata retention.
3. Off-thread cancellable commits and the micro-edit benchmark corpus.
4. Local affected-region rebuilds and stable selection mapping.

### Approved roadmap (TARGET)

After the slice above, in order — the normative spec is
[GEOMETRY.md](GEOMETRY.md) P5–P10:

1. Sketch construction lines and intersection/tangent snapping.
2. The ISO thread system: tapped holes, tap-an-existing-hole, and M1–M10
   fasteners with modeled threads, all from one first-party thread table.
3. Editable committed operations (parametric-lite) on top of `.6p` history.
4. The derived finishing pass: automatic bevel and crease-preserving
   subdivision, applied on top of exact geometry.
5. Inspection instruments: measure, mass properties, section view,
   two-revision compare; import auto-repair.
6. Hand-off: DXF face outlines, text engraving, headless conversion, and an
   optional mesh-backed hollow.

These items now build on exact documents first; the mesh editor keeps the
ones that only make sense on triangles (repair, mesh-backed hollow).

## Build and run

```sh
cmake -S . -B build -G Ninja
cmake --build build -j
./build/carbon                      # a blank exact document
./build/carbon part.carbon
./build/carbon data/bracket.step
./build/carbon model.stl --shot
./build/carbon model.stl --mode wire
./build/edit_test
./build/cad_test
./build/cad_check part.carbon --trace --step part.step
```

System dependencies: `vulkan-devel glfw glm cmake ninja` and `glslc`.

### STEP/IGES import

OpenCASCADE is optional. A minimal project-local build without visualization or
Tcl is preferred over a system install:

```sh
git clone --depth 1 --branch V7_9_1 https://github.com/Open-Cascade-SAS/OCCT third_party/occt-src
cmake -S third_party/occt-src -B third_party/occt-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$PWD/third_party/occt \
  -DBUILD_MODULE_Draw=OFF -DBUILD_MODULE_Visualization=OFF -DBUILD_MODULE_DETools=OFF \
  -DUSE_OPENGL=OFF -DUSE_FREETYPE=OFF -DUSE_TCL=OFF -DUSE_TK=OFF
cmake --build third_party/occt-build -j
cmake --install third_party/occt-build
cmake -S . -B build
cmake --build build -j
```

Direct interactive STEP/IGES document opens and catalog item insertions keep the
UI responsive while cache decoding, CAD parsing, and CPU view preparation run
in the background. On a first open Carbon runs OpenCASCADE in the sibling
`step_load_worker` process, so a malformed vendor file cannot take down those UI
paths. `Escape`, opening another file, or closing Carbon cancels that worker
without waiting for foreign CAD code. Headless screenshot and Blender-export
automation remain synchronous so they cannot capture an empty loading scene.
Legacy `.aluframe` restoration is the current exception: uncached STEP mount
references still load synchronously while the complete parametric document is
regenerated.

Successful imports are cached under `$XDG_CACHE_HOME/carbon/step-mesh` (or
`~/.cache/carbon/step-mesh`). The source file is never modified. Cache entries
are content-addressed, schema/options-versioned, integrity checked, atomically
published, and disposable; invalid entries regenerate from the source. Default
limits are 2 GiB per entry and 8 GiB total. Reopening still performs bounded
cache decoding plus render/snap preparation, so multi-million-triangle files
are responsive rather than literally zero-cost. Default shaded publication uses
this path, but the final mesh/line GPU upload still happens on the UI thread and
has not been visually timed. Entering the path-traced display also builds its GPU
acceleration structures synchronously and is a separate performance frontier.

The headless benchmark separates CAD parsing, cache restoration, and derived
view work:

```sh
./build/step_load_benchmark --cached --derive model.step
```

STEP remains a tessellated mesh import with face/solid provenance, not an exact
B-rep round-trip or a replacement for the original vendor file. Seeded STEP
welding scales from each B-rep solid rather than the complete assembly, so a
large frame cannot erase narrow features on its smaller hardware.

### Default opener

`packaging/install.sh` registers the desktop entry, icon, and MIME defaults so
supported files open in Carbon from the file manager.

## Controls

Nothing floats over the model. The left sidebar holds, top to bottom: every
tool as a two-tone glyph (the word and key are the tooltip; a chevron opens a
group; while a sketch is open the palette holds the sketch tools and
constraints, and a running command's options sit under it); one row of
selection modes, display modes and view layouts (one, two or four views:
Top | Perspective over Front | Right); the open sketch's constraints or the
selected feature's values; the browser (document, parameters, bodies,
sketches); and the selection's name and size. The Frame panel and item
catalog join it only while a frame is being built. Its chevron or `H`
collapses it. The bar along the bottom holds the timeline, the prompt (what
the running command wants) and, on `Space`, the command line. Right click
(without dragging) opens a menu of what fits the selection. Snap, gumball
axes, grid and hidden-line switches live in the VIEW menu; materials and
lighting in a drawer (`F9`). A blank window opens as a one-metre bench with
the 10 / 100 mm grid and no reference body. Home is the authoritative
editable shortcut reference; this table lists defaults.

| Input | Action |
|---|---|
| RMB / MMB / MX back button | Orbit; double-RMB re-pivots under the cursor; a still RMB click opens the context menu |
| Shift + RMB/MMB, MX front button | Pan |
| Scroll | Dolly |
| `F` | Frame selection |
| `Z` / `Alt+F` | Frame all |
| `Home` | Search, edit, reset and save keyboard shortcuts |
| `O` | Toggle orthographic projection |
| View cube | Click face for preset; double-click for opposite; RMB for iso |
| `Tab` | Cycle OBJ → PNT → EDG → FACE |
| `Ctrl+Tab` | Cycle WIREFRAME → GHOSTED → SHADED → RENDERED |
| LMB | Select; Shift adds; advances the active command |
| `M` / `C` | Move / Copy |
| `R` / `Alt+R` | Rotate / Rotate3D |
| `S` / `Alt+S` | Scale / Scale1D |
| `P` | PushPull the hovered or selected face |
| `Q` | Sketch: pick the work plane (origin plane or flat face; type an offset first) |
| `L` `B` `K` `T` `A` | Sketch polyline / rect / circle / slot / arc |
| In a sketch, resting on an entity | `H` `V` `P` `N` `=` `C` `D` `X` `Y` `A` apply the relation shown; a typed number + `Enter` sets its dimension |
| `Alt+O` / `Alt+T` | Offset profile / trim (last loop cuts the others) |
| `E` | Extrude profile (+add / −cut; `Tab` cycles NEW BODY / ADD / CUT / INTERSECT); with no profile, PushPull |
| In a shown assembly | Click selects a component; click again or `Enter` goes in; `Esc` comes out; `J` holds a part (face, holder, `Tab` for the word, `Enter`); a typed number + `Enter` turns or slides the selected part |
| `D` | Hole: click center, type diameter, depth or through |
| `I` | Inset face: width + depth (+boss / −pocket) |
| `X` | Chamfer selected edges by typed distance |
| `U` / `Alt+U` / `Alt+I` | Boolean union / subtract / intersect |
| `Alt+M` | Mirror selection across a clicked planar face |
| `V` | Split bodies with a clicked face plane |
| `Alt+P` / `Alt+C` | Linear / polar array |
| `W` | Frame rail run: click start, drag along an axis, type exact length, Enter; RAIL stays armed for the next rail, a bare Enter seats a bracket on the newest open joint, `Esc` ends the run; on a selected rail: retype length |
| `J` | Frame bracket: seat an angle-bracket set on the next open joint |
| CONNECT row (sidebar) | ANGLE / CUBE / CAP / FOOT: click a joint marker or a rail end to place a connector from the catalog |
| `Alt+D` | Gap: with two parallel rails selected, type the clear gap between them, Enter moves the second rail |
| `N` | Frame mount: pick hole edges on an imported part, seat it on a T-slot |
| Digits + `Enter` | Enter exact distance, angle, or factor |
| Shift during drag | Apply command-specific detents |
| Empty-space LMB drag | Window or crossing marquee selection |
| `Esc` | Cancel command or clear selection |
| `Del` | Delete selection |
| `Ctrl+Z` / `Ctrl+Shift+Z` | Undo / redo |
| `Ctrl+S` / `Ctrl+Shift+S` | Save / Save As (native picker for new or non-mesh docs) |
| `H` | Collapse or expand the sidebar |
| `G` | Show or hide the construction grid |
| `F7` / `F8` / `F9` | Technical drawings / Workshop / Materials & Lighting |
| `Alt+Left` / `Alt+Right` | Previous / next HDRI |
| `F12` | Save a screenshot under `progress/` |
| `Space` | Command line: type a command (Rhino or Fusion name), Enter runs; empty Enter repeats; `name = expr` sets a parameter |
| `Alt` (held) | While placing a point: no snapping, a free point |
| Drop a file | Inserts it where it lands (face under the pointer or the grid); a `.carbon` or a drop on an empty window opens it |
| `Shift+F` / `Shift+S` | Fillet the selected edges / shell the selected faces or body (exact documents) |
| `Shift+R` / `Shift+W` / `Shift+L` | Revolve / sweep the open sketch / loft through sketches |
| Drag a rail's end / body handle | Stretch it / slide it on the profile's rail grid (20 mm for line 8), snapping to joints, ends, faces, slots and the rectangle it closes; connectors follow; `Alt` free; a typed number exact |
| `Shift+B` / `Shift+C` | Box / NURBS curve through points. A box is drawn with three clicks (base corner, opposite corner, height) or typed; a cylinder with centre, rim, height; a sphere with centre and rim. Heights snap to the grid like points |
| Timeline (bottom) | Click a chip to edit it, double-click a sketch to reopen it, right-click for more; `|< < > >|` move the marker |
| Enter, sketch open, nothing hot | Finish the sketch into the timeline (exact documents) |

`FILE > EXPORT BLENDER PACKAGE` writes a new sibling hand-off directory; it
never overwrites an existing Blender package or the imported source.

Snapping is always on: END > MID > CEN > on-edge > on-face > plane. One
screen-space tolerance governs every snap and blue glyphs show what grabbed.

## Architecture

### Current edit and render path

- `EditMesh` is the current editable source of truth: welded vertices,
  triangles, persistent objects, logical faces, and feature edges. STEP face
  IDs are retained; mesh faces are classified by crease-aware region growing.
- The drawable triangle soup and feature lines are derived from `EditMesh`.
- Live transform previews stay on the GPU: moving vertices are flagged once
  and transformed by a push-constant matrix until commit.
- Commit mutates CPU geometry, rebuilds logical topology, and refreshes
  derived GPU data. Full solid validation is part of the target geometry path,
  not the current mesh editor.

### Target Photon Geometry path

- A double-precision canonical geometry document owns the immutable imported
  base plus reversible `GeometryOp` revisions.
- Stable entity IDs and explicit face boundary loops survive local edits.
- Planes, cylinders, cones, circles, and lines retain analytic metadata when
  available; unsupported free-form surfaces remain opaque or mesh-backed.
- A `GeometryBackend` executes operations. The first backend uses permissive
  solid-mesh and 2D-profile components; OpenCASCADE remains the current import
  bridge and a possible supported export bridge; Parasolid is optional.
- Float render meshes, acceleration structures, and previews are derived and
  replaceable caches, never the only copy of exact operation intent.

See [GEOMETRY.md](GEOMETRY.md) for the normative contract.

## Visual system

Display modes are contour-and-edge wireframe, depth-aware ghosted, shaded with
HDRI/SSAO/SSGI and ink edges, and a progressive RTX renderer with optional
geometry-guided spatial denoising. The filter is a display pass over accumulated
samples; it is not a calibrated convergence or performance guarantee.
The construction grid is one antialiased quad resolved in `shaders/grid.frag`:
a neutral 1 / 10 / 100 / 1000 mm cascade whose levels fade as they get dense,
with no axis colors. Drop additional `.hdr` files in `assets/hdri` or
`~/.config/carbon/hdri`. See [DESIGN.md](DESIGN.md) for the complete visual
and interaction language.

## Scripted review

The app can be driven with real pointer and keyboard events through its
agent socket (`carbon_input` in [docs/MCP.md](docs/MCP.md)), which exercises
the same pick, marquee, command and numeric-entry paths a person uses:

```sh
python3 tools/carbon_review_session.py --scenario rails --out /tmp/review
python3 tools/carbon_review_session.py --scenario select --out /tmp/review
python3 tools/carbon_review_session.py --scenario gap --out /tmp/review
python3 tools/carbon_review_session.py --scenario cockpit --out /tmp/review
python3 tools/carbon_review_session.py --scenario sketch --out /tmp/review
python3 tools/carbon_review_session.py --scenario boxlight --out /tmp/review
python3 tools/carbon_review_session.py --scenario components --out /tmp/review
python3 tools/carbon_review_session.py --scenario cad --out /tmp/review
python3 tools/carbon_review_session.py --scenario grid --out /tmp/review
python3 tools/carbon_review_session.py --scenario snap --out /tmp/review
python3 tools/carbon_review_session.py --scenario drop --out /tmp/review
```

`grid` looks at the construction grid at low angles, from below, close up,
far out and in ortho views. `snap` checks GRID, END, TRACK, CEN and QUAD on a
box and a cylinder with real pointer moves. `drop` drops a vendor STEP on a
box's top face and a PLY on the grid (`carbon_input` action `drop`, the same
path as a desktop drop), undoes and redoes, saves and replays the file.

The `sketch2` scenario draws with the newer sketch tools in an exact
document, real pointer and keys only: a line that turns into a tangent arc
(`A`) and closes on its own start, a corner filleted with a typed radius, a
hexagon, a spline that is then trimmed away, a polygon corner dragged with
its relations kept, Parallel armed from the palette and completed by two
clicks, and the result extruded into exact bodies.

The `cad` scenario is the exact modeler end to end: BOX from the command
line, a sketch on its top face cut through, `Shift+F` fillet, `len = 80` on
the command line driving the box from the feature editor (hole and fillet
follow by name), `Shift+S` shell, the marker back and forward, undo/redo, a
NURBS curve extruded into a surface and thickened, a revolve on XZ, exact
STEP export, `.carbon` save, and `cad_check` replaying the saved file. The
`sketch`, `boxlight` and `components` scenarios run in a mesh document
(`CARBON_MESH_DOCUMENT=1`), where the older sketch-feature list lives.

The `sketch` scenario walks the parametric loop (plane, rectangle, hover
relations, typed rows, extrude, sketch on the new face, cut, retype a
dimension, undo, save and reopen). The `boxlight` scenario draws the four
plates and the diffuser of the 2P box light with the same pointer and keys
and saves `2p-box-light.carbon-part`; `data/box-light/` holds that output and
[docs/box-light/README.md](docs/box-light/README.md) the product record. The
`components` scenario shows that assembly and works its tree: into a
component and back out, sliding the light engine by typing, a refused value,
undo, the `J` hold tool on the diffuser, limits, hide and show, and the
saved records (it needs the vendor CAD listed in
`data/box-light/CAD-SOURCES.md`).

The `cockpit` scenario lays a complete deployed sim-rig base (two 40×80 side
rails set 520 mm apart with GAP, three cross members with brackets, braced
40×80 wheel-deck uprights, a two-rail pedal deck tagged SLIDES, caps) and
saves `cockpit.aluframe` plus its BOM; `data/cockpit-base.aluframe` is that
output. Scenarios can target scene points: `carbon_input` accepts
`world: [x, y, z]`, projected through the live camera, so a click lands on a
rail end wherever the camera framed it.

Each scenario launches `build/carbon` with isolated settings, plays a
storyboard (click, drag, Tab, W, type 400, Enter, screenshot) and copies the
screenshots to `--out` as numbered steps with a `notes.txt`. `tools/carbon_drive.py`
is the underlying client for one-off moves, clicks and keys against a running
app. `CARBON_WINDOW_SIZE=WxH` pins the logical window size and
`CARBON_NO_FOCUS=1` keeps a review window from taking the keyboard; both are
set by the harness. A passed scenario is evidence the path works, not a
substitute for looking at the frames.

Injected keys go to whichever window the compositor has focused. To keep a
review from typing into your own work, run it on its own display, for example
a nested `kwin_wayland --virtual --width 1600 --height 1000 --socket
wayland-carbon` with `WAYLAND_DISPLAY=wayland-carbon` and `DISPLAY` unset for
the harness. If the main GPU is saturated by other work and Carbon cannot
create its Vulkan device, `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/intel_icd.json`
runs the review raster-only on the integrated GPU.

Headless checks that need no window: `build/part_check part.carbon-part`
prints a part's feature and hole table, and `build/workshop_check
assembly.carbon-assembly` validates a Workshop document and prints its BOM.
