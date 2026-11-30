# Photon Geometry specification

This document is the authoritative geometry specification for Carbon.
Implementation status is explicit: **CURRENT** describes code that exists;
**TARGET** describes approved direction that is not necessarily implemented.

## Mission

Photon Geometry is Carbon's geometry layer. Since 2026-11-29 it has two
halves: the **exact modeling core** (`src/cad/`, a feature timeline over
exact B-rep bodies, evaluated by OpenCASCADE) that makes Carbon both Rhino
and Fusion, and the **mesh editor** (`EditMesh` + Manifold) that keeps
editing what only exists as triangles. Owning it still means owning the
document model, operation semantics, topology identity, validation behavior
and interaction latency; the kernel evaluates, Carbon decides.

The product loops:

> Open anything. Select the problem. Type the change. Save.

> Sketch, constrain, extrude, fillet, shell; retype anything later.

> Curve through points, loft, sweep, patch, join, thicken.

Owning Photon Geometry means owning the document model, operation semantics,
topology identity, validation behavior, interaction latency, and product
economics. It does not require reimplementing every low-level computational
geometry algorithm.

## Exact modeling core

**CURRENT (2026-11-29).** Alex: "fully rework and overhaul Carbon. I want it
to be both Rhino and Fusion." This section is the contract for exact
documents. Code: `src/cad/` (pure data and the kernel adapter) and
`src/editor_cad.cpp` (the app). Tests: `cad_test` (headless contract),
`tools/carbon_review_session.py --scenario cad` (the same through real
pointer and keyboard events). `cad_check` replays a `.carbon` headless.

### Document

A `cad::Document` is an ordered timeline of features, named parameters,
document units, a rollback marker and per-body display styles. Every number
a feature holds is an `Expr`: the text typed (`40`, `len / 2 + 3`, `15 deg`)
and its last value in millimetres or degrees. Parameters are Exprs that may
name each other; cycles and unknown names fail by name. Bare numbers are
document units in lengths and degrees in angles.

Feature kinds (append-only numbering in the file):

| Family | Features |
|---|---|
| Sketch | Sketch (plane reference + `sketch::Sketch` + fixed loops) |
| Solid from profile | Extrude (distance, symmetric, two sides, through all; taper; new body / join / cut / intersect), Revolve, Sweep, Loft |
| Modify | Fillet, Chamfer, Shell, Draft, Hole (simple, counterbore, countersink), Press Pull, Delete Face (remove and heal), Split |
| Bodies | Combine (join / cut / intersect, keep tools), Mirror, Pattern (linear, circular), Move (copy), Delete, Import (exact STEP/IGES/BREP stored as BREP text) |
| Primitives | Box, Cylinder, Sphere, Cone, Torus |
| Curves (Rhino) | Interpolated, control-point, polyline, circle, arc, helix |
| Surfaces (Rhino) | Loft, Sweep1, Sweep2, Revolve, Extrude curve, Planar, Patch, Edge surface, Offset; Join (sew, closed becomes solid), Cap, Thicken |

A body is named by the feature that made it and a piece index (`B3`,
`B3.1`), never by a list index. Join / Cut / Intersect keep the target's
key; Combine consumes its tools unless told to keep them.

### Names

Every exact face has a stable name derived from history, and every
reference to a face or edge stores that name plus a point hint:

- A face keeps the name of the face it was modified from. A face a feature
  creates is named by that feature: `F3.side.L2` (extruded from sketch line
  L2), `F3.end`, `F7.fillet.<edge>`, `F9.inner.<face>`, `F12.h0.wall`.
- A face that split becomes `name#k`, pieces in positional order; faces that
  merged keep the oldest name.
- An edge is named by its faces, sorted: `F1.front|F1.top`; repeats get
  `#k`.
- Resolution tries the exact name, then the name without piece tags or as a
  prefix, choosing by the hint point. A reference that cannot be resolved
  fails its feature with the name in the message (`EDGE ... IS GONE`).

### Evaluation and publication

`cad::Evaluator` replays the active features (before the marker) in order,
caching the state after each one by a content hash, so retyping a late
feature replays only from there. A feature that fails leaves the state as
it was and the rest still evaluates. Results are validated (BRepCheck plus
ShapeFix when fixable; inside-out solids are turned right way out;
single-solid compounds are unwrapped).

In the app every change is a candidate document: resolve parameters,
evaluate, then publish document, model and tessellation together as one undo
step. A **new** feature that does not build is refused and nothing changes.
An **edit** that breaks a later feature is published and the failure is
shown on its timeline chip and in the status line; `Ctrl+Z` takes it back.

Evaluation runs on the interaction thread (TARGET: a worker, with the last
model shown until the next is ready).

### The mesh commands in an exact document

The interaction is unchanged; the commit is a feature: Chamfer (X) →
Chamfer, Hole (D) → Hole on the picked face, PushPull (P) → Press Pull,
booleans (U) → Combine, Mirror / Split / patterns → their features, Inset →
a sketch on the face plus an Extrude, the gumball / M / R / S / C → Move
(whole bodies), Delete → Delete (objects) or Delete Face (faces). A sketch
pinned with Q references the face by name, so it follows the face.

### Persistence and exchange

