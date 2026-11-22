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

Carbon is an extremely fast manufacturing viewer and surgical geometry
editor. It is not a general parametric CAD application.

The canonical user loop is:

> Open anything. Select the problem. Type the change. Save.

Optimize for frequent minor edits: holes, clearance, face offsets, pockets,
slots, bosses, tabs, trimming, straight chamfers, transforms, and export.

Do not broaden the product toward assemblies, drawings, full feature history,
general NURBS surfacing, arbitrary loft/shell/fillet systems, or a constraint
solver without an explicit user decision. Do not make Parasolid, OpenCASCADE,
or any other external kernel define the product interaction model.

Explicit decisions on record: September 2026 (static sourced assemblies,
electronics, drawings, bounded NURBS) and 2026-11-21 (a bounded 2D sketch
solver and a flat list of replayable sketch features; see "Parametric sketch
features" in `GEOMETRY.md`). Neither one opens the neighbouring ground:
arcs/tangency in the solver, a feature tree, or history for the direct tools
still need their own decision.

Also 2026-11-21: Alex asked for "the fusion based component organization
tree, activation, relationships and joints", made "easier to follow", with
"dont need tons of capability need simple but good", pointing at CW&T's
CADgang as the model of a tool built for its owner's work. That authorizes
one component tree over the Workshop assembly, one active component, and one
typed link per component (rigid, revolute, slider) evaluated as a kinematic
tree; see "One tree" in `DESIGN.md` and "Component tree" in
`docs/WORKSHOP.md`. It does not authorize an assembly constraint solver,
closed kinematic loops, contact, motion studies, or more joint kinds.

## Geometry rules

- UI and command code submit typed operations through the Photon Geometry
  boundary; never scatter direct third-party-kernel calls through the app.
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
- Manifold is the planned solid-mesh evaluator; Clipper2 is planned for 2D
  clipping/offset only; OpenCASCADE is currently the STEP/IGES bridge.
- Do not use Clipper2 triangulation without independent adversarial validation.
- Do not add GPL or other product-affecting copyleft code without explicit
  authorization.
- Preserve the commercial redistribution warning in
  `assets/imperfections/LICENSE-NOTE.md`.

## Current implementation facts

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

## Immediate implementation priority

Follow the order in `GEOMETRY.md`:

1. Operation/revision boundary, failure codes, validation, benchmarks.
2. Lightweight 2D profiles and offsets.
3. Extrude Add/Cut/Intersect behind a robust adapter.
4. Hole, pocket, slot, boss, tab, and planar PushPull conveniences.
5. Straight-edge chamfer and analytic metadata retention.
6. Then the approved TARGET roadmap, `GEOMETRY.md` P5–P10: construction
   geometry and snaps, threads and fasteners, editable operations, the
   derived modifier pass, inspection and repair, hand-off exports.

Avoid polishing a broad collection of half-working operations. Finish and
validate one vertical slice before starting the next.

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
