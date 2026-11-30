# Carbon agent instructions

These instructions apply to the entire repository.

## Read first

Before planning or changing product behavior, read these files completely:

1. `README.md` — product identity, current capability status, build, controls.
2. `GEOMETRY.md` — authoritative geometry scope and implementation contract.
3. `DESIGN.md` — interaction and visual rules.

Do not infer that a TARGET item in `GEOMETRY.md` already exists. Inspect the
code and tests before reporting status.

## Product invariant

Carbon is both Rhino and Fusion: an exact CAD modeler with a Rhino command
line and free NURBS curves and surfaces, and a Fusion timeline with
constrained sketches, solid features and named parameters, in Carbon's
instrument language. It stays extremely fast and zero-config, and it still
opens anything.

The canonical user loops are:

> Open anything. Select the problem. Type the change. Save.

> Sketch, constrain, extrude, fillet, shell; retype anything later.

> Curve through points, loft, sweep, patch, join, thicken.

**Explicit decision, 2026-11-29.** Alex: "we need to fully rework and
overhaul Carbon. I want it to be both Rhino and Fusion." This lifts the
earlier narrow-editor boundaries: general NURBS surfacing, loft / sweep /
shell / fillet / draft, a feature timeline with history, and parameters are
now in scope. The exact document is a timeline (`cad::Document`) evaluated by
OpenCASCADE behind `src/cad/kernel_*.cpp`; see "Exact modeling core" in
`GEOMETRY.md` and "Timeline and command line" in `DESIGN.md`.

Earlier decisions still stand where they do not conflict: September 2026
(static sourced assemblies, electronics, drawings), 2026-11-21 (the bounded
2D sketch solver; the component tree with RIGID / REVOLUTE / SLIDER holds).
The sketch solver has arcs, splines, tangency, symmetry, drag, trim and
fillet (2026-11-29); region picking in the viewport is the next sketch-side
step and needs no new decision. Not authorized yet: an
assembly constraint solver, CAM, simulation, sheet metal. Mesh documents
(STL/OBJ/PLY/...) and frame documents (`.aluframe`) keep their own editors.

## Geometry rules

- UI and command code submit typed operations through the Photon Geometry
  boundary; never scatter direct third-party-kernel calls through the app.
- OpenCASCADE types appear only in `src/cad/kernel.hpp` and
  `src/cad/kernel_*.cpp`. The app talks to `cad::Document`, `cad::Model` and
  `cad::Evaluator` (`src/cad/model.hpp`), which name no kernel type.
