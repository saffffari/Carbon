# Carbon consolidation record

**CURRENT — verified consolidation, 2026-09-14:** This record describes the combined
working tree and its verified boundaries. The baseline has been compiled, tested
through the desktop app and reviewed with generated artifacts. A feature listed here is not a claim of unrestricted CAD
coverage or a performance guarantee.

## Source preservation

The branch audit found a linear history: `delta-force` and `origin/main` at
`15ac9b8`, then three additional commits on `main`, then six more on
`aluprofile`. The active `aluprofile` worktree also contained substantial
uncommitted and untracked working code. No stashes existed. Consolidation
retains those original branch references and places the combined working code
in one new commit above `origin/main` on `codex/carbon-consolidated`. It does
not rewrite the existing `main`, `aluprofile` or `delta-force` branches.

The older `/home/alex/elements/6Photon-delta-force` worktree has an obsolete
`.git` pointer. Read-only inspection through its current Git metadata found
untracked screenshots and dependency directories, not another unique tracked
implementation. That worktree was not repaired or cleaned as part of the audit.
Build trees, downloaded supplier caches and session screenshots are not source
code and should not be staged into the consolidation.

## Current modules

| Area | Implemented boundary |
|---|---|
| Geometry | Existing typed Manifold solid operations, validation and single revision commits; editable mesh carrier remains float |
| Native surfaces | F5 rational untrimmed NURBS control-net editor, double control data and derived tessellation; point-mode pole selection and global undo integration |
| Frame | Parametric representative T-slot rails, recorded butt joints/mounts, named/grouped free components and v2 evaluated mesh persistence |
| Rail sourcing | Immutable supplier/SKU/purchase/drawing/price evidence per rail, legacy fallback migration, matching Frame and Workshop BOM source snapshots |
| Workshop | Serialized component definitions/instances, pins/nets/routes, evidence audit, ideal-DC powered state, local-CAD materialization and explicit emitting-solid ownership |
| Procurement | Source links, dated price snapshots, BOM and missing-data reporting; no fabricated public shop prices |
| Sketching | Work-plane primitives, reference construction paths, finite intersections, orthogonal and numeric helpers; no full constraint solver |
| Inspection | Actual mesh extents and selected geometry measurements; no fabricated fit tolerances |
| Drawings | 11x17 PDF/SVG orthographics with aligned views, visible geometry, overall dimensions, optional title fields and authentic stamp, notes/BOM continuation and native 5K technical view |
| Formats | Existing rich import plus bounded OFF/static embedded GLB; STL/PLY/OBJ/OFF/GLB/3MF mesh exports; unsupported structures fail |
| Rendering | Shared HDRI ground projection controls, progressive accumulation, a toggleable denoise path and relative source emission presets |
| Interface | Restrained tinted glass, readable Inter labels, numeric monospace, persistent semantic wire colors, independent grid controls and a disclosable lighting/material drawer |
| Discovery | Home shortcut editor with persistent conflict-checked bindings; F5 surfaces, F7 drawings, F8 Workshop, F9 lighting; Alt+Left/Right HDRI selection |
| Automation | Opt-in same-user MCP invokes actual App operations and revision state; no simulated document fallback |
| Import performance | Existing isolated STEP worker and validated caches preserve source/face/solid provenance without parsing STEP in pointer/UI loops |

Authoritative behavior and limits are maintained in [GEOMETRY.md](../GEOMETRY.md),
[WORKSHOP.md](WORKSHOP.md), [DRAWINGS.md](DRAWINGS.md), [MCP.md](MCP.md),
[ALUFRAME.md](../ALUFRAME.md) and [RECHNERSYSTEM.md](../RECHNERSYSTEM.md).
The cited Rhino/Blender/Fusion research is in
[CARBON_RESEARCH.md](CARBON_RESEARCH.md).

## Evidence available before final app verification

- Workshop audit/emission fixture: 17 headless checks passed before the later
  route-display integration. These check diagnostics and electrically gated
  surface emission, not a complete hardware circuit.