`.carbon` is JSON, schema `2photon.carbon/v1`, millimetres and degrees: the
parameters, the timeline, the marker, body styles, and the materials that
came with imported files (read-only, ids from 19 in a body style); imports
carry their BREP text so the file stands alone. It stores no tessellation;
the one exception is a mesh import (`"mesh": true`), whose BREP holds faces
that are only a triangulation, one per object and material group of the
source file, each its own body. Mesh bodies move, hide, take materials and
export (STL); features that need surfaces (booleans, fillets) refuse them. Loading validates every
feature and refuses inputs that name a later feature. Save writes beside
the file and renames over it; Save As never replaces.

Exact export: STEP AP214 (mm), IGES, BREP; STL is tessellated from the exact
bodies at export quality. A STEP/IGES file still opens through the fast
cached mesh viewer; the first exact tool imports it as an Import feature and
says so (picks made on the mesh view are made again on the exact view).

### Known limits (visible in the UI)

- Sketch entities are lines, circles, slots, arcs and splines (all exact; a
  spline is a cubic B-spline interpolating its fit points, natural ends, and
  the kernel builds it from the same poles and knots), plus fixed loops
  (Offset results). No relation constrains a spline's shape: it follows its
  fit points.
- Profile regions: with no picks, the even-odd rule over closed loops; loops
  that cross or branch are split into regions by the kernel. Region picking
  in the viewport is TARGET.
- Fillets and chamfers are constant; draft is a single angle; holes record a
  thread designation but model no thread.
- No live feature preview yet: a feature is seen when it is committed.
- Exact documents are single-part: rails (`.aluframe`) and Workshop
  assemblies stay in their own documents for now.
- Mass properties of bodies with more than 64 faces come from the viewport
  triangulation (within a fraction of a percent); simpler bodies integrate
  exactly. A mesh import has no units: it is read in millimetres.

## Scope

### September 2026 approved extension

Alex explicitly expanded the workshop scope to bounded native NURBS surfaces,
static sourced assemblies, electronics and drawing hand-off while retaining
fast launch and direct editing. These additions do not authorize a general
constraint solver, arbitrary trimmed-surface B-rep solid editing or CAM.
The parametric timeline is a separate follow-up branch after consolidation.
Current implementation and remaining limits are distinguished below.

### November 2026 approved extension: parametric sketch features

Alex explicitly asked (2026-11-21) for a Fusion-style loop: pick a work plane,
draw a sketch, constrain it, extrude it, sketch on the result, repeat, with
every committed feature's parameters re-editable. This authorizes one bounded
addition and nothing wider:

- A first-party 2D sketch with entities (line, circle, slot) and solved
  relations between them: coincident, horizontal, vertical, parallel,
  perpendicular, equal, distance, angle, diameter and radius.
- An ordered list of sketch features (sketch + work-plane reference + extrude
  Add/Cut/Intersect) that replays from the document seed when a parameter
  changes.

