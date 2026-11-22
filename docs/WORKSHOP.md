# Workshop component inspection

**CURRENT:** Workshop opens supplier-neutral `.carbon-assembly` documents and
takes explicit BOM/sourcing snapshots of the active Frame. Components, physical
pin coordinates, pin direction/rating metadata, nets, conductor routes, mates,
joints, dated prices and purchasing links are inspectable in one window.

The audit combines document validation, existing ideal-DC electrical checks,
required-pin checks, multiple signal-driver warnings and recorded signal-level
overvoltage checks. It reports missing datasheet references, dated pinout
verification, official CAD/drawing source and hashes, custom manufacturing
strategies, cable diameter/bend data, bundle clearance and fastening records.
It does not read a datasheet automatically or certify electrical or mechanical
compatibility. Unknown values stay visible.

`SHOW IN VIEWPORT` loads a complete saved component assembly in a background
worker. Local mesh/rich CAD and explicit built-in reference geometry are
supported. STEP/IGES parsing runs in the existing isolated STEP subprocess,
then the app restores only its validated mesh cache. A supplied geometry hash
must match. Relative CAD paths resolve against the saved document directory.
Missing assets prevent publication of an incomplete assembly.

**CURRENT:** A component can take its geometry from a sketch-feature document:
`part.carbon-part#F5` is the body feature 5 of that part creates, replayed at
load, with no mesh stored in between. The fragment is part of the asset's
identity, so several bodies of one part are several assets even though they
share the file's hash. A component that is not shown anyway (a disabled
instance, or one in a hidden collection such as a wall supply kept only for
the BOM) does not need geometry and does not hold back the rest; the audit
still reports that it has none.

**CURRENT:** A BOM line without a price snapshot is written as `QUOTE REQUIRED`
in the RFQ CSV and the build review, never as an empty cell a spreadsheet
would sum as zero. `build/workshop_check assembly.carbon-assembly [--bom
new.csv] [--review new.md]` runs the validation, the audit and the BOM
without a window. Prices are per piece: a pack price is recorded as its
per-piece value with the pack size as `minimum_quantity`, and the line total
does not round up to whole packs.

**CURRENT:** Recorded routes also produce derived round tubes at their actual
outer diameter. World-space routes and component-local routes share the same
millimeter convention as pin poses. Circular bends use the recorded centerline
radius; the inspector reports the rounded centerline length. A single wire's
route ends must match its world-space pin endpoints within 0.1 mm. Missing or
invalid dimensions, non-finite coordinates, endpoint mismatches and bends that
do not fit are reported; the invalid cable is omitted while valid components
remain available.

Multiple conductors sharing one route produce one explicitly identified bundle
envelope. Individual wire separation, pin fan-outs, bundle packing, obstacle
clearance and nonlocal self-intersection are not solved. The derived tube is a
display cache, not an accepted fabrication result. Route and wire/net identity,
recorded color, outer diameter and derived centerline length remain available
in the object inspector. Eight insulation presets cover black, white, red,
orange, yellow, green, blue and violet; an unsupported color is retained in
metadata and displayed with a reported neutral fallback. Carbon now has
19 presets in total: the original eight, three emitters and eight non-emitting
wire colors.

Flattening retains solid-to-component ownership. Clicking a component can show
its supplier identity and light controls in the app's object inspector. The
root app owns viewport publication and invalidates this binding when geometry
changes; flattened geometry edits do not silently rewrite richer assembly
records. Legacy Frame snapshots retain free parts and rail names, but legacy
profile generation and mount pose reconstruction are not claimed by the richer
viewer. The active Frame already owns its evaluated geometry.

Light emission requires both a powered runtime emitter and an explicitly
identified emitting source solid. `LIGHT / DISPLAY ON` changes the emitter's
recorded enabled state; `THIS SOLID IS THE EMITTING SURFACE` records the selected
source solid. This avoids making entire component housings glow. Appearance
gain is relative, not calibrated photometry. Save a workshop copy to preserve
changes.

Emitter on/off changes use validated record transactions with local undo/redo;
automation uses the same `set_light` path. Frame rail snapshots preserve their
captured purchase URL, SKU, EUR/m unit price, date and region when migrated.
Missing prices and procurement links remain explicit audit issues.

**CURRENT:** The local automation API can read the full native Workshop JSON
and replace a validated document using its expected record revision. This
supports component, pin, net, route, mate, sourcing and manufacturing metadata
as one transaction. Structural errors, unsupported units, malformed fields and
non-finite values leave the prior document unchanged. Electrical and
manufacturing audit findings remain distinct from structural validation;
successful editing does not certify the design. A changed document creates
one complete record undo entry. Undo and redo restore its metadata together.
Replacing records keeps the displayed mesh until `SHOW IN VIEWPORT` is
requested, and clears stale component and emitter bindings in the meantime.

`SAVE COPY`, `EXPORT BOM CSV` and `EXPORT BUILD REVIEW` create new files, never
overwrite an imported source or an existing output. Build review is a Markdown
report of component/pin/net/route/BOM information and unresolved evidence. It
does not fabricate assembly steps or machining instructions.

## Component tree

**CURRENT first slice (2026-11-21).** The interaction contract is "One tree"
in `DESIGN.md`; the rules are `src/rechner/tree.*` (`rechner_tree_test`) and
the app side is `src/editor_tree.cpp`. In records:

- The tree is `ComponentInstance.parent_instance`, and an instance's `pose`
  is local to its parent. A definition of kind `assembly` is a group: it
  carries its children and needs no geometry, supplier or price.
- How an instance is held inside its parent is `ComponentInstance.hold`:
  `kind` (`rigid`, `revolute`, `slider`), and for the two that move an
  `origin` and `axis` in the parent's coordinates, a `position` in degrees or
  millimetres from where the link was declared, and optional `limited`,
  `lower`, `upper`. Rigid is the default and is not written, so documents
  without links are byte-identical to before.
- Evaluation is a kinematic tree. Setting a `position` moves that instance
  about its own link by the difference; because poses are local, everything
  under it follows. Nothing else is solved, and a loop cannot be recorded
  because an instance has one parent.
- Reparenting keeps the world pose and re-expresses a link in its new
  parent's coordinates. Making an instance a child of something it carries
  is refused.
- `KinematicJoint` records and `evaluate_joint_pose` (joints between any two
  instances through ports, six kinds) are unchanged and remain records; the
  tree does not create or edit them.

Tree edits keep the viewport bound: the same parts are still shown, so the
app moves their baked vertices by the pose difference instead of reloading,
and hiding a component no longer detaches the view. Records and mesh share
one undo step. A direct modelling edit still detaches the view (the records
would no longer describe it); the status line says so and undo re-binds it.

Useful recorded definition attributes:
Useful recorded definition attributes:

| Key | Meaning |
|---|---|
| `datasheet_url` | Exact part's reference datasheet |
| `pinout_verified_at_utc` | Dated pin and I/O verification |
| `cad_source_url` / `technical_drawing_url` | Official geometry source |
| `manufacturing_strategy` | Process, stock, finish, critical tolerances |
| `emissive_source_solid` | Numeric source-solid ID that emits |
| `emissive_whole_component` | Explicit `true` only when the whole body emits |

`workshop_test` covers diagnostics and electrically gated surface emission;
`rechner_test` covers Frame snapshot identity retention. `route_display_test`
covers diameter, circular bend length, endpoint rejection, host transforms,
closed winding, deterministic geometry and component ownership preservation.
`rechner_json_test` covers exact metadata/double round-trip and atomic rejection
of malformed structured edits. These headless checks do not substitute for
final viewport interaction and manufacturing review.