- In an exact document the timeline is the source of truth; `emesh_` is its
  tessellation and is never edited directly. Every commit is a candidate
  timeline, evaluated, published with one undo step. A new feature that does
  not build is refused; an edit that breaks a later feature is published and
  the failure is named in the timeline (Fusion's rule, made visible).
- Faces and edges are referenced by topological name (`cad::FaceRef`,
  `cad::EdgeRef`), never by index; names come from feature history. Add a
  naming test for every new feature kind.
- Canonical operation intent and future canonical geometry use double
  precision. Single-precision render meshes are derived caches.
- Preserve stable body/face/edge identity for unaffected geometry.
- Preserve document units and reject ambiguous conversions.
- Pointer previews are disposable and may not mutate committed geometry.
- Commits are atomic, validated, cancellable where slow, and create exactly one
  undo entry. Failures leave the prior revision unchanged.
- Never overwrite an imported source file by default.
- Never describe mesh-backed output as exact B-rep geometry.
- Topology-changing operations require manifold, winding, finite-value,
  provenance, and determinism tests.
- Prefer local affected-region rebuilds. Do not add a global topology rebuild
  to pointer motion or every frame.

## Dependency policy

- The product owns its document model and operation semantics even when a
  permissive component evaluates an operation.
- New geometry dependencies must be isolated behind adapters, pinned to a
  reviewed version, and accompanied by a license/redistribution note.
- Manifold is the solid-mesh evaluator for mesh documents; Clipper2 is for
  2D clipping/offset only; OpenCASCADE (LGPL-2.1 with exception, already
  vendored and pinned at V7_9_1 under `third_party/occt`) is the exact
  B-rep kernel and the STEP/IGES bridge. A build without it still works as a
  mesh editor; exact documents then report that they cannot evaluate.
- Do not use Clipper2 triangulation without independent adversarial validation.
- Do not add GPL or other product-affecting copyleft code without explicit
  authorization.
- Preserve the commercial redistribution warning in
  `assets/imperfections/LICENSE-NOTE.md`.

## Current implementation facts

- `src/cad/` is the exact modeling core, pure apart from the kernel files:
  `expr.*` (typed values and named parameters), `document.*` (the timeline:
  every feature kind, references, bodies named by the feature that made
  them), `document_json.*` (`.carbon`, schema `2photon.carbon/v1`),
  `model.hpp` (the evaluated model, the incremental `Evaluator`),
  `kernel_naming.cpp` (topological names and their resolution),
  `kernel_sketch.cpp` (sketches as exact edges, profiles and regions, planes,
  axes, curves), `kernel_features.cpp` (every feature), `kernel_model.cpp`
  (model queries, tessellation, STEP/IGES/BREP/STL exchange) and
  `kernel_stub.cpp` (no-OCCT builds). Tests: `cad_test`; headless reader and
  converter: `cad_check file.carbon [--trace] [--step out.step]`.
- `src/editor_cad.cpp` is the app side: `cad_commit`, the translation of the
  mesh commands into features (`cad_commit_geom_op`, `cad_commit_edit`,
  `cad_delete_selection`, the sketch hooks), the exact tools (`CadTool`,
  `Cmd::Cad`), the command line (`run_command`), the timeline and feature
  editor, the browser, and `carbon_cad` agent status. A blank window is an
  exact document unless `CARBON_MESH_DOCUMENT` is set; W on an empty exact
  document gives way to a frame document. On screen:
  `tools/carbon_review_session.py --scenario cad`.
- `EditMesh::Face::seed` keeps the exact face a viewport face came from;
  `cad_face_of` / `cad_edge_ref_of` turn picks into references.

- `EditMesh` in `src/edit_mesh.*` is currently the editable welded triangle
  model with logical faces, feature edges, and persistent solid IDs.
- `src/geom/` is the Photon Geometry operation boundary: typed ops
  (`ops.hpp`), solid validation (`validate.*`), 2D profiles + Clipper2
  offset/boolean (`profile.*`), and the Manifold-backed evaluator
  (`evaluate.cpp` — the only file that may touch Manifold). Manifold v3.5.2
  is pinned in CMakeLists.txt; see `third_party/GEOMETRY-DEPS.md`.
- UI command flow: `src/editor_ops.cpp` (chamfer, hole, inset, booleans,
  mirror, split, patterns) and `src/editor_sketch.cpp` (work-plane profile
  sketching + extrude) lower user input to `geom::evaluate` via
  `App::commit_geom_op`. `tools/geom_test.cpp` is the headless op-layer test.
- `src/sketch/` is the parametric path, pure and headless: `sketch.*` (points,
  lines/circles/slots, relations, the first-party least-squares solver and the
  text grammar), `part.*` (the flat feature list, plane references, replay
  through `geom::evaluate`) and `part_json.*` (`.carbon-part`). The app side
  is `src/editor_sketch.cpp` (plane picker, entities, hover card, extrude)
  and `src/editor_part.cpp` (publication as one undo step, the SKETCH /
  FEATURES panel, save/open). Tests: `sketch_test`, `part_test`; on screen:
  `tools/carbon_review_session.py --scenario sketch|boxlight`. `part_check`
  prints a part's feature and hole table without a window.
- A direct edit detaches the feature list (`part_detached_`); `push_undo`
  carries the part state in lockstep with the mesh, like `alu_undo_`.
- `data/box-light/` is the first product modelled this way: a `.carbon-part`
  for the made parts, a generated `.carbon-assembly` with sourced hardware,
  and `docs/box-light/` for the fabrication record.
- The component tree (DESIGN.md "One tree") is `ComponentInstance.parent_instance`
  plus `ComponentInstance.hold` (rigid / revolute / slider). Rules and edits
  are pure in `src/rechner/tree.*` (`rechner_tree_test`); `src/editor_tree.cpp`
  owns activation, selection, the sidebar rows, the `J` hold tool and
  `tree_edit`, which moves the world-baked vertices by the pose difference so
  the Workshop view stays bound. `push_undo` carries the Workshop binding
  (`ws_undo_`) beside the mesh. Everything outside the active component is
  flagged in vertex colour `b` and drawn by a second ghost pass (`mesh.frag`
  modes 2 and 3); `EditMesh::raycast` takes a per-solid skip mask so context
  and hidden parts do not block picks.
- `src/step_loader.*` tessellates STEP/IGES with OpenCASCADE and retains source
  face/solid identity; it does not retain an editable exact B-rep document.
- PushPull previews with `EditMesh::pushpull_prepare()` (mesh cap-and-sidewall)
  and commits through the exact `OffsetFace` operation for planar faces on
  closed solids, with the mesh edit as labeled fallback.
- `src/primitives.*` generates mesh primitives.
- `src/grid_renderer.*` + `shaders/grid.*` draw the construction grid as one
  analytically antialiased quad (fixed real-unit decade cascade). A blank
  document starts empty, framed as a one-metre bench; `commit_geom_op`
  refits the camera when a commit creates the first body or triples the
  scene radius.
- `carbon_input` (`src/app_agent.cpp`) injects pointer/keyboard events via the
  ImGui GLFW callbacks (`world` projects a scene point to the pixel);
  `App::cursor_pos()` is the one cursor read and honors the injected position.
- Rail handles (`src/alu/drag.*`, `editor_frame.cpp`): with no command
  running, a selected or hovered rail shows end handles (stretch along its
  axis) and a body handle (slide along it and across its plane); drags
  quantize to the profile line's lattice (half its modular dimension: 20 mm
  for line 8), snap JOINT / END / FACE / SLOT / MID / RECT / TRACK / GRID
  within 12 px, refuse interpenetration, carry connectors, brackets and
  mounts along, and commit one undo step; `Alt` is free, a typed number is
  exact. Tests in `alu_test`; on screen `--scenario railhandles`.
