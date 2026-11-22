# Carbon continuation handoff

## 2026-11-21 (later): one component tree, activation, typed links

Alex: "lets build the fusion based component organization tree, activation,
relationships and joints, and try and make it easier to follow. dont need
tons of capability need simple but good. look into CWT CADGANG". The answer
is deliberately smaller than Fusion: one tree where nesting means "carried
by", one word per part for how it is held (rigid, revolute, slider), one
active component. Read "One tree" in DESIGN.md and "Component tree" in
docs/WORKSHOP.md first.

- Records: `ComponentInstance.hold`, `ComponentKind::Assembly` (a group),
  `src/rechner/tree.*`, `rechner_tree_test` (57 checks). `hold` sits last in
  the struct because a test fills instances by position.
- App: `src/editor_tree.cpp`. The sidebar slot is `SidebarState::tree_panel`;
  the strip at the top of the viewport is the path plus how the selected part
  is held. `carbon_tree` drives the same functions; scenario `components`.
- The view stays bound through tree edits because `tree_edit` moves the baked
  vertices by each component's pose difference and re-syncs
  `workshop_geometry_revision_`. Any other `rebuild_render_data()` while bound
  still detaches (now with a status line), and undo re-binds through
  `ws_undo_`.
- Things found on the way that are worth knowing: nothing in the app had ever
  called `rechner/organization`, `kinematics` or `placement` (they still are
  not called; the tree has its own small rules); a hidden body used to block
  picks behind it (rays now skip hidden and context bodies in a bound
  assembly only); the selection outline was one pass over all edges per
  selected body, which took 0.3 s a frame with 249 bodies selected (now one
  pass in total for more than four bodies, without thread-sized edges).
- CADgang (github.com/cheewee2000/cadgang, CW&T, built with Claude Code) is a
  viewer: bodies tree in assembly folders, click a name to solo, joints by
  two face clicks, "a joint's parent carries it". What was taken and what was
  not is at the end of "One tree".

Left for the next pass: placing a rigid part with the move tool (today the
gumball is off in a bound assembly); a link's axis from a hole or an edge;
editing a made part's features in place (today they are listed, and edited
by opening the part; the assembly records the part's hash, so
`data/box-light/build_assembly.py` has to be run after such an edit);
saving over the assembly's own file (there is only SAVE COPY); drag handles
on links; the six `KinematicJoint` kinds stay records only.

## 2026-11-21: parametric sketch features, and the 2P box light modelled with them

Alex asked for "a proper axis selected plane for drawing sketch like fusion.
then extrude that sketch, then draw and repeat" with a "parametric and
constraints workflow that is intuitive and both visual and text based on
hover to set constraints". GEOMETRY.md and DESIGN.md were changed first (a
constraint solver had been a non-goal); read "Parametric sketch features" in
GEOMETRY.md before touching any of this. On `codex/parametric-carbon`.

- `src/sketch/` (pure, headless): `sketch.*` solver and text grammar,
  `part.*` feature list and replay, `part_json.*` for `.carbon-part`.
  `sketch_test` and `part_test` are the specification in executable form.
- App side: `src/editor_sketch.cpp` (rewritten: `Q` plane picker, entities,
  hover card with one-key relations, extrude chips) and `src/editor_part.cpp`
  (publication, SKETCH / FEATURES panel, save and open). Undo carries the part
  state beside the mesh in `push_undo`; a direct tool detaches the list.
- Agent: `carbon_part` (status reports click targets for scripted pointers),
  `carbon_view snap`, `carbon_workshop` status fields, `carbon_save_copy` for
  `.carbon-part` and `*-blender`. Scenarios `sketch` and `boxlight`.
- Interaction decisions that took iterations and should not be re-litigated
  casually: the hover card is drawn on the foreground list and takes no
  pointer (a chip window that followed the cursor blocked the next entity);
  X and Y offsets are signed coordinates, not distances (a positive-only
  distance flips sides when a rectangle is resized); THROUGH always means a
  cut through everything both ways; a cut that removes nothing is refused;
  a face is named after the feature that made it, so a sketch on a plate's
  face references the plate even after pockets were cut there.
- Workshop: components can use `part.carbon-part#F<id>`; the asset key now
  includes the fragment (all bodies of one part used to collapse into the
  first one); a part that is hidden or disabled no longer needs geometry;
  unknown prices print as QUOTE REQUIRED. `workshop_check` and `part_check`
  are headless readers.