- Drawing geometry tests: six passed for continuous occlusion intervals,
  depth crossing, overlap, chain joins and continuous dimensions.
- The real repository `data/part.stl` was exported to a two-page 11x17 PDF,
  editable SVG sheets and 5120x2880 SVG/PNG. Both pages and the technical view
  were visually inspected. The PDF embeds Neue Haas Medium, Thin and
  ExtraLight; PDF/SVG auditing found pure-black strokes at no more than 1 pt.
  Review artifacts: `/tmp/carbon-drawing-qa/final/` (temporary verification
  output, intentionally not repository source).
- Rail source persistence, catalog fallback, immutable quote behavior and BOM
  propagation regression checks are added to `alu_test`; the final full test
  run must include this newer revision.

These checks are not a substitute for the final integrated build and live
user-facing command checks. Generated PDF parameters are recorded in
`verification.json`; this manifest records successful generation, not
fabrication approval.

## Deliberate remaining limits

**TARGET:** exact edited STEP round-trip, arbitrary trimmed NURBS solids,
continuity tools, full sketch constraints, broad asynchronous solid operations,
general feature history, automatic datasheet extraction, complete sourced
fastener/panel selection, verified cable bend/packing/clearance for arbitrary
assemblies, and a generated illustrated assembly manual with manufacturing
sign-off. Every custom part still needs a recorded manufacturing strategy and
every purchased part needs verified source evidence; audit findings expose
missing information instead of inventing it.

The user requested a parametric timeline as a later separate branch after the
consolidated baseline is verified. It is not included in this commit's scope.
Launch speed, very large scenes, denoising quality and GPU memory behavior
require measured application runs; broad claims such as instant launch or
unlimited complexity are not supported by source inspection alone.

## Integrated verification

- Full C++20/Vulkan build passed; CTest registers all 29 headless executables.
  All 29 passed, including 905 explicitly counted checks plus camera, selection,
  async-import and Unix-socket transport checks. A no-change build reports
  `ninja: no work to do`.
- The Python MCP protocol/socket suite passed 25 tests. The real 21-tool desktop
  acceptance covered stale/invalid edits, geometry previews and atomic commits,
  native NURBS/global undo consistency, source-preserving exports, optional
  drawing fields, actual export/cancel jobs, Workshop document revision checks,
  metadata undo/redo and powered source toggles.
- Native 5K axonometric/front/top/right SVG and PNG outputs were rendered.
  Both PDF pages were visually reviewed; all six SVGs and PDF passed pure-black
  stroke, round join/cap and maximum 1 pt verification. The axonometric uses a
  positive-up Z basis. Final sample: `output/carbon-review/final-drawings/`.
- The actual RTX 4090 viewport displayed a recorded red 2 mm cable with rounded
  bends and a 67.854 mm centerline inspector. This is a synthetic geometry test
  fixture, not an authenticated purchased cable assembly.
- Warm tiny-scene agent readiness was about 0.74 seconds. The existing H assembly
  opened 338 bodies / 733,060 committed triangles in 2.34 seconds; its displayed
  subset is approximately 183,200 triangles. Idle app FPS averages were about
  345 shaded and 329 in four views at a 4352x3264 framebuffer. These are single-run
  observations, not orbit latency, p95 timing, cold-start or unrestricted-complexity
  guarantees. The source assembly remained clean and unchanged.
- A fixed 24-frame default-cube render comparison reduced adjacent-luminance
  variation in a chosen crop from 42.51 to 28.42 (about 33 percent). This is a
  local image-variation diagnostic, not a ground-truth noise metric or FPS gain.
  Actual aluminum remains visibly grainy early in accumulation; emission has no
  area-light importance sampler and the projected floor does not receive its bounce.

Review artifacts and machine-readable test results are retained under
`output/carbon-review/` and ignored by Git. Screenshots, build trees and generated
supplier databases are excluded from the source commit.