- Frame commands live in `src/editor_frame.cpp`: `FrRail` runs (Enter seats a
  bracket, `rearm_rail_run`), `FrConnect` (palette kinds via
  `connector_part`, end connectors via `alu::end_connector_placement`),
  `FrGap` (`alu::rail_gap_translation` + `TransformBodies`), function tags via
  `set_frame_function` (record-only undo step). Pure math and record rules are
  in `src/alu/rail.*` and `src/alu/doc.*` and are tested in `tools/alu_test.cpp`.
- STL/PLY are the current edit exports. Exact edited STEP round-trip is not
  implemented.
- Transform previews run on the GPU; solid-op commits run synchronously on the
  CPU interaction thread (worker offload is TARGET).

Keep `README.md` and the status map in `GEOMETRY.md` accurate whenever these
facts change.

- Speed rules (Alex, 2026-11-29: "it needs to be way faster"). Never
  `vkDeviceWaitIdle` to replace geometry: retire old buffers with
  `VkContext::retire` (freed once no frame in flight can read them) and fill
  new ones with `VkContext::create_filled_buffer` (mapped device memory, or a
  copy that waits only for itself). Every ray cast against the scene goes
  through `App::bvh()` (`src/ray_bvh.*`), never a loop over triangles.
  `make_model` reuses a body's derived data (maps, names, mass properties,
  snap points) while its shape and face names are unchanged; bodies over 64
  faces take their mass properties from the viewport triangulation.
  `CARBON_TRACE=1` (`src/trace.hpp`) names the time of each edit step and
  every frame over 8.4 ms: measure before and after any speed work.