- The box light: `data/box-light/` and `docs/box-light/README.md`. The part
  was drawn on screen by the `boxlight` scenario; `build_assembly.py` places
  the bought parts from the part's own hole table. A bounding-box
  interference pass over the 142 placed parts caught socket heads colliding
  inside the 12 mm corner brackets; the brackets' own flat head screws are
  used instead. The README's "Not verified" list is the real state.

Run scripted reviews on their own display (README "Scripted review"): the
injected keys otherwise land in whatever Alex is typing into.

Left for the next pass, none of it started:

- Arcs and tangency in the solver; reordering or suppressing features;
  off-thread replay; saving features drawn on an imported body.
- Hole, chamfer and pattern as features (today they detach the list).
- Drawings dimension overall extents only: a part's hole table reaches the
  sheet as notes, not as dimensions.
- `make_bom` prices per piece and does not round up to whole packs.
- The edge overlay shows hidden edges through darker faces in SHADED mode,
  and the aluminium preset's imperfection pattern reads as streaks on large
  flat plates.
- When Vulkan device creation fails, Carbon now names the reason
  (`Vulkan device creation failed: failed_create_device (-3)`) instead of
  dying on `std::bad_variant_access`, but it still ends through an uncaught
  exception. Seen whenever other processes had exhausted the GPU (full
  memory, or `NV_ERR_STATE_IN_USE` in the kernel log); the review harness
  then reports "carbon exited before the socket appeared". Retry later.

## 2026-11-07: visual reset, rails-first sidebar, hands-on review harness

Alex reviewed the consolidated baseline and found it unusable for what Carbon
is for ("like Lego, but aluminum rail"): blue-tinted glass, too much on
screen, a loud colored jagged grid, a sidebar of parts lists. This pass is
on `codex/parametric-carbon` (pushed). What changed, all verified by driving
the real app with scripted mouse/keyboard and reading the frames:

- Theme (`src/theme.hpp`, `Ui::apply_theme`): dead-neutral near-black ramp,
  solid panels, no glass/blur (the tonemap glass path is gone), no control
  borders, radii 3–4 px, orange lifted to `#ff7a2e`. DESIGN.md palette and
  material sections are the spec.
- Grid (`src/grid_renderer.*`, `shaders/grid.*`): one antialiased quad,
  fixed 1/10/100/1000 mm decade cascade with density fade, neutral axes, soft
  rim. Pre-tonemap alphas are tiny on purpose (ACES); see the comment at the
  draw site in `src/app.cpp`.
- Sidebar: FRAME (rail/bracket/mount, profile, live BOM) first, OBJECTS
  auto-sized, TOOLS monochrome, COMPONENTS·ITEM collapsed, toggle row removed
  (VIEW menu owns those), footer solid. Viewport overlays are flat segment
  strips; the details panel is one headline per object with SOURCING and
  COMPONENT behind disclosures. View cube smaller, no midline grid.
- Rails: blank document = empty one-metre bench (no 10 mm cube); W stays armed
  after each rail (click next start, drag, type, Enter; Esc ends); first body
  or a 3x scene growth refits the camera; rubber preview is ink. Fixed a sign
  bug in `ray_segment` that snapping had masked (rail axis preview shot to
  100 m when nothing was snappable) and a hint that appended the typed number
  every frame.
- Review harness: `carbon_input` agent method (`src/app_agent.cpp`),
  `tools/carbon_drive.py`, `tools/carbon_review_session.py` (scenarios
  `select`, `rails`). `CARBON_WINDOW_SIZE`, `CARBON_NO_FOCUS`. A review window
  that takes focus swallows keystrokes the user is typing elsewhere — keep
  `CARBON_NO_FOCUS`.
- Build: `MANIFOLD_USE_BUILTIN_CLIPPER2 ON` in CMakeLists.txt. A system
  `libClipper2.a` had started getting linked into `libmanifold.so` and broke
  every link; clear stale `Clipper2_*` cache entries with `cmake -U` if a
  configure still finds it.

Verified: 29/29 CTest, 36 Python tests, `git diff --check`, both review
scenarios end to end on the RTX 4090 at 1600x1000 (framebuffer 2720x1700).

## 2026-11-07, later: rail design language, first slice

Built in this session on the same branch, every piece proven with a scripted
session (`tools/carbon_review_session.py --scenario rails|gap|cockpit`):

