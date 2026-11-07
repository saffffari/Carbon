# Aluframe — parametric aluminum-profile construction in Carbon

**CURRENT:** Frame is integrated in the Carbon working tree. The September
2026 consolidation is explicitly authorized; final commit and verification
status belong in [docs/CONSOLIDATION.md](docs/CONSOLIDATION.md).

This document is authoritative for the Frame system. It extends — never
overrides — [GEOMETRY.md](GEOMETRY.md), [DESIGN.md](DESIGN.md), and
[AGENTS.md](AGENTS.md).

## Mission

Design a T-slot aluminum-extrusion frame (item-compatible), mount your real
parts onto it, and walk away with a cut list and an order you can paste into
the supplier's shop — in one tool, at Carbon speed.

> Drag a rail. Snap a bracket. Mount your part on the slot. Export the BOM.

Frame combines profile records, imported parts and a sourcing-aware cut list
in Carbon's existing direct-edit workflow.

## Scope decision (recorded)

AGENTS.md forbids broadening Carbon toward assemblies "without an explicit
user decision." That decision was made by Alex on **2026-07-30** for this
branch: Carbon gains a **Frame workspace** — rails, connectors, and mounted
parts as a lightweight assembly layer.

Alex's September 2026 decision also authorizes static sourced assemblies,
electronics, bounded native NURBS surfaces and technical drawing export.
Those separate modules retain the boundaries in GEOMETRY.md. A general
constraint solver and feature history are not part of this consolidation.

## What "parametric" means here

A rail is **not a mesh**. It is a record:

```text
rail = { profile: "item-8-4040", length_mm: 480.0, frame: {origin, axis, roll} }
```

- The cross-section is generated analytically (lines + arcs, double
  precision) from the profile's catalog parameters into a `geom::Profile`.
- The solid is evaluated through the existing Photon Geometry boundary
  (`ExtrudeProfile` → Manifold). The triangle mesh is a **derived cache**,
  exactly as GEOMETRY.md requires.
- Editing a rail's length or profile regenerates the solid from the record;
  it never offsets or stretches baked triangles.

Rails use analytic profile parameters and a typed length; their evaluated
solids remain meshes. Native rational surfaces are a separate bounded editor
and do not change the representative status of rail cross-sections.

Connectors and mounts are records too. `.aluframe` (below) is the parametric
store; the `EditMesh` solids it materializes are disposable and rebuilt on
load. This deliberately does not wait for `.6p` operation persistence
(TARGET P2): Frame documents are self-contained.

## Catalog (the item reference)

`data/aluprofile/catalog.json` — flat, human-readable, first-party schema
`2photon.aluframe-catalog/v1`. Article numbers, dimensions, weights, and
prices reference **item Industrietechnik** (item24.com) so the BOM is
directly orderable. The geometry parameters are ours; the section we
generate is a **representative** T-slot section (correct module, slot width,
lip, core bore), not item's manufacturing drawing. BOM mass uses the
catalog's published kg/m, never the model's computed volume.

Initial roster (Line 8 first, the workhorse; Line 6 for light frames):

| Kind | Entries |
|---|---|
| Profiles | 8 40×40 natural (+ light), 8 40×80, 8 80×80, 6 30×30 |
| Connectors | Angle bracket set 8 40×40 and 80×80; standard fastening set 8; cube connector 8 40×40 / 6 30×30, end cap 8 40×40 / 6 30×30, leveling foot D40 / D30 (cube, cap and foot carry no article number yet: `verified: false`, price unknown) |
| Hardware | T-slot nuts 8 St M4/M6/M8; button/socket screws; caps 8 40×40 |