- Chrome (`src/app_toolbar.cpp`, `src/ui_icons.*`, `src/ui.cpp`): every tool
  is a two-tone glyph in the palette at the top of the sidebar
  (`draw_tool_palette`, flow layout, groups wrap whole), then the view row
  (selection modes, display modes, 1 / 2 / 4 view layouts), the sketch or
  feature panel, the browser and the selection. The bottom bar
  (`draw_cad_ui`, `kBottomBar`) holds the timeline, the prompt
  (`prompt_line`) and the command line. Nothing floats over the model but
  the view cube and transient things at the pointer (snap glyphs, the
  right-click menu `draw_context_menu`). Keep it that way.
- Snapping (`src/snap.*`): `SnapContext` carries the construction plane (the
  one the grid is drawn on), the soft grid, tracking anchors and the BVH;
  exact documents hand in B-rep points (`cad::Model::snap_points`). The
  sketcher accepts only snaps on bodies (its own inference does the rest).
- Drag and drop: `src/app_drop.cpp`. Exact imports read on a worker thread
  (`DropJob`), land as Import + Move; meshes are `ImportF{mesh = true}`:
  triangulation-only faces, one body per object and material group, their
  imported materials in `Document::materials` (ids from 19 in
  `BodyStyle::material`). `carbon_input` action `drop` drives it in reviews.
  Every mesh format goes through `src/mesh_import.*` (`import_gltf`,
  `import_collada`, `import_usd`, `import_3mf`, and FBX / 3DM in
  `rich_loader.cpp`): materials into the imported table, declared units to
  mm, up axis to +Z. Pinned deps: cgltf, pugixml, tinyusdz (see
  `third_party/GEOMETRY-DEPS.md`).
- Known failing before this work: the `boxlight` review scenario stops at
  the first rectangle on the YZ origin plane (the tool is still running after
  two clicks); it fails the same way on 55b5f53.

## Immediate implementation priority

The exact core is the product now. In order:

1. Sketch fidelity: region picking in the viewport (hover a region, click
   to pick it for Extrude); a tangent snap to curves; patterns in the
   solver. (Arcs, splines, tangency, symmetry, drag, trim, fillet and edge
   projection are CURRENT.)
2. Off-thread evaluation with the previous model shown until the new one is
   ready (fillets and shells on large parts exceed the frame budget).
3. Live feature previews (drag a depth, see the fillet) evaluated on a
   worker and drawn as disposable meshes.
4. Exact technical drawings (hidden-line removal from the exact bodies).
5. Exact bodies in Workshop assemblies; `.carbon-part` and mesh bodies as
   timeline features, so no document kind needs its own editor.

Earlier mesh-side roadmap items (threads, finishing pass, inspection) carry
over; build them on exact bodies first.

## Coding and verification

- Use C++20 and the existing style and namespace conventions.
- Keep Vulkan rendering concerns separate from canonical geometry concerns.
- Add headless tests to `tools/edit_test.cpp` or a focused new test executable
  for every geometry or topology behavior.
- Test success, intentional failure, cancel, undo/redo, stable IDs, multiple
  bodies, material provenance, and malformed inputs.
- Build and run the baseline checks:

```sh
cmake --build build -j
./build/edit_test
./build/cad_test
```

- Run `git diff --check` before handoff.
- Do not claim a feature works because it compiles; exercise its final
  user-facing command path when possible. For anything a person clicks or
  types, run `tools/carbon_review_session.py` (real pointer/keyboard events
  through `carbon_input`) and look at the saved frames; add a scenario when
  you add a workflow.
- Visual rules are in DESIGN.md and are not preferences: solid neutral
  panels, no tint, no translucency, no borders around controls, orange only
  for selection and the view cube, a neutral grid, color only on the four
  edit modes and the gumball handles.
- Preserve unrelated user changes in a dirty worktree.

## Documentation discipline

- Lead status with **CURRENT**, **TARGET**, or **OPTIONAL** when ambiguity is
  possible.
- Keep product promises narrower than verified behavior.
- Update controls only after the corresponding interaction exists.
- Record exact versus mesh-backed limitations prominently.
- `GEOMETRY.md` is authoritative for modeling architecture; link to it rather
  than duplicating divergent specifications.