- Rail runs: a bare Enter while RAIL waits for the next start seats an angle
  set on the newest open joint and keeps RAIL armed. The drag picks the axis
  first (closest world-axis line to the cursor ray); a snap only sets the
  length when it lies on that axis, so dragging "up" in a 3/4 view makes a
  post even when a far rail sits behind the cursor.
- Connector palette in the FRAME sidebar: ANGLE (click a joint marker or
  Enter), CUBE / CAP / FOOT (click a rail end; candidate ends draw as small
  squares). New catalog parts `item-cube-*`, `item-foot-*` have no article
  numbers (`verified: false`); caps already existed. End connectors are
  `AluConnector` with `rail_b = 0`; `alu::end_connector_placement` +
  `make_connector_op` build them; `alu_open` regenerates them.
- GAP (`Alt+D`, sidebar button, MCP `gap`): two parallel rails selected, type
  the clear gap, the second rail moves (`alu::rail_gap`,
  `rail_gap_translation`, one `TransformBodies` undo step, record updated via
  `alu_on_matrix`).
- Function tags `fixed` / `slides` / `powered` on rails and connectors:
  FUNCTION segments in the details panel, headline suffix, persisted in
  `.aluframe`, own BOM lines with the tag in the Markdown description. Unknown
  tags are refused on load.
- MCP: `carbon_command` names `gap`, `angle`, `cube`, `cap`, `foot`,
  `profile`; `carbon_input` `world: [x,y,z]`; `carbon_status.frame` with rail
  records and body ids. `tools/carbon_drive.py` has `world_click` (re-projects
  after the camera eases).
- Sample document: `data/cockpit-base.aluframe` (+ `.bom.md/.csv`), the
  deployed base for Alex's sim rig, produced by the `cockpit` scenario.

### Alex's sim-rig brief (2026-11-07)

Fanatec CSL Elite Pedals V2 (load-cell brake), ClubSport DD (12 Nm, exact
model to confirm), CSL P1 V2 wheel; Apple Studio Display stays on the desk.
He wants a stowable, rolling, tool-free cockpit: one connected unit, compact
rectangular folded block, wheelbase on the rig, rigid for DD + load cell,
fixed deployed height with a temporary desk riser, guest seat-to-pedal
adjustment, a two-board plywood seat with orange/red ratchet-strap stripe,
silver extrusion with exposed hardware, casters plus stationary pads
(McMaster 4304N203 leveling casters are a candidate), optional seat
compliance. He wants it designed in Carbon, sourcing real item/McMaster
parts, importing supplier CAD and Fanatec drawings for mounting interfaces.

What Carbon can do today: the deployed static frame (done, see the sample).
What it cannot yet: hinges, slides/telescoping, casters, diagonal braces,
rail roll (40×80 lands with 80 horizontal), supplier CAD mounting without the
STEP files on disk.

### What to build next, in order

1. Rail roll: let a rail be laid with its 80 vertical (one keystroke during the
   drag, e.g. `R` flips w/h), and show it in the rubber footprint.
2. Connector kinds for the stow mechanism: `hinge` (pivot between two rails,
   with a locked/open angle), `slide` (an in-line telescoping pair with lock
   positions), `caster` and `pad` as bottom-slot mounts. Records first, solid
   second; the BOM must list them even before geometry exists.
3. Diagonal brace rail (two snapped points, arbitrary direction) with
   mitre-free end plates in the catalog, for the 12 Nm upright.
4. Mount flow for downloaded McMaster/Fanatec STEP (`N`): Alex downloads the
   files; Carbon mounts by hole edges onto slots. Nothing to invent here.
5. A "stowed" view: a second placement per record that the user toggles, so
   the folded block's envelope can be read off. Static, no animation.

### What Alex wants next (product direction, not yet built)

Simple rail design with a visual language: place rails and different kinds of
connectors, rail motion (carriages/linear), power/cable as simple placeable
things; group; drive distances; set functions — "Lego but aluminum rail" plus
a very simple CAD editor. Not more supplier metadata. Candidates, in order:
rail run with corner auto-bracket (J after every rail), a connector palette
(angle set, cube connector, end cap, foot) placed by clicking a rail end or
slot, typed distance between rails (drive the gap), mirror/array of rails,
and a minimal "function" tag (fixed / slides along / powered) that the BOM
and Workshop can read. Keep each as one verb and one number.

### Still true from the September baseline