Each profile entry includes `key`, `name`, `article_no`, `verified` (false
until checked against item's shop), `product_url`, `technical_drawing_url`,
`price_eur_m`, `price_captured_at_utc`, `price_region`, `weight_kg_m`, and
section parameters. Hardware uses `price_eur`. Anyone can add entries —
it's a text file. Other vendors (Bosch Rexroth, 80/20) are future catalog
files, not future code.

**CURRENT:** Each rail captures an immutable supplier/SKU/link/price evidence
snapshot. Existing v1/v2 records without it use a visibly labeled catalog
fallback until saved; later catalog edits do not change a captured price.
Length edits recompute the cut cost from the retained EUR/m unit price.
The shipped public catalog has no numeric prices: zero means **unknown**,
not free. The right inspector reports that distinction, capture date and
region. Frame BOM and Workshop migration consume the same saved evidence.

Verified references include [Profile 8 40x40](https://www.item24.com/en-us/profile-8-40x40-natural-2603),
[Profile 8 40x40 light](https://www.item24.com/en-de/profile-8-40x40-light-natural-2633)
and [Profile 8 80x40](https://www.item24.com/en-ch/profile-8-80x40-natural-2604).
Their official drawing links are retained in the catalog. Linking a drawing
does not establish that Carbon's generated section exactly reproduces it.

## Document model

`src/alu/doc.hpp` — `AluDoc`, owned by the app alongside `emesh_`:

```text
AluRail      { id, profile_key, length_mm, frame, sourcing_snapshot }
AluConnector { id, catalog_key, joint: {rail_a, end_a, rail_b, face}, frame }
AluMount     { id, source_path, bolt: [{local_frame, dia_mm, thread}],
               rail_id, slot: {face_index, slot_index}, t_mm, flip }
```

- Every entity materializes as one or more solids in the single `EditMesh`;
  the mode keeps an `alu_id ↔ solid_id` map and regenerates through
  `commit_geom_op` (one undo entry per user action, atomic, validated).
- Joints are **recorded placements, not live constraints**. Moving a rail
  does not solve or cascade; dependent connectors re-seat at commit time and
  report if they no longer fit (`JOINT GONE — BRACKET UNSEATED`).
- Mounted parts keep their source file untouched (the original is sacred);
  the mount stores the path plus placement.

## File format

`.aluframe` — flat JSON, schema `2photon.aluframe/v2` (v1 still opens): units (mm), the
records above, active profile, and the catalog file it was built against.
Double-click opens it in Carbon (MIME + desktop entry ride the existing
packaging). Loading regenerates rails and restores component snapshots; legacy mount sources
are re-imported by path. Missing geometry rejects the load and preserves the
previous open document.

JSON in/out is a first-party ~200-line strict-subset reader/writer
(`src/alu/jsonio.*`) — no new third-party dependency for a text format we
control.

## Interaction (DESIGN.md language)

Frame tools live in the existing modal-command system. The sidebar has a
FRAME section for profile selection and BOM. Slot centerlines draw as
hairline guides via the line renderer;
snapping reuses the global chain (slot centerlines join as first-class
candidates, priority between MID and CEN).

| Input | Action |
|---|---|
| `W` | Rail run: click start → drag along an axis (the axis follows the drag; a snap only sets the length when it lies on that axis), live `RAIL 480 MM` readout, type exact, Enter. RAIL stays armed: click the next start (end/mid snaps on the rail you just laid), `Esc` ends the run |
| `Enter` in a rail run | Seats an angle-bracket set on the newest open joint and keeps RAIL armed: lay, Enter, lay, Enter |
| `W` on a selected rail | Re-enter length (regenerates — parametric, not PushPull) |
| `J` | Bracket: seats an angle-bracket set on the next open butt joint (orange markers), one undo step each |
| CONNECT `ANGLE` `CUBE` `CAP` `FOOT` (sidebar) | Connector palette for the active profile line. ANGLE: click an orange joint marker (or Enter for the newest). CUBE / CAP / FOOT: click a rail end (candidate ends show as small squares); the part seats on the end face and extrudes outward. Stays armed; `Esc` ends |
| `Alt+D` / GAP | With two parallel rails selected (shift-click the second): reads the clear gap between their facing surfaces, type the new gap, Enter moves the second rail. One undo step; mounts riding the moved rail are released |
| FUNCTION `FIXED` `SLIDES` `POWERED` (details panel) | One-word tag on a rail or connector. Recorded in the document, shown in the headline and as its own BOM line; it never changes geometry |
| `N` | Mount: click circular hole edge(s) on an imported part → `BOLT M6 Ø6.4` per point (type to override) → Enter → click a T-slot → part seats, drag slides along slot, Enter commits |
| Drag mounted part | Constrained slide along its slot (t-parameter), collision nudge |
| `Del` | Delete rail/connector/mount record + its solids (one undo step) |

Decisions, not forms (`TAP M5×0.8?` precedent). Hole diameter → thread guess
uses ISO 273 clearance ranges (M4/M5/M6/M8); the guess is typed over freely.
Collision handling is a warning + slide-to-clear nudge along the slot axis
(AABB first, exact later) — never a silent reposition.

## BOM and ordering

Live in the sidebar; exported on demand:

- `frame.bom.csv` — `article_no;qty;description;cut_mm;verified` — cut rails grouped
  by profile, length and sourcing snapshot; brackets/nuts/screws/caps counted from records.
  This pastes into item's quick-order / direct-entry basket.
- `frame.bom.md` — human cut list with per-line prices and totals where the
  catalog knows them, and a `VERIFY` mark on any unverified article number.
- Every mount bolt point contributes its T-nut + screw automatically.

## Function tags

`function` on a rail or connector is one of `fixed`, `slides`, `powered` (or
absent). It is a label for intent — a pedal deck that slides for guests, a
rail that carries power — that the BOM groups by (a sliding rail is its own
line even at the same cut length) and the Workshop can read. It is not a
constraint and moves nothing. Unknown tags are refused on load.

## End connectors

Cap, cube and foot records reuse `AluConnector` with `rail_b = 0`: they seat
on `rail_a`'s `end_a` face, placed by `end_connector_placement` (origin on the
end face, axis outward, rolled so the part's a×b footprint follows the rail
section's w×h). The solid is the part's rectangle (foot: Ø a disc) extruded by
`t_mm` outward. A foot is therefore a post-end part; casters and feet under a
horizontal rail are mounts on the bottom slot, not end connectors.

## Non-goals (this branch)

- Constraint solving and force/deflection analysis. Technical drawing export
  is a separate current module; see [docs/DRAWINGS.md](docs/DRAWINGS.md).
- Miter cuts and rotated (non-axis-aligned) rails beyond the 90° joint set —
  TARGET after the axis-aligned loop is airtight.
- Thread *detection* from mesh geometry (user picks the hole edge; the ISO
  table guesses the size).
- Live item price/stock sync. The catalog is a text file, updated by hand.
- Automatic bracket strength selection.

## Implementation order

1. **A0 — core, headless** *(CURRENT)*: catalog load, section generator
   (valid `geom::Profile`), rail solid through `ExtrudeProfile`, `AluDoc` +
   `.aluframe` roundtrip, BOM aggregation + CSV/MD writers. `tools/alu_test`
   covers these records and sourcing invariants; current run evidence belongs
   in the consolidation record.
2. **A1 — rails in the viewport** *(CURRENT)*: `W` command (`G` was taken by
   the grid toggle), axis lock + live length readout, typed exact length,
   parametric re-length via anchored 1D scale, FRAME sidebar section with
   profile cycler.
3. **A2 — joints + connectors** *(CURRENT)*: end-on-face joint detection,
   open-joint markers, `J` seats angle-bracket sets (roomy-side selection,
   support-exact leg offsets), hardware into BOM.
4. **A3 — mounts** *(CURRENT)*: `N` — circular-edge pick → bolt points
   (thread guessed from ISO 273 ranges), slot seating, slide drag, typed
   `t`, AABB collision **warning** (auto-nudge stays TARGET).
5. **A4 — polish** *(CURRENT except noted)*: FRAME panel BOM line,
   `.aluframe` in the open/save dispatch and MIME registration, BOM export
   button. `--bom` headless CLI flag stays TARGET (the `SIXP_ALU_BOM` env
   hook covers smoke tests).

### Mixed components and folders (CURRENT, 2026-09-10)

Version 2 frame documents add named free-component records and slash-separated
folder paths. Rails keep their analytic profile/length records. Imported parts
remain evaluated meshes; Save writes immutable `.carpart` geometry snapshots
into a sibling `<project>_assets/<revision>/` directory and atomically publishes
the manifest. Keep that directory with the project. Original source assets are
preserved. Version 1 files still open; older Carbon builds reject version 2
rather than silently dropping components.

The snapshot retains current placement, materials, and logical mesh topology,
including free moves and edits. A mounted part's snapshot takes precedence over
legacy source-frame reseating. Missing/corrupt part geometry rejects the load
and keeps the previous document. Rename/group fields currently live in the
project records; folders expand/collapse in the tree and their context menu
shows/hides a group. Inventory and fit-pending groups can remain hidden without
being omitted from Save. This is a lightweight frame workspace, not a general
assembly constraint solver or editable B-rep format.

The automatic supplier BOM still counts rails/connectors/mount bolt records.
Imported parts, including reference fasteners, need the project component
manifest and explicit procurement takeoff; the sidebar labels that limitation.

### Known gaps (recorded, not hidden)

- Solid geometry ops (Hole, booleans, chamfer) on a rail keep its record —
  drilling a rail is normal shop practice and its cut length stays true;
  a boolean that consumes a rail leaves a stale record. TARGET: record
  invalidation on body-consuming ops.
- Collision handling warns (`COLLIDES — SLIDE`); it does not auto-nudge.
- Legacy version-1 mounts initially re-seat from their recorded source frame.
  Saving in version 2 snapshots the current evaluated placement; subsequent
  reloads preserve it. Moving a mount releases the seat but retains its part.
- Two-bolt mounts roll to align the bolt row with the slot; bolts that do
  not share one slot line are seated by the first bolt only.

Each slice: tests first where headless, `cmake --build build -j` +
`./build/alu_test` + `./build/edit_test` green, one commit, screenshots for
UI slices per repo custom.

## Acceptance (A0–A4 done means)

- A 480×480×480 mm cube frame (12 rails, 8 corners × 2 brackets) built in
  under a minute of mousework, BOM totals correct against hand count.
- One STL bracket mounted on a slot, slid along it, surviving save → reload
  bit-identically (records, not meshes).
- `alu_test` covers: section validity (closed, oriented, self-intersection
  free), 40×40 section bbox exactly 40×40 mm, rail solid passes mandatory
  solid validation, BOM golden file, `.aluframe` roundtrip equality,
  joint detection tolerance cases, bolt-size guess table.
- No regression in `edit_test` / `geom_test`; non-Frame Carbon behavior
  untouched when no `.aluframe` entities exist.