It does not authorize arcs/tangency/splines in the solver, an assembly
solver, a reorderable or branching feature tree, general topological naming,
or re-editable history for the direct tools (hole, chamfer, booleans,
patterns, transforms). The normative contract is
[Parametric sketch features](#parametric-sketch-features) below.

### Required operation set

- Transform, copy, and delete bodies and supported sub-objects.
- Create planar polylines, rectangles, circles, arcs, and slots.
- Detect nested closed profiles and reject open or self-invalid profiles.
- Offset and boolean 2D profiles.
- Extrude profiles as Add, Cut, or Intersect.
- Push or pull planar faces by an exact distance.
- Add and modify holes, pockets, slots, bosses, and tabs.
- Chamfer supported straight edges.
- Boolean valid solid meshes.
- Mirror bodies across a plane; linear and circular body patterns.
- Split a body with a plane; delete a face or feature with planar heal.
- Inset a planar face (offset boundary inward, then extrude).
- Validate, undo, redo, save editable intent, and export a manufacturing mesh.

### TARGET tool roster

The complete user-facing modeling tool set. Every tool lowers to the
operation types in the operation model; none requires new architecture.

| Group | Tools |
|---|---|
| Sketch | Work plane (XY/XZ/YZ, planar face, offset), Line/Polyline, Rectangle, Circle, Arc, Slot, Constraints, Offset profile, Trim |
| Create | Extrude (Add/Cut/Intersect), Hole, Pocket, Slot, Boss, primitives (CURRENT) |
| Modify | PushPull face, Offset face, Chamfer, Boolean, Split body, Delete face, Inset face |
| Transform | Move/Rotate/Scale/Copy (CURRENT), Mirror, Linear pattern, Circular pattern |

### TARGET: construction geometry and snap upgrades

- Construction (reference-only) sketch entities: drawn with the existing
  tools plus a modifier, excluded from loop closure, offset, and extrusion.
- Intersection snap (line×line, line×circle) and tangent snap join the
  existing END/MID/CEN chain, so a circle can be centered on the
  intersection of two construction lines and consumed by Extrude or Hole.
  (CURRENT since 2026-11-29 for the object snap: B-rep END/MID/CEN/QUAD in
  exact documents, X/Y/Z tracking lines from placed and rested-on points and
  INT where two cross, and a soft grid snap; `edit_test`, `--scenario snap`.
  The sketcher's own chain is unchanged.)

### TARGET: threads and fasteners

One first-party ISO thread table drives every thread consumer. No thread
feature may introduce a second source of thread dimensions.

- Data: ISO 261 coarse series M1–M10 (M1×0.25, M1.2×0.25, M1.6×0.35, M2×0.4,
  M2.5×0.45, M3×0.5, M4×0.7, M5×0.8, M6×1.0, M8×1.25, M10×1.5), the ISO 68-1
  60° profile, tap-drill diameters (≈ major − pitch), ISO 273 close/normal
  clearance diameters, and ISO 4762 socket-head dimensions first (other head
  standards may follow).
- Tapped holes: `Hole` gains tap parameters (thread designation, pitch,
  thread depth). Typing a thread size (`M5`) where a diameter is expected
  enables tapping and derives the drill diameter from the table. Blind thread
  depth defaults to less than drill depth. Internal threads are modeled
  geometry (ISO 68-1 internal form, helical cut, resolution-controlled),
  never cosmetic-only.
- Tap an existing hole: select a cylindrical hole face, measure its diameter
  (exact where analytic metadata exists, estimated from tessellation
  otherwise — labeled), suggest the nearest standard tap, commit as a typed
  operation.
- Fasteners: `PlaceFastener` generates a real threaded screw solid (helical
  ISO 68-1 external form, validated like any other solid) as a separate body,
  placed on a snapped point or reference and oriented to the face normal.
  Size, pitch, length, and head are operation parameters; pitch defaults from
  the table and remains editable.
- A screw and a tapped hole generated from the same table row must be
  geometrically consistent by construction.

### TARGET: editable operations (parametric-lite)

Committed operations remain editable: select a feature, retype its typed
parameters (diameter, depth, pitch, count, distance), and the document
replays from that operation forward with entity-map reconciliation. This is
the flat `.6p` operation list plus a replay path — explicitly **not** a
dependency graph or reorderable feature tree. For the direct tools this stays
TARGET. Sketch features are the first replayable records and follow their own
contract ([Parametric sketch features](#parametric-sketch-features)): they
keep their sketch, so a dimension or a depth can be retyped later.

### TARGET: derived modifier pass

A fixed, per-body finishing stack applied to derived geometry only — Bevel,
then Subdivide, in that order. Not a reorderable or extensible modifier
system.

- Modifier settings are document state (persisted in `.6p`, undoable) but are
  not geometry operations; the committed operation list stays exact and
  modifier-free.
- Selection, snapping, and operations target base geometry; the modified
  result is what is displayed and exported. Export runs the stack and the
  output must pass mandatory solid validation.
- Bevel: one width plus a convex feature-edge angle rule (per-edge exclusions
  may come later). Recomputed after every commit so new edges pick up the
  bevel automatically.
- Subdivide: a level plus a mode — Smooth (crease-preserving Catmull-Clark
  with crease weight taken from detected feature edges; the default),
  Catmull-Clark (plain), and Simple (flat refinement). No per-edge crease
  painting.
- Modeled thread regions are excluded from both modifiers by default.

### TARGET: inspection instruments

Display-layer features; no document mutation:

- Measure: distance, diameter, angle, and wall thickness under the cursor.
- Mass properties: bounding box, volume, and weight from a material density
  picker.
- Section view: a draggable clipping plane with a capped cut face.
- Compare: open two revisions of a part and overlay added, removed, and moved
  material on the GPU.

### TARGET: import repair

Attempt silent auto-repair of broken imported mesh solids (holes, flipped
normals, non-manifold shells), report exactly what was fixed in the status
line, and fail closed to view-only when unrepairable. Repair happens at
import; it never silently alters a committed document.

### TARGET: hand-off exports

- DXF outline export of a selected planar face (laser/waterjet workflow).
- Text engrave/emboss: font-to-profile, lowered to `ExtrudeProfile` Add/Cut.
- Headless file conversion (`carbon in.step -o out.stl`).
- OPTIONAL: uniform-thickness hollow for printing, evaluated mesh-side (SDF
  offset), always labeled mesh-backed. Dropped if robustness fights back.

### Explicit non-goals

Superseded in part on 2026-11-29: general NURBS surfacing, loft / sweep /
shell / draft and a feature timeline with history are now in scope (see
"Exact modeling core"). What remains out:

- Recreating Parasolid, OpenCASCADE, Rhino, or Fusion feature-for-feature;
  Carbon takes the loops, not the menus.
- Variable-radius blends and continuity-controlled (G2) surfacing tools.
- A 3D / assembly constraint solver. The sketch solver is 2D and covers
  lines, circles, slots, arcs and splines with eighteen relation kinds
  (CURRENT 2026-11-29: tangent, concentric, midpoint, symmetric, fix and
  collinear joined the first twelve), sketch drag, trim and fillet.
- A reorderable, user-extensible modifier or node system.
- Sheet-metal unfolding.
- A general assembly constraint solver, simulation or CAM toolpaths in this
  layer. Static Workshop component records and mesh-based drawing export live
  in their own adapters and use the same geometry/provenance rules.
- Claiming arbitrary edited STEP round-tripping before it is independently
  validated.

The parametric boundary, stated once: a sketch may carry solved relations,
and a sketch feature may be retyped and replayed in order. The only link
between features is the work plane a sketch sits on (an origin plane, a cap
or side face of an earlier sketch feature, or a fixed plane) and the body an
extrusion joins, cuts or intersects. Anything deeper (cascading references to
arbitrary faces and edges, reordering, branching, suppression trees) stays in
Fusion-class tools.

## Status map

| Area | Status | Contract |
|---|---|---|
| Exact timeline document (`cad::Document`) | CURRENT | Features, Expr values, named parameters, marker, body styles; `.carbon` v1 |
| Exact kernel adapter (OpenCASCADE) | CURRENT | Only in `src/cad/kernel_*.cpp`; every feature kind above; validation and fixing |
| Topological naming | CURRENT | History-derived face names, edge names from faces, hint-point resolution; survives upstream retypes in `cad_test` |
| Incremental evaluation | CURRENT | Prefix cache by content hash; failed features leave state unchanged |
| Command line, timeline, feature editor, browser | CURRENT | `src/editor_cad.cpp`; Space opens the command line; Rhino and Fusion command names |
| Exact STEP/IGES/BREP export, exact STEP import | CURRENT | STEP AP214 mm; imports stored as BREP text in `.carbon` |
| Off-thread evaluation and live previews | TARGET | Evaluation is synchronous on the interaction thread |
| Sketch arcs, tangency, splines | CURRENT (2026-11-29) | `src/sketch/sketch.*`: Arc (centre, start, end, CCW) and Spline (interpolating cubic B-spline) entities; Tangent, Concentric, Midpoint, Symmetric, Fix, Collinear relations; `drag`, `trim`, `fillet`, `add_polygon`, `relation_for`; sparse banded solver step; exact arcs `A<id>` and B-splines `N<id>` in `kernel_sketch.cpp`, stable face names; `sketch_test` 347 checks, `cad_test` 122, `--scenario sketch2` on screen |
| `EditMesh` welded mesh and logical topology | CURRENT | Editable CPU mesh; persistent object IDs; logical faces and feature edges; in exact documents the derived tessellation |
| STEP/IGES import | CURRENT | OpenCASCADE tessellation with B-rep face/solid IDs retained |
| `GeometryOp` boundary and evaluator | CURRENT | Typed ops + stable failure codes in `src/geom/`; `geom::evaluate` is pure, validated, timed; UI never calls Manifold directly |
| Robust 3D booleans and extrusion | CURRENT | Manifold v3.5.2 (pinned) behind the adapter; face/material provenance via faceID; face coalescing preserves selection identity |
| Solid ops: hole, pocket/boss/inset, chamfer, split, mirror, patterns | CURRENT | All lower to the operation set; failures leave the document untouched |
| Profile drawing and offsets | CURRENT | Viewport sketch loops (line/rect/circle/arc/slot); Clipper2 offset + 2D boolean via CrossSection |
| PushPull | CURRENT | Planar faces on closed solids commit as exact `OffsetFace`; mesh cap-and-sidewall fallback otherwise (labeled) |
| Mandatory solid validation | CURRENT | Closed-2-manifold, winding, finite, volume checks on every solid-op commit |
| GPU transform preview | CURRENT | Pointer motion does not repeatedly upload geometry |
| Undo/redo and recovery | CURRENT | Whole-mesh revisions, atomic cancel, source file preserved |
| Manufacturing/viewer mesh exports | CURRENT | STL/PLY/OBJ/OFF/GLB/3MF; preserve mesh-backed status; full scene metadata round-trip is not claimed |
| Additional mesh imports | CURRENT (2026-11-29) | glTF 2.0 `.gltf`/`.glb` (cgltf), COLLADA `.dae` (pugixml), USD `.usd/.usda/.usdc/.usdz` (tinyusdz/Tydra), 3MF, FBX (ufbx), 3DM (openNURBS), PLY with colours, OFF; node transforms; declared units converted to mm (glTF metres, DAE `<unit>`, USD `metersPerUnit`, 3MF `unit`, FBX), up axis to +Z; one object per node / build item / 3DM object; Draco/meshopt glTF and animation refused or ignored by name; `src/mesh_import.*`, `src/import_*.cpp`, `format_material_test` |
| Frame component persistence | CURRENT | `.aluframe/v2` names/groups plus project-owned evaluated mesh snapshots; preserves free-part placement/materials; scoped to Frame workspace, not exact B-rep or general `.6p` history |
| Off-thread cancellable commits | TARGET | Commits currently run synchronously on the interaction thread |
| `.6p` document / operation persistence | TARGET | Imported base plus reversible operation revisions on disk |
| Double-precision canonical model | TARGET | Op parameters are double; `EditMesh` carrier is float; render floats become a derived cache |
| Delete-face with planar heal | TARGET | Current face delete is a mesh-level removal without healing |
| Analytic surface metadata | TARGET | Plane/cylinder/cone and line/circle data retained where available |
| Sketch intersection and orthogonal helpers | CURRENT | Finite 2D segment intersections, plane-local snap coordinates and exact length/orthogonal helpers; full tangent/constraint solving remains TARGET |
| Construction sketch entities | CURRENT | Reference-only paths are excluded from closed profile extrusion; plane-local intersections and orthogonal helpers are available |
| Parametric sketch (entities, relations, solver) | CURRENT (first slice) | Lines, circles and slots with coincident, horizontal, vertical, parallel, perpendicular, equal, distance, signed X/Y offset, angle, diameter and radius relations; deterministic least-change solve; degrees of freedom reported; conflicting and redundant dimensions refused |
| Sketch features and replay | CURRENT (first slice) | Ordered sketch + plane reference + extrude New body/Add/Cut/Intersect records; retype a dimension or depth and the list replays from the seed as one undo step; a failed replay publishes nothing. Flat list, no reordering, replay on the interaction thread |
| `.carbon-part` persistence | CURRENT (first slice) | Native JSON of the sketch-feature list in millimetres; validated load and replay; `#F<id>` body references for Workshop; not for parts that start from an imported body |
| Tangent snap, arcs and tangency in the solver | CURRENT (solver) / TARGET (snap) | Arcs and tangency are solved (see above); A while drawing a line makes a tangent arc; there is no tangent *snap* to an arbitrary curve yet |
| Thread table and tapped holes | TARGET | One ISO 261/68-1/273 table; `Hole` tap parameters; modeled internal threads |
| Tap existing hole | TARGET | Measure cylindrical face, suggest nearest standard tap, typed op |
| Fastener placement | TARGET | `PlaceFastener` threaded screw solids as separate bodies |
| Editable committed operations (direct tools) | TARGET | Select feature → retype parameters → replay from `.6p` history; sketch features are covered by their own rows above |
| Derived modifier pass (Bevel, Subdivide) | TARGET | Fixed per-body stack on derived geometry; crease-preserving subdivision |
| Mesh measurements | CURRENT | Object/selection inspector dimensions are derived from the actual editable mesh |
| Remaining inspection instruments | TARGET | General measure workflow, mass properties, section view and revision compare |
| Native NURBS data/evaluator/editor | CURRENT | F5 opens a bounded control-net editor; double-precision untrimmed rational B-spline curves/surfaces in `src/nurbs.*`; clamped degree 1-5, positive weights, derivative evaluation and derived tessellation; not imported B-rep editing |
| Workshop component bridge | CURRENT | Supplier records, pin/net/route/mate metadata, sourced BOM and explicit background local-CAD materialization; solid ownership maps are invalidated by direct geometry edits; component-tree edits (pose, parent, link, visibility) keep the view bound |
| Recorded cable display | CURRENT | `rechner/route_display.*` derives round tubes at recorded outer diameter, resolves host poses, checks single-wire pin endpoints and rounds recorded bends; shared routes are bundle envelopes; no conductor packing, obstacle clearance or fabrication acceptance |
| Workshop structured authoring | CURRENT | Full native JSON read/validated replacement with expected record revision, one complete metadata undo entry and atomic failure; stale viewport ownership is cleared until explicit materialization; electrical/manufacturing findings remain separate audit results |
| Material and wire palette | CURRENT | Nineteen stable presets: original eight, three relative-radiance emitters and eight non-emitting insulation colors; arbitrary source colors remain metadata with an explicit neutral display fallback |
| Imported materials (OBJ/MTL, glTF, DAE, USD, 3MF, FBX, 3DM, PLY colours) | CURRENT | Read-only `EditMesh::imported_materials` (ids 19–255, one table per document, merged on append, past 237 merged by colour with a note); glTF metallic-roughness, COLLADA lambert/phong/blinn, UsdPreviewSurface and `displayColor`, 3MF base materials and colour groups, FBX PBR maps, 3DM render materials or display colours; every topology op and the Manifold evaluator carry the ids; an imported material boundary stays a logical-face boundary; raster and path tracer read the same table; textures flattened to their mean colour (no UVs), opacity stored but drawn opaque; persisted by undo, recovery (`6PREC3`), `.carpart` (`CARPART2`) and, in exact documents, `Document::materials` in `.carbon`. A coloured PLY dropped into an exact document becomes one body per colour bin (an exact mesh body carries one material) |
| Electrically gated emission | CURRENT | Recorded powered emitters plus explicitly bound source solids drive relative emissive appearance; no calibrated photometry |
| Technical drawing export | CURRENT | 11x17 PDF/SVG aligned orthographics and overall mesh dimensions, notes/BOM continuation, 5K technical views; no fabricated machining tolerances or approvals |
| Local MCP boundary | CURRENT | Opt-in same-user transport invokes actual App handlers with revision/validation rules; no simulated document fallback |
| Import auto-repair | TARGET | Silent repair with status report; fail closed to view-only |
| Hand-off exports | TARGET | DXF face outline, text engrave, headless conversion CLI |
| Hollow for printing | OPTIONAL | Mesh-backed SDF offset, always labeled |
| Exact supported STEP export | CURRENT | From exact documents (see above); mesh documents still export meshes only |
| Parasolid backend | OPTIONAL | Must not block or define the core product |

## Canonical document

### TARGET: `GeometryDocument`

A document contains:

- Immutable imported source information and a content fingerprint.
- Explicit document units.
- One or more base bodies.
- Stable entity IDs for bodies, faces, loops, edges, and vertices.
- An ordered list of committed `GeometryOp` revisions.
- Optional derived caches: evaluated mesh, render mesh, feature lines, BVH,
  thumbnails, and export artifacts.

The imported source is never overwritten by default. A `.6p` document or
sidecar stores editable intent and enough provenance to detect a changed or
missing source. Derived caches may be discarded and rebuilt.

### Numeric representation

- Canonical positions, dimensions, axes, planes, and operation parameters use
  double precision.
- Unit conversion happens at the document boundary, never opportunistically
  inside an operation.
- Vulkan render vertices may remain single precision after rebasing near the
  model origin.
- Tolerances are explicit, scale-aware, and recorded in diagnostics. Do not
  scatter anonymous epsilon constants through modeling code.

### Topology and identity

The target topology is a solid/shell/face/loop/half-edge/vertex graph or an
equivalent representation with the same guarantees:

- Every boundary loop has explicit order and orientation.
- Every manifold edge has exactly two incident oriented sides.
- Entity IDs survive unaffected local edits.
- An operation returns an old-to-new topology map for selection continuity,
  material ownership, undo, and later operations.
- Global reclassification must not renumber unrelated faces or bodies.

Triangles remain the universal evaluation and rendering representation, but
triangle indices are not user-facing identity.

### Analytic metadata

When an importer exposes exact geometry, supported faces and edges retain:

- Plane origin and normal.
- Cylinder or cone axis, radius, and angle.
- Sphere center and radius.
- Line, circle, and arc parameters.
- Source B-rep entity identity.

Unsupported free-form geometry remains an opaque exact source reference plus
a tessellated edit boundary. The UI must distinguish supported exact edits
from mesh-backed approximations.

## Operation model

Every committed edit is a typed, serializable operation with explicit units
and target IDs. Initial operation types are:

```text
TransformBodies(ids, matrix)
DeleteEntities(ids)
ExtrudeProfile(profile, frame, distance, Add|Cut|Intersect)
OffsetFace(face_id, distance)
Hole(frame, diameter, depth|Through, Add|Cut)
Pocket(profile, frame, depth)
ChamferEdges(edge_ids, distance)
BooleanBodies(lhs_ids, rhs_ids, Union|Difference|Intersection)
SplitBody(body_id, plane)
```

TARGET additions (thread and hand-off work):

```text
Hole(..., tap?: {thread, pitch, thread_depth})
TapHole(face_id, thread, pitch, thread_depth)
PlaceFastener(frame, size, pitch, length, head)
Hollow(body_ids, thickness)              // OPTIONAL, mesh-backed
```

Text engraving lowers to `ExtrudeProfile` with a font-derived profile.
Measure, mass properties, section view, and revision compare are display-layer
instruments, not operations. Modifier (Bevel/Subdivide) settings are document
state, not operations.

Commands such as PushPull, Slot, Boss, Tab, Inset Face, Delete Face, Mirror,
and the linear/circular patterns are product-level conveniences that lower to
these operations when possible (Mirror and patterns lower to body duplication
plus `TransformBodies`, optionally followed by `BooleanBodies`). The operation layer, not the UI,
decides whether the requested edit is supported and valid.

An operation result contains:

- Success or a stable failure code.
- A new immutable model revision.
- Old-to-new entity mappings.
- Affected bounds for local cache rebuilds.
- Validation and timing diagnostics.

Failure never partially mutates the committed document.

## Parametric sketch features

**CURRENT first slice (2026-11-21).** This section is the contract for the
one parametric path Carbon has. Code lives in `src/sketch/` (pure, headless,
double precision) and is driven by `src/editor_sketch.cpp` and
`src/editor_part.cpp`. `sketch_test` and `part_test` cover the solver, the
text grammar, replay, plane references and the file format; the `sketch` and
`boxlight` scenarios of `tools/carbon_review_session.py` drive the same path
with real pointer and keyboard events.

Known limits of this slice, each one visible in the UI rather than hidden:

- No patterns in the solver, and no relation on a spline's shape. Offset
  results extrude as fixed loops; Trim now cuts entities at their crossings
  and keeps them parametric (CURRENT 2026-11-29).
- One sketch is open at a time and is extruded straight along its normal: no
  draft, revolve, sweep or loft.
- The feature list is flat and ordered. A feature cannot be reordered, and it
  cannot be removed while a later one sketches on it or targets its body.
- Fillets, chamfers, holes and patterns from the direct tools are not
  features: using one detaches the list (see below).
- Features drawn on an imported body replay in the session but cannot be
  saved as `.carbon-part` yet.
- Replay runs on the interaction thread; a long list blocks for its duration.

### Sketch

A sketch lives on one work plane in plane-local millimetres.

- **Points** carry the only free coordinates. The plane origin `O` is a fixed
  point every sketch has.
- **Entities:** line (two points), circle (centre point, radius), slot (two
  centre points, width). An entity may be construction-only: it takes part in
  relations and snapping and never in a profile. Arcs are not entities; a
  polyline that contains an arc, and every Offset/Trim result, is kept as a
  fixed loop beside the entities.
- **Relations:** coincident (point–point, point–line), horizontal and
  vertical (a line or two points), parallel, perpendicular, equal (two lines
  or two circles), distance (line length, point–point, point–line, and the
  signed X or Y offset between two points), angle (two lines), diameter and
  radius (circle; slot width). Dimensions are driving: the typed value is the
  geometry.
- **Solve:** damped least squares on the residuals with a minimum-norm step,
  so geometry that is not constrained stays where it was drawn. The solve is
  deterministic for the same sketch. Convergence means every residual is
  below `1e-9 × max(1 mm, sketch extent)`. Degrees of freedom are the unknown
  count minus the Jacobian rank and are reported, never hidden.
- **Refusal:** a relation that the solver cannot satisfy together with the
  existing ones is not added; the sketch keeps its previous state and the
  status line says so. A solved sketch is never left partly updated.
- **Profile:** closed chains of non-construction lines (every joint shared by
  exactly two lines), circles and slots become loops; nesting and winding are
  normalized by the existing profile code. Open chains are reported and left
  out. Circles and slots are tessellated to the profile chord tolerance at
  evaluation time; the committed solid is a mesh, not an analytic B-rep.

### Work plane

A sketch is pinned to its plane when the plane is picked and stays there
until the sketch is finished or discarded. A plane reference is one of:

- an origin plane (XY, XZ or YZ);
- the start or end cap of an earlier sketch feature;
- the side face swept from one line of an earlier sketch feature;
- a fixed plane (any other planar face: the frame is captured as numbers and
  does not follow later edits; the UI labels it FIXED);

each with a typed offset along the plane normal. Cap and side references are
resolved from the earlier feature's own sketch and depth at replay, so a
sketch on the top of a block follows the block when its height is retyped.
Picking a face never guesses: a face that does not coincide with a cap or
side of a sketch feature becomes a fixed plane. A face is named after the
feature that made it: only a new body owns the face on its own sketch plane
(an add or a cut starts on a face an earlier feature made), and a through cut
has no end cap.

### Feature

```text
SketchFeature(id, name, plane, sketch, fixed_loops,
              distance | Through, Add|Cut|Intersect|NewBody, targets, material)
```

A feature lowers to one `ExtrudeProfile` operation. Targets are recorded as
the feature that created the body (or a seed body id), never as a raw id of a
body another feature made. `Through` (Cut and Intersect) spans the targets
completely along the plane normal, both ways, and is resolved at replay from
their bounds, so it stays through when a target grows. A cut that removes
nothing is refused (`NoEffect`), so a hole that misses after an upstream edit
is reported instead of silently vanishing.

### Replay and publication

Replay evaluates every feature in order from the document seed (the mesh that
existed before the first feature; empty for a document that started from a
sketch) through `geom::evaluate`. Editing a dimension, a depth or a mode
builds a candidate list, replays it, and publishes mesh and list together as
one undo entry. A solver refusal, an open profile, a missing target or an
evaluator failure publishes nothing and names the feature. Replay currently
runs on the interaction thread (see off-thread commits in the status map).

A committed edit that does not come from the feature list (a direct tool, a
transform, a delete) detaches the list: the mesh stays, the features stop
being editable, and the UI says so. Undo restores the attached state. The
exception is a material assigned to a body a feature created, which is stored
on that feature.

### Persistence

`.carbon-part` is JSON: schema `2photon.carbon-part/v1`, units `mm`, the
feature list with sketches, relations, plane references and extrude
parameters. Save As refuses an existing path; Save rewrites the document's own
file by writing beside it and renaming over it. The file is validated
completely on load and replayed before anything is published. It stores no
mesh. A part that has no name takes the name of the file it is first saved
as. A document whose seed is not empty cannot be saved as `.carbon-part` in
this slice.

One body of a part can be read elsewhere as `file.carbon-part#F<id>`, where
`<id>` is the feature that created the body: Workshop components use this as
their geometry (docs/WORKSHOP.md). `part_check file.carbon-part [--json]`
replays a part headless and prints its feature and hole table.

## Backend boundary

UI and command code must not call a third-party geometry API directly. They
submit typed operations to a narrow backend interface conceptually equivalent
to:

```cpp
class GeometryBackend {
public:
    virtual Preview preview(const ModelRevision&, const GeometryOp&) = 0;
    virtual OperationResult commit(const ModelRevision&, const GeometryOp&) = 0;
};
```

The first implementation is Photon Geometry's own document/topology layer
with permissively licensed components behind it:

- [Manifold](https://github.com/elalish/manifold), Apache-2.0: robust manifold
  solid-mesh booleans, extrusion evaluation, parallel execution, and source
  surface/property tracking.
- [Clipper2](https://github.com/AngusJohnson/Clipper2), BSL-1.0: 2D polygon
  clipping and offsets. Do not rely on its triangulator until the pinned
  version has independent adversarial tests.
- [OpenCASCADE](https://dev.opencascade.org/), LGPL-2.1 with additional
  exception: existing STEP/IGES ingestion and a possible supported-geometry
  export bridge. Proprietary distribution must satisfy its notice and
  relinking obligations.
- [OpenSubdiv](https://github.com/PixarAnimationStudios/OpenSubdiv),
  Apache-2.0 (TARGET): crease-preserving subdivision for the derived modifier
  pass only; it never evaluates committed geometry.

The thread table and DXF writer are first-party. Font outlines for engraving
come from a permissively licensed component (e.g. stb_truetype) behind an
adapter.

New dependencies must be pinned to reviewed releases or commits, isolated
behind adapters, and accompanied by a license/redistribution note. No copyleft
dependency may be added to the core without an explicit product decision.

Parasolid is an optional future backend for customers who require broader
exact B-rep compatibility. No core command, file, or workflow may require it.

## Preview, commit, and validation

### Preview

- Pointer motion updates GPU state or disposable derived geometry.
- Preview must remain at display-frame rate for supported common operations.
- Preview may be approximate if visibly identified, but typed dimensions and
  committed output may not silently inherit that approximation.
- Starting, canceling, or replacing a preview does not create an undo step.

### Commit

1. Resolve target IDs against the current revision.
2. Normalize units and validate operation parameters.
3. Execute on a copy or immutable revision.
4. Validate topology and numeric output.
5. Produce entity mappings and affected bounds.
6. Atomically publish the revision and one undo entry.
7. Rebuild only affected caches where practical.

Longer work runs off the interaction thread and remains cancellable. A command
must never freeze the viewport while appearing idle.

### Mandatory solid validation

For operations advertised as producing a closed solid:

- Positions and parameters are finite.
- Triangles are nondegenerate within the declared tolerance.
- Every oriented edge has exactly one opposite mate.
- Winding is consistently outward and signed volume is positive.
- No body is accidentally empty.
- Materials, body IDs, and logical-face provenance remain valid.
- The result is deterministic for the same source, operation, and tolerance.

Unsupported, non-manifold, self-intersecting, or tolerance-ambiguous results
fail closed and preserve the previous revision.

## Performance contract

"Ridiculously fast" is an engineering requirement, not marketing copy.

- Hover, selection, snapping, and normal previews target the active display's
  frame budget; they may not trigger full topology reconstruction.
- A common operation on a representative part of up to 100,000 triangles
  targets a sub-100 ms commit. Slower commits move to a cancellable worker and
  report progress immediately.
- Undo/redo swaps revisions and derived-cache handles rather than replaying the
  entire command history synchronously.
- Geometry work reports timing by phase: preparation, intersection,
  triangulation, validation, mapping, and cache rebuild.
- Performance changes are evaluated against a committed micro-edit benchmark
  corpus, not a single friendly primitive.

These are targets, not permission to skip validation. Correctness failures are
never hidden to win a benchmark.

## Implementation order

### P0 — operation boundary and evidence

- Add `GeometryOp`, `OperationResult`, stable failure codes, and model revision
  ownership without changing current UI behavior.
- Establish a micro-edit benchmark and adversarial geometry corpus.
- Add reusable solid/profile validators and timing instrumentation.
- Integrate a Manifold spike behind an adapter and prove union, difference,
  intersection, provenance, cancel, undo, and export on representative files.

### P1 — lightweight profiles

- Work-plane selection and local 2D coordinates.
- Polyline, rectangle, circle, arc, and slot creation.
- END/MID/CEN/intersection/tangent snapping where applicable.
- Closed-loop classification, nesting, 2D boolean, and offset.

### P2 — extrude and common shop changes

- Extrude Add/Cut/Intersect with exact typed depth.
- Hole, pocket, slot, boss, and tab conveniences.
- Planar PushPull lowered to OffsetFace or an extrusion/boolean operation.
- `.6p` operation persistence and 3MF manufacturing-mesh export.

### P3 — direct-edit quality

- Straight-edge chamfer.
- Analytic STEP face/edge metadata retention.
- Local affected-region rebuilds and stable selection mapping.
- Repair guidance for invalid imported mesh solids.

### P4 — optional precision bridge

- Supported analytic B-rep reconstruction and STEP export through
  OpenCASCADE, or a licensed backend if commercially justified.
- Broader operations are added only when real customer edits require them.

P5–P10 are the approved TARGET roadmap. They assume the unfinished P2/P3
items land where they are prerequisites: `.6p` persistence before P7, worker
offload before any P6/P8 commit that can exceed the interaction budget. P4
stays opportunistic and last.

### P5 — construction geometry and snap upgrades

- Construction polylines excluded from loop closure, offset, and extrusion.
- Intersection (line×line, line×circle) and tangent snaps in the snap chain.
- The circle-at-intersection → Hole/Extrude path exercised end-to-end.

### P6 — threads and fasteners

- First-party ISO thread table (261 pitches, 68-1 profile, 273 clearances,
  4762 heads) unit-tested against published values.
- Helical thread solid generator (internal and external form,
  resolution-controlled) validated on the benchmark corpus.
- `Hole` tap parameters and the `M<size>` entry path; `TapHole` on measured
  cylindrical faces; `PlaceFastener` as separate bodies; tap-drill and
  clearance presets in the Hole command.

### P7 — editable operations

- Requires `.6p` persistence. Selecting a feature surfaces its committed
  operation parameters in the sidebar; an edit replays the operation list
  from the changed revision with entity-map reconciliation and one undo
  entry.

### P8 — derived modifier pass

- Bevel modifier: convex-edge angle rule plus width, recomputed per commit,
  base-geometry selection preserved.
- Subdivide modifier behind an OpenSubdiv adapter: Smooth (feature-edge
  creases), Catmull-Clark, Simple.
- Export runs the stack and re-validates; thread regions excluded by default.

### P9 — inspection and repair

- Section view: clipping plane with capped cut face.
- Measure and mass properties with a material density picker.
- Import auto-repair with status reporting and view-only fallback.
- Revision compare overlay.

### P10 — hand-off

- DXF planar-face outline export; text engrave/emboss; headless conversion
  CLI.
- OPTIONAL hollow (mesh-backed SDF offset) if robustness holds.

## Acceptance criteria for a new geometry operation

An operation is not complete until it has:

- Direct manipulation and exact numeric entry.
- Cancel with bit-for-bit restoration of the prior committed revision.
- One-step undo and redo.
- Stable selection/entity mapping for unaffected geometry.
- Valid output on the benchmark corpus.
- Tests for coplanar, tangent, near-coincident, tiny, large-coordinate,
  reversed-winding, multiple-body, and intentional failure cases.
- Timing output and no interaction-thread stall for slow cases.
- Documentation that distinguishes exact, analytic, and mesh-backed behavior.

## Commercial boundary

Photon Geometry's independence improves gross margin and negotiating leverage,
but the sellable advantage is workflow speed. Do not delay the product by
chasing completeness. A third-party precision kernel may be added as a paid or
enterprise backend without changing Carbon's default interaction model.