Baseline `a92916e` on `codex/carbon-consolidated` is one commit above
`origin/main` (`15ac9b8`); this branch adds the parametric-draft commit and the
2026-11-07 pass above. Read README.md, GEOMETRY.md and DESIGN.md completely
before changes. Alex's expanded scope authorizes assemblies, drawings, bounded
NURBS and a separate parametric experiment despite the older narrow invariant
in AGENTS.md.

## Completed baseline, with evidence

See `docs/CONSOLIDATION.md` for the integrated status and `docs/CARBON_RESEARCH.md` for the substantial official-doc/GitHub/arXiv research (54 references). Do not redo that research from scratch.

- Face selection defaults to local face axes. Overlay switches Face/Auto, World and Object (Object is an inferred geometric frame, not an original retained transform).
- Large orange points, heavier selection edges, semantic idle tool/selection wire colors; Ctrl second-edge loop and Ctrl+Shift additive loop selection with ambiguity rejection.
- Light XY/XZ/YZ grids in 3D/split views; frozen sketch planes, construction references, endpoint/intersection/midpoint/edge snaps, Shift orthogonal placement and numeric line length.
- Restrained glass UI; materials/lighting bottom drawer; Home searchable editable saved shortcuts. F5 NURBS, F7 drawings, F8 Workshop, F9 materials/lighting. HDRI ground projection controls and Alt+Left/Right HDRI cycling.
- Progressive RTX display denoising, cached HDRI thumbnails, lazy RT build, cached expensive inspector/BOM/gizmo work. Actual GPU verification used RTX 4090.
- Native rational untrimmed NURBS patch authoring and pole editing with derived open mesh, new-only save and native undo integration. This is not trimmed solid NURBS or exact edited STEP.
- Workshop component/source/BOM/manufacturing/electrical records, real item catalog bridge, rail/connection/mount records and materialization, right-side powered light/display controls, physical-OD rounded orthogonal cable display. Unknown quotes/prices remain unknown. Catalog cache is generated locally, not committed.
- 21 real MCP tools over opt-in same-user Unix socket, revision guards, manual command path, native NURBS lifecycle, Workshop transactional records and async drawing jobs. See `docs/MCP.md`; no simulated fallback.
- Measurement inspector; blank optional export title fields/client/stamp; multipage 11x17 landscape black vector PDF/SVG plus BOM and four 5120x2880 SVG technical views (optional PNG). Authentic stamp may be supplied; none invented.
- OBJ/OFF/GLB/3MF exports and OFF/GLB imports, in addition to existing loaders/exporters. New-only exports preserve imported sources.

Verification completed before baseline commit:

- Full build and 29/29 registered CTest executables passed, including 905 explicitly counted checks plus additional assertion/transport tests.
- Python MCP 25 tests and drawing exporter 6 tests passed.
- Complete live MCP acceptance passed after the final overlay, HDRI cache and axon fixes: `/tmp/carbon-live-mcp-ma0cods4/result.json`.
- Actual cached HDRI panorama verified: `/tmp/carbon-thumbnail-mcp-kijqoz_y/progress/photon-20260914-010143-514-1.png`.
- Large real assembly: 338 live bodies / 733,060 committed triangles, approximately 183,200 displayed triangles, available in 2.34 seconds; idle averages ~345 FPS shaded / ~329 FPS four-view, framebuffer 4352x3264. These are idle observations, not orbit or worst-case benchmarks. `/tmp/carbon-scene-probe-s5qo5gyo/result.json`.
- Tiny warm launch observed ~0.74 seconds, not a general instant-launch guarantee. Early cube image variation fell ~33% in one denoiser comparison; this is not a ground-truth noise or FPS benchmark.
- Persistent local review artifacts (gitignored): `output/carbon-review/`, including `assembly-four-views.png`, `cable-inspector.png`, `final-drawings/drawings.pdf`, `hole-drawings/`, and test reports. Latest correct axon is in final-drawings/hole-drawings, not the older drawings folder.
- Pure black, round-joined <=1 pt PDF/SVG audit passed. Use bundled Python for `tools/audit_drawing_exports.py` because system Python lacks pypdf.

## Next implementation: experimental timeline

The user asked to verify baseline, commit, then branch and **attempt** Fusion-style non-destructive history. Branch exists; implementation remains unfinished. `docs/parametric-draft/` contains:

- `initial-DESIGN.md.txt`: design, scope, semantic references, replay and test plan.
- `initial-timeline.*.txt`: earlier syntax-checked pure replay sketch.
- `unfinished-integration.patch.txt`: withdrawn App/undo/F6/MCP-schema hooks. **Do not apply blindly.** No implemented app handler or tested controller accompanies the schema changes.

Agreed direction:

1. Immutable mesh seed + typed operation records, stable feature IDs, suppression, rollback prefix; shared seed in global undo snapshots. Existing geometry stays mesh-backed.
2. Semantic body references `{producer_feature_id, output_ordinal}`. Expand implicit all-body targets at capture. Retire consumed IDs immediately, since the mesh can reuse deleted numeric IDs.
3. First slice supports profile extrusion, hole/pocket, body transforms/delete/boolean and single-input mirror/split/pattern. Refuse unstable face/edge targets and ambiguous multi-input producers until identity correspondence exists.
4. Worker replay produces a candidate only. Main thread publishes whole mesh and native history together with exactly one global undo entry. Failure, cancellation or stale geometry/history revision publishes nothing. Cancellation can only interrupt between indivisible evaluator calls.
5. Manual UI and MCP use the same controller. A narrow bottom timeline strip above materials drawer, selectable feature chips, explicit parameter draft Apply/Cancel, suppression and marker control; no replay per pointer movement. F6 was planned, not present in baseline.
6. Controller snapshot/restore must preserve monotonic revision guards across undo. App `geometry_rev_` also increments for visibility and preview uploads; do not mistake those for committed geometry changes. Proposed cached mesh fingerprint only when revision differs, outside active preview; actual unrecorded mesh mutation detaches history and requires explicit rebase.
7. Prevent concurrent model mutations during replay. `transform_active()` was proposed to include pending replay, but Escape/cancel and publication need explicit handling to avoid resetting geometry from an empty preview backup.
8. Native new-only `.carbon-timeline` persistence needs validated seed + typed operation encoding, exact units, bounded schema and deterministic replay; no imported-source overwrite. Current operation JSON parser exists; encoder was only drafted.
9. Live acceptance must exercise edited earlier hole/extrusion parameters, independent/dependent suppression, rollback, invalid parameters, cancellation, stale revisions, global undo/redo with UI hidden, save/reload and no body-ID retargeting.

## Remaining broader user goals / limits

Do not claim the full original request is complete. Baseline has substantial working foundations, but these remain further work:

- Complete robust general sketch constraints, richer placement/construction and persistent operation-provenance wire colors (current colors reflect tool/selection classes).
- General NURBS surfacing, trimming/continuity, editable exact B-rep/STEP round-trip and robust topological naming.
- Exhaustive verified catalog coverage/prices, automated screw/panel-fastener selection with dimensional engagement/clearance validation. Never invent official CAD provenance, price or availability.
- Automatic datasheet extraction and comprehensive pin/electrical checks; obstacle-aware route planning, realistic packing/clearance and manufacturing validation. Existing shared route is a labeled bundle envelope, not individually packed conductors.
- Full illustrated step-by-step manufacturing/assembly manual and machine-shop-ready feature dimensions, sections, tolerances, hole/thread callouts, exploded views and manufacturing signoff. Current sheet generator handles overall dimensions/views/notes/BOM, not this complete automation.
- Performance profiling with moving cameras and genuinely complex visible scenes; improved emissive sampling/noise. No NVIDIA ML renderer/CAD model was integrated just because it appeared in research. License/runtime/evidence gates are documented.
- surf_board source requirements were found at `/home/alex/manifold/ARCHIVE/2026-07-29_manifold-archive/staging/board_rack/surf_board/README.md`; consult research notes and Workshop docs for provenance.

## Practical environment notes

- One owner for global CMake/Ninja builds; concurrent builds previously corrupted the derived Ninja dependency log. Repaired already; do not rebuild everything unnecessarily.
- Build/check commands: `cmake --build build -j`; `ctest --test-dir build --output-on-failure -j4`; `git diff --check`.
- Desktop GPU and Unix socket tests require sandbox escalation here; sandbox restrictions are not product failures. No native CUA available.
- Bundled Python: `/home/alex/.cache/codex-runtimes/codex-primary-runtime/dependencies/python/bin/python3`.
- Use isolated `CARBON_SETTINGS_PATH`, `CARBON_RECOVERY_PATH` and socket paths for live tests; don't alter Alex's settings/recovery.
- The architectural drawing skill is mandatory for drawings. Real installed Neue Haas fonts are used without copying restricted fonts into the repo; vectors pure black <=1 pt.
- Leave existing private catalog cache and user screenshots alone. No remote push, publication or system installation was performed.
