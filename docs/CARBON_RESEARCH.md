# Carbon daily-driver research

Carbon's strongest opportunity is a fast mechanical and electronics workbench: open a supplier part, make a small change, place it on a frame, connect its actual ports, and produce a traceable build package. Rhino supplies the useful interaction model; Fusion supplies assembly intent; Blender supplies progressive visual feedback. Carbon should adopt these workflows through its own document and command boundary.

**TARGET recommendations, not a shipped-feature declaration.** The implementation observations below refer to the consolidation baseline `c2dfa7f4f7eb4e17e42eca7476ff47056d03c20e` and source inspection on September 13–14, 2026. Companion implementation commits may advance them. [GEOMETRY.md](../GEOMETRY.md) remains the normative modeling contract. No renderer benchmark, supplier quote, manufacturing sign-off, or AI model evaluation was performed for this report.

## Product references and workflow choices

McNeel's current download page still presents **Rhino 8** as the licensed release and lists the next version separately as a Work-in-Progress. Blender's official release record lists **5.2.1 LTS**, released August 25, 2026, following 5.2 on July 14. Fusion is examined through its current Autodesk documentation, rather than assigning it an unsupported annual version.[^1][^2][^3]

Rhino 8 combines PushPull, Gumball, Inset, and automatic construction-plane alignment so common modeling can stay in one perspective view. PushPull explicitly distinguishes extending a face from extruding it. Carbon already has the valuable core of this interaction: a selected planar face, a disposable preview, and typed distance. The UI should name the actual operation before committing, especially when a mesh fallback changes what can be guaranteed.[^4][^5]

Fusion's Press Pull dispatches from selection: a profile leads to extrusion, an edge to filleting, and a face to offset. Its direct mode does not track features parametrically. These are good precedents for a small selection-aware command layer, but Carbon should only offer operations its backend supports; selecting an edge cannot silently promise a general fillet.[^3][^6]

| Frequent task | Reference behavior | Smallest useful Carbon implementation | Existing starting point |
|---|---|---|---|
| Modify a face | Rhino PushPull; Fusion Offset Face | Select face → Push/Pull → distance; show Add/Remove and exact-supported/mesh result type | `editor.cpp`, `editor_ops.cpp`, `geom/ops.hpp` |
| Create a pocket or boss | Rhino Inset + PushPull; Fusion profile extrusion | Select face → sketch closed boundary → depth; explicit Add/Cut/Intersect chips | `editor_sketch.cpp`, `geom/profile.*` |
| Orient a sketch | Rhino automatic CPlane | Preview the selected planar face's plane; pin on first point; visible World/Face choice and reset | `sketch_pin_plane()` |
| Move a part precisely | Rhino Gumball + numeric entry | One gizmo with axis lock and world/local alignment; typed distance always wins | GPU transform preview and existing Move/Rotate/Scale |
| Attach hardware | Fusion Joint and As-Built Joint | Seat two named ports, or lock the existing relative pose; fixed attachment by default | `rechner/placement.*`, `Mate`, `KinematicJoint` |
| Find a command | Rhino command area; Blender search | Search command names, aliases and plain-language terms; display selection requirements and active shortcut | Existing command enum; proposed shared action registry |
| Re-edit a value | Fusion feature parameters | Re-edit one typed operation with explicit downstream replay and stable-ID reconciliation | `.6p` remains TARGET; frame rail records already retain length |
| Understand wiring | Surf Board physical/abstract views | One pin/net document with synchronized 3D, board and connection views | `rechner/model.hpp`, `electrical.*`, `electronics.*` |

Fusion distinguishes joining components that need positioning from an As-Built Joint that preserves their current placement; a rigid joint removes relative motion. Carbon needs these two clear verbs—**Seat** and **Attach in place**—more than a general assembly solver. A fastener should retain its screw axis, seating surface, receiver and fastened component references. A mesh merely overlapping a hole is insufficient evidence of a connection.[^7][^8]

### Sketching and command discovery

**TARGET:** improve the existing 2D workflow before adding more modeling modes. The present `SnapType` contains endpoint, midpoint, center, on-edge, on-face and plane, but no intersection or tangent entries. Add construction/reference entities, intersection and tangent snapping, visible snap names, and a temporary bypass. Never let a reference line accidentally close an extrusion loop. Plane selection should remain fixed after the first point, so moving over another face does not rotate the active sketch.

A rectangle should accept width and height independently; a circle should say Radius or Diameter next to the entered value; a slot should expose center distance and width. Extrude should keep Add/Cut/Intersect explicit instead of requiring users to remember a sign convention. All operations should expose the current step, accepted input, next action and Escape behavior. The command search should rank tools valid for the current selection without hiding the rest.

**TARGET:** Home opens a searchable shortcuts page with command name, current binding, default, context, conflict state and reset. Save bindings atomically to a versioned local preferences file; load before dispatch begins; reject ambiguous duplicate bindings in overlapping contexts. Preserve a separately named Frame All action. Labels, tooltips, search, manual commands and MCP should read the same registry. Autodesk documents customizable shortcuts, and Blender's established menu-search interface shows both operator and menu location; those are useful discovery patterns.[^9][^10]

## Geometry, NURBS and scene scale

**CURRENT:** `EditMesh` is the float editable triangle carrier; geometry operation parameters are double precision. STEP/IGES imports are tessellated, with source face/solid identity. The source CAD can be retained separately, but that does not make the edited mesh an exact B-rep. `src/geom/evaluate.cpp` isolates Manifold. `src/alu/` retains parametric rail length/profile intent, while Rechner assembly poses and dimensions use doubles. No general editable NURBS document is established by these facts.

**TARGET, newly requested scope:** support a useful subset of 3D NURBS while protecting the fast opener. Start with persistent B-spline/NURBS curves: degree, knots, weights, control points, domain and units; then editing control points, joining endpoints and producing supported extrusions/revolutions. Imported exact surfaces should retain their original representation and source identity. Trimmed surfaces, sewing, tolerance management, analytic intersections and topological face identity must precede broad exact-solid editing or edited STEP round-trip claims.

This is a staged extension of the Photon Geometry boundary, not a renderer feature. openNURBS handles `.3dm` interchange, but Rhino's Compute documentation specifically lists surface tessellation among extra RhinoCommon functionality unavailable in openNURBS. Retaining `.3dm` geometry therefore does not supply Rhino's full surface engine.[^11] Use a pinned adapter for an approved exact backend, keep triangle previews disposable, and label unsupported edits clearly. Straight catalog rails should remain cross-section plus length; a full NURBS surface network adds no value to their common edit loop.

**TARGET:** preserve local precision in assemblies containing both small pins and long rails. Keep canonical coordinates in doubles; rebase GPU coordinates near the active view; use per-body tolerances and local BVHs. Instance repeated screws, rail sections and electronics definitions. Load bounds and a preview first, then stream detailed render meshes. CPU welding, feature classification, GPU upload and acceleration-structure construction each need their own latency measurement. A warm cache does not eliminate those phases.

## item rails, connections and panel hardware

Official item pages establish several concrete initial catalog records. These are source-verified identities and technical facts, not live stock or a price quote. The consulted US pages did not expose a numeric public price; **price remains unknown** until a region-appropriate offer is captured. No CAD file was downloaded or verified by this report.

| Article | Verified official record | Useful selection rule | Price / geometry evidence |
|---|---|---|---|
| `0.0.026.33` | Profile 8 40x40 light, natural; anodized aluminium, four open Line 8 grooves; 1.74 kg/m | Preserve Line 8, design variant, finish and cut length; do not substitute a generic 40 mm section | Unknown price; official product/CAD access link[^12] |
| `0.0.411.15` | Angle Bracket Set 8 40x40 with black cap; zinc bracket, cap, two M8×18 button-head screws, two washers and two T-slot nuts | External connection without profile machining; include the whole set exactly once in procurement | Unknown price; official product page and drawing available[^13] |
| `0.0.026.92` | Universal-Fastening Set 8, zinc plated; installation bore required | Concealed/right-angle connection must carry the machining prerequisite; preserve the supplied screw specification | Unknown price; official technical sheet[^14] |
| `0.0.680.95` | Fastening Set 8 for 5–7 mm panels; DIN 7991 M6×16 countersunk screw and Line 8 M6 T-slot nut | Panel thickness is part of compatibility; countersink belongs to the panel manufacturing record | Unknown price; official set specification[^15] |
| `0.0.680.96` | Fastening Set 8 for 2–5 mm panels, M8 countersunk variant | A different thickness/thread combination; do not infer interchangeability from appearance | Unknown price; official variant page[^16] |

The preferred flat-head socket appearance is compatible with real catalog panel fasteners. It should not replace every screw. For example, the verified angle-bracket set uses button-head hardware, so replacing that hardware requires a separately validated seat and load path. Record head standard, drive, thread, pitch, nominal length, length measurement convention, countersink angle, material, finish, and compatible washer/nut. An anodized rendering material is not proof of an electrical bond.

**TARGET:** a rail record should reference a versioned supplier definition, supplier article, product URL, selected regional variant, section source, source asset hash and verification time. Store per-instance length, end cuts, roll, machining operations, finish overrides and manufacturing route. Distinguish cut-to-length service from raw stock; a stock-length optimizer must include kerf, trim allowance and minimum order quantities. Never add prices from different currencies into one total without an explicit conversion snapshot.

Rechner already provides `SupplierPart`, `GeometryAsset`, `PriceSnapshot`, `ProcurementRecord`, instance cut lengths and a supplier-neutral BOM. Its `ObservedOffer` includes region, seller, currency, timestamp and source URL. This is stronger than extending the older Aluframe `price_eur_m` field. The practical next step is to expose these records on each rail in the inspector and route frame takeoff through the same canonical definitions. Unknown prices should read **QUOTE REQUIRED**, not zero cost.

**TARGET:** seat connections using typed slot, plane, axis and threaded-hole ports. Match line/groove, thread, handedness where relevant, insertion depth and allowable orientation. Retain deliberate offsets; check body collision, tool access, screw engagement and driver clearance. Repositioning a mounted component should either preserve its attachment rule or visibly release it. Changing a rail length must re-evaluate dependent seats and flag failures rather than silently leaving floating brackets.

## Electronics, cables and the Surf Board connection

The archived Surf Board README describes a single TypeScript/JSON project containing board geometry, component footprints with named pins, placements and wires. It renders a physical perfboard layout and an abstract connection diagram, with checks for shorts, dangling endpoints, pin/net mismatches and placement collisions. The source is local at `/home/alex/manifold/ARCHIVE/2026-07-29_manifold-archive/staging/board_rack/surf_board/README.md`; its existence does not establish a currently running application.

**CURRENT foundation:** Carbon already has the right common identity in `rechner/model.hpp`: `ElectricalPin.port_key` maps each pin to a 3D `PortDefinition`; `PortRef` combines instance and port identity; nets and wires refer to those ports. `RoutedPath` records diameter, bend radius, cut allowance and orthogonality. `electrical.cpp` supplies deterministic connectivity and ideal-DC diagnostics. These are headless capabilities with tests in `tools/rechner_*_test.cpp`; full user-facing authoring and authoritative datasheet ingestion still need integration.

**TARGET:** keep the same component and pin IDs in three views: physical 3D assembly, actual board layout, and simplified connection diagram. Selecting a wire in any view highlights both endpoints and the routed cable; selecting a diagnostic reveals the exact pins and source evidence. Pin labels must distinguish physical connector numbering, logical signal name and board silkscreen alias. Record whether a drawing is viewed from the mating face, wire side, top or bottom; mirrored connector numbering is a predictable source of mistakes.

The datasheet rule store should retain publisher, manufacturer part number, hardware revision, document revision, URL, SHA-256, page/table/figure, units, operating conditions and confidence/review state for every extracted value. An AI can propose pin-table extraction, but a deterministic validator should consume approved values. Missing values are unknown, not compatible. Absolute maximum ratings must remain separate from recommended operating limits.

Two concrete fixtures make this actionable. PJRC specifies Teensy 4.1 signal pins as 0–3.3 V and not 5 V tolerant; its documentation also distinguishes USB/VIN power from signal levels.[^17] TI's SN74HCT245 datasheet specifies a 4.5–5.5 V operating supply, TTL-compatible inputs, an active-low output enable and a direction input. Its control state determines which bus side drives.[^18] A rule engine should therefore catch a 5 V driven signal into a Teensy input, and it must model the transceiver's direction/enable before declaring two output pins in conflict. These are engineering test fixtures, not a complete electrical verification claim.

**TARGET checks:** nonexistent endpoints; duplicate/misnumbered pins; unconnected required power/control inputs; incompatible voltage domains; actively driven output contention; wrong supply polarity; missing reference return; connector gender/key/pin-count mismatch; conductor current exceeding a recorded rating; cable occupancy and bend-radius violations; changed source revisions. A passive/bidirectional bus needs rules appropriate to its interface; simply counting outputs is not sufficient. Frequency, transmission-line behavior, transients, thermal behavior and EMC remain outside a basic connectivity checker.

### Orthogonal routes that can actually be built

The existing `preview_rectilinear_route()` computes a deterministic Manhattan control path and validates whether specified corner radii fit. Its header explicitly says it does not generate the curved fabrication geometry. It does not establish obstacle-aware routing, cable bundles or harness certification.

**TARGET:** route centerlines along orthogonal module corridors, then replace corners with tangent arcs satisfying the selected cable's minimum radius. Inflate collision bounds by half the actual outside diameter plus clearance. Ribbon cables need width, thickness, bend plane and twist limits rather than a single diameter. Bundles need a member list, conductor count, jacket and packing allowance; connectors need a backshell and insertion/removal envelope. Preserve an initial straight exit from each connector and include strain relief and service allowance in cut length.

There is no safe universal bend-radius multiplier. One Molex application specification gives a 7.3 mm minimum for its 30 AWG cable and restricts how it may be bent; another SlimSAS specification uses 7.5 times effective twinax diameter. These are product-specific constraints, demonstrating why the exact cable assembly's source must drive the model.[^19][^20] Where no supplier constraint is available, show **BEND LIMIT UNVERIFIED** and require a recorded project assumption.

The simplest obstacle-aware extension is a sparse routing graph on module corridors with deterministic tie-breaking, penalties for bends and crossings, and user-locked waypoints. Reserve bundle space before routing individual conductors. Re-evaluate only routes touching changed bounds. Show a red collision segment with its owning component; never hide it with a visually cleaner but physically impossible line.

## Manufacturing records and instructions

**TARGET:** every custom component carries a manufacturing plan: stock and material grade, process, setup/orientation, critical dimensions/tolerances, minimum wall/tool radii, hole/thread/countersink operations, finishing sequence, inspection and quantity. Panels additionally require thickness, flat outline, edge treatment, fastener locations and bend allowance only where actual bending is supported. Rail operations require saw cut, deburr, drill/tap/access bores and any finish restoration.

This is process planning metadata, not CAM or proof of manufacturability. A supplier's limits apply to that supplier and process. Protolabs publishes separate design guidance and countersink/process capabilities for sheet metal, which is a useful structure for supplier-specific rule packs rather than a universal number table.[^21]

Rechner's `BuildStep` already stores actions, verification, prerequisites, troubleshooting, highlighted instances and highlighted ports. A manual should be generated from these IDs and a frozen document revision, with linked BOM rows and source snapshots. Step geometry should show only the relevant installation stage, with preceding components subdued and added components clearly identified. A moved or deleted part must invalidate affected instructions.

**TARGET acceptance:** export a complete demonstration build containing rails, a real connection set, a panel, a board, two compatible wired components and a cable route. Its PDF should contain procurement/cut lists, tools, preparation, assembly, pin-to-pin wiring, inspection and revision identification. Each step needs a specific action and observable verification. The PDF is not complete until rendered and checked for occlusion, legibility, callout collisions and correct part quantities. Technical drawing exports must follow the repository's architectural/technical drawing skill, including pure black strokes no thicker than 1 pt; interactive viewport wire colors do not override printed drafting conventions.

## Rendering and HDRI workflow

**Alt Tab Easy HDRI is an actual Blender add-on reference**, not a request to capture the operating system's Alt+Tab shortcut. Its creator listing describes viewport drag/drop, an HDRI library, rotation/strength controls and ground projection onto a sphere. Its product documentation lists GPL licensing. Carbon can independently implement the interaction and projection idea without copying add-on code.[^22][^23]

**CURRENT baseline:** `shaders/rt.rgen` traces up to four bounces, averages samples while the camera is stable, has an analytic projected floor with an occlusion shadow approximation, and uses a roughness-blurred mirror for conductors. The baseline is not a full GGX/MIS production integrator. Its firefly clamp and floor shadow scale are appearance approximations. `app.cpp` tracks visible state to reset accumulation; increasing samples per frame alone increases work and does not prove better time to a clean image.

**TARGET environment drawer:** a collapsed bottom panel with thumbnail/name, rotation, exposure, backdrop gain, ground on/off, floor height, capture height, projection scale and reset. Distinguish lighting intensity from visible background intensity. Floor height needs document units or a clearly labeled relative scale. The projected HDRI is an assumed environment surface; it cannot reconstruct the photograph's actual depth or remove shadows already baked into the image. Name that limitation in help without cluttering ordinary editing.

Blender's current Cycles documentation separates viewport/final sample budgets, adaptive noise thresholds and denoising with albedo/normal guidance. Those are better controls than an unexplained quality integer.[^24] Carbon should expose **Interactive**, **Balanced** and **Clean** presets backed by visible parameters, and report samples plus elapsed convergence time when rendered mode is idle.

| Optimization order | Implementation | Required evidence |
|---|---|---|
| 1. Stabilize scheduling | Do not restart radiance history for hover-only UI changes; restart for camera/geometry/material/light/environment changes | Identical stationary camera reaches increasing samples; edits do not retain stale light |
| 2. Avoid duplicate work | Shared geometry/BLAS per definition, instance transforms in TLAS, incremental uploads, separate render and selection data | Repeated hardware reduces memory and upload/build time |
| 3. Improve sampling | Correct BRDF/PDF pairs, HDRI luminance×solid-angle importance sampling, next-event estimates with MIS | Equal-time convergence and energy checks against high-sample reference |
| 4. Denoise appropriately | Guide buffers and temporal validity; optional OIDN or NRD adapter | Screw slots, cable gaps and fine engravings survive motion and still views |
| 5. Adaptive work | Variance/error-driven tile or pixel budgets; cheaper interactive mode | Better time to target error, not merely higher presented FPS |
| 6. Advanced caches | Evaluate RTXDI/radiance caches only after earlier bottlenecks are measured | Clear benefit on actual Carbon lighting/assembly corpus |

### NVIDIA and the RTX 4090

The most practical NVIDIA investment is measurement first. Nsight Graphics supports Vulkan/ray-tracing debugging and GPU analysis; GPU Trace helps separate expensive shaders, memory traffic and scheduling. Nsight Systems adds the CPU/GPU timeline. Capture cold startup, warm open, shaded orbit, first rendered frame, stationary convergence and a material edit.[^25][^26]

**NRD** is a non-AI temporal/spatial denoiser with Vulkan integration. Its current README describes normal, roughness, view-depth and motion-vector guides and reports 2.55 ms for REBLUR diffuse/specular and 3.25 ms for RELAX at native 1440p on an RTX 4080. These are vendor example timings, not measured Carbon or RTX 4090 performance. Transparent surfaces need separate handling.[^27] A complete integration must include guide correctness, disocclusion/history rejection, viewport offsets, resize handling, synchronization and memory accounting.

**Open Image Denoise** is an Apache-2.0 alternative with a CUDA device backend. It is a credible still/progressive denoising candidate, subject to measuring Vulkan/CUDA transfer or external-memory synchronization cost. Avoid doing full-frame GPU readback and synchronous CPU inference on every pointer movement.[^28]

**RTXDI** provides direct-light sampling infrastructure; **RTXGI** includes radiance-cache examples, including experimental tensor-core NRC and broader-hardware SHaRC. These are later experiments for complex lighting, not prerequisites for one HDRI scene. RTXGI's published example requirements include a Windows build environment, so Vulkan support must not be confused with a validated native Linux integration.[^29][^30]

NVIDIA announced DLSS 4.5 Ray Reconstruction availability on August 25, 2026. DLSS has a Linux library distribution, but Carbon integration still requires the precise feature/runtime/driver combination, guide inputs and latency testing. Streamline's repository build instructions are Windows-centric; do not infer full Linux feature parity from the existence of a Vulkan header.[^31][^32][^33] Keep selection, dimensions and sharp wire overlays at native resolution. Generated/interpolated frames should not be counted as geometry interaction speed.

NRD and RTXDI use NVIDIA RTX SDK terms, not MIT or Apache simply because their code is visible on GitHub. Review and pin the exact license revision and redistribution notices before integrating. Preserve `assets/imperfections/LICENSE-NOTE.md`. No renderer dependency or proprietary asset is incorporated by this research.[^34][^35]

## ML-assisted CAD: useful proposals, deterministic commits

The best initial ML feature is assistance with intent: identify a likely hole pattern, propose a supported modification, retrieve an exact catalog part, or extract a candidate pin table with source locations. Keep inference out of launch and pointer paths. A local worker can load a model on demand and release VRAM for rendered mode.

| Official research project | Capability evidenced by its authors | Carbon use | Material limitation |
|---|---|---|---|
| CAD-Recode | Point cloud → CadQuery Python; Qwen2-1.5B-based implementation | Research reverse-engineering suggestions and editable operation proposals | Repository license CC BY-NC 4.0; no commercial integration assumed[^36][^37] |
| BrepGen | Diffusion generation of faces/edges/vertices into B-rep outputs | Study topology representations and validity evaluation | Authors prohibit commercial use of code, data and weights; research terms refer to GPLv3[^38][^39] |
| cadrille | Point-cloud/image/text CAD reconstruction | Compare multimodal proposals and geometric validation | Code is Apache-2.0, while an author model card is CC BY-NC 4.0; code rights do not grant model/data rights[^40][^41] |
| SketchGraphs | Sketch/constraint graphs with model baselines | Study snapping and sketch completion suggestions | MIT repository code; original sketch creators retain data copyright and dataset terms need separate review[^42] |

No reported reconstruction metric proves correct dimensions, threads, manufacturing tolerances or supplier identity. A plausible generated STEP may still be the wrong part. No listed model has been benchmarked on this RTX 4090 or the Carbon corpus. Do not convert paper benchmark rankings into product latency or reliability claims.

**TARGET execution boundary:** model output is a proposal containing supported typed operations, target IDs, units, evidence and assumptions. Validate its schema, resolve against an explicit document revision, create a disposable preview, run geometry/electrical/manufacturing checks, and publish one atomic undoable revision. Never execute arbitrary generated Python inside Carbon. If a research worker evaluates CadQuery, isolate it with limited resources and inputs, then import only its validated geometry and recorded intent. Unsupported commands and missing dimensions should produce a precise unresolved proposal, not an invented value.

Every proposed feature has a manual path: select/retype a hole, choose catalog result, edit a pin table, seat two ports, draw/lock a route, assign a manufacturing operation. AI can accelerate these actions without becoming necessary for routine use or silently changing the verification standard.

## MCP and manual parity

**TARGET:** one application action registry should serve menus, search, keyboard shortcuts, tests and MCP. A transport server is not a complete CAD agent interface by itself. The adapter must invoke the running application's real document and return the resulting revision, affected IDs, validation diagnostics and actual output artifact paths. Unsupported capabilities need explicit errors; never return a simulated success.

MCP provides tool input schemas, optional output schemas and structured tool results. The protocol's cancellation notification can arrive after work has already completed; it is not a rollback mechanism. Carbon still needs revision checks, transaction ownership and idempotency at the application layer.[^43][^44]

| Tool family | Minimal bounded interface | Equivalent manual action |
|---|---|---|
| Inspect | App capabilities, document revision/units, entity listing with pagination, selection, metadata, diagnostics | Inspector, tree, status |
| View | Frame selection/all, camera preset, projection, display mode, environment settings, screenshot | View controls and bottom environment panel |
| Geometry | Begin supported command, numeric input, preview, commit, cancel; typed op request with expected revision | Command search/tool + dimensions + Enter/Escape |
| Assembly | Select definition, instantiate, seat ports, attach in place, edit rail length, list attachment diagnostics | Catalog, rail and connection tools |
| Electronics | Pin/net inspection, connect/disconnect, route preview/commit, validation | Pins, wire tool and diagnostics pane |
| Handoff | Save new copy, export supported mesh/BOM/manual, list actual artifacts | Save As and Export |
| Recovery | Undo/redo and current revision; cancel own pending work | Undo/redo/Escape |

Start with local stdio MCP and an opt-in same-user Unix socket into Carbon. Bound request sizes, response sizes, queue length and processing time per frame. Validate JSON and reject unknown methods. The UI thread owns mutations; background transports never touch the live mesh. A request must specify its document revision before a committed edit; stale requests fail and return the current revision. Input previews belong to one session so two clients cannot commit each other's work.

**TARGET tests:** protocol initialization and capability negotiation; empty and paginated tool listings; tool schema rejection; no running app; malformed/oversized/truncated frames; same-user connection policy; stale revision; duplicate commit request; cancellation races; failed operation leaves state unchanged; one undo step; export path/provenance; manual and MCP execution yielding equivalent geometry. A screenshot or a tool's own status string is not enough to establish success—query the resulting state and validate the artifact.

## Visual direction and performance acceptance

Apple's current material guidance reserves Liquid Glass for a functional navigation/control layer, recommends restraint, and keeps ordinary content separate. The regular material adjusts blur/luminosity for legibility; stacking glass surfaces creates clutter. This supports compact tinted viewport controls and a disclosable environment drawer, rather than transparency across the complete modeling surface.[^45][^46]

**TARGET:** retain strong typography, precise alignment and high-contrast selected geometry. Persistent wire color should communicate a selected lens: component/material by default; operation class when inspecting edits; electrical net when inspecting wiring. Keep selected/hovered state a separate outline or brightness treatment, with a visible legend. Add, Cut, Transform, Reference and Invalid can have distinct colors, but color must not be the only distinction. Technical export strokes remain governed by the drawing convention.

The glass compositor should sample a downscaled, cached scene image with a small blur budget. It should not retrace the scene or rebuild geometry when a control animates. Dense pin tables, BOMs and numeric dialogs need solid-enough backgrounds. Include reduced-transparency and high-contrast controls and verify bright HDRIs, dark parts, thin cables and dense wireframes.

**TARGET acceptance corpus:** a tiny precision part, mixed-scale rail/hardware assembly, repeated fasteners, dense vendor STEP, large-coordinate geometry, an electronics harness, and the same assembly in HDRI rendered mode. Report first visible frame, first selectable geometry, cold/warm import phases, p50/p95 frame time, commit latency, undo latency, peak RAM/VRAM and time to an agreed clean-image threshold. Compare identical resolution, camera, scene and renderer state. Keep unfiltered reference images to detect denoising detail loss.

The delivery order should be: consolidate and validate existing branches; complete command/shortcut/render UX; connect the existing assembly/electrical/BOM foundation; finish a real frame-panel-electronics build manual; add the supported exact/NURBS slice; then evaluate ML proposals and advanced renderer adapters. Each slice needs a real saved/reopened example and exercised manual command path. This creates a daily driver through completed workflows rather than a long list of unconnected features.

## Additional arXiv literature: useful interaction experiments

The literature below expands the implementation candidates beyond text-to-solid generation. These are research results under particular datasets and evaluation protocols; none establishes Carbon latency, reliability, or broad usability on an RTX 4090. Preprints are identified as such. Paper access licenses do not establish licenses for code, datasets, checkpoints, or incorporated dependencies.

| Research | Evidence and maturity | Small, useful Carbon experiment |
|---|---|---|
| **Vitruvion**, 2021 preprint revised 2022 | Models sequences of sketch primitives and constraints, including completion conditioned on partial sketches or images.[^47] | Suggest the next line, arc, or repeated hole pattern as a ghost preview. Preserve exact entered dimensions and never silently add constraints. |
| **DAVINCI**, BMVC 2024 | Joint raster-to-primitive and constraint inference; introduces constraint-preserving augmentation and an 80-million-sketch augmented dataset. Results concern SketchGraphs-derived data.[^48] | Recover line/arc candidates from a traced technical drawing, ask for a known scale, and display fit residuals. Accept supported primitive candidates individually; a drawing's printed dimension is stronger evidence than pixels. |
| **Aligning Constraint Generation with Design Intent**, 2025, revised August | Solver feedback increases fully constrained sketches to 93% against 34% for its supervised baseline and 8.9% without that fine-tuning on the authors' evaluation.[^49] | Rank optional horizontal, perpendicular, tangent, equal-radius, or coincident relations, then verify them with deterministic geometry checks. Fully constrained is not proof of correct intent; keep accepted relations visible and editable. |
| **JoinABLe**, CVPR 2022 | Predicts joint axes over B-rep face/edge graphs and searches the relative pose. Repository code is MIT; dataset terms are separate. Its joint-axis benchmark reports 79.53% versus an 80% human reference, not complete assembly correctness.[^50][^51] | Rank compatible port pairs, hole axes, and planar seats after deterministic SKU/interface checks. The existing `seat_component_port` should perform the final transform and validate clearances. Mesh-only input lacks the required exact B-rep graph. |
| **Scalable Field-Aligned Reparameterization for Trimmed NURBS**, October 2024 preprint | Semi-automatic reconstruction uses feature-aligned quadrilateral layouts and patch simplification to produce watertight splines for analysis; it is not a general instant repair guarantee.[^52] | An offline optional import repair proposal with explicit source-to-fit deviation and boundary checks. Preserve the original imported asset and mark reconstructed faces as derived. Verify the complete code/dependency license tree before using it. |
| **Clarify Before You Draw / ProCAD**, February 2026 preprint, revised June | Separates ambiguity detection from CadQuery generation; the revised paper includes human-centered evaluation as well as synthetic ambiguity experiments. Official code is linked from the paper.[^53] | Audit a typed operation for absent dimensions, inconsistent units, or conflicting manufacturing requirements. Ask only for information that changes the result; derive known dimensions from selection and catalog metadata. Avoid running model-generated Python inside Carbon. |
| **CIT-CAD**, September 7, 2026 preprint | Makes intended entities, hierarchy, operations, and relations explicit, then compares generated-program constraints against them. Very recent; independent replication and deployable code/checkpoint licensing were not established here.[^54] | Attach a small intent record to a command: target IDs, dimensional bounds, required holes, unchanged interfaces, and manufacturing strategy. Check those predicates after the geometry evaluator succeeds; shape similarity alone misses missing parts or the wrong construction logic. |

**TARGET deterministic foundations before ML:** extend `SnapType` with intersections, perpendicular projections, tangency candidates and explicit construction references only when their math and tests exist. Rank candidates by screen distance, semantic priority and current sketch plane; add hysteresis so a tiny pointer movement does not switch targets. Display the active relation next to the cursor, provide a cycle-candidate action, and retain typed numeric input. A constraint suggestion should be visually different from a committed constraint. Placement should expose source port, target port, rotation around the seat axis, gap and a collision result in one preview. These improvements help every user and form the manual equivalents for agent proposals.

**OPTIONAL local inference:** start workers only when invoked, bound VRAM and inference time, transmit only the selected geometry and explicit metadata, and retain a cancel path. Never send private vendor CAD or project wiring to a hosted model by default. Log model identifier/revision, input artifact hashes, candidate parameters and validation results, without treating a confidence score as a tolerance or safety margin. Evaluate acceptance rate, correction time, mistaken snaps, geometry validity and total time to a manufacturable result, not merely image similarity. Test repeated parts, reflective scans, occlusion, mixed units, ambiguous hole ownership and unseen catalog families. Ship an inference adapter only after licensing, measured performance and user correction cost justify its maintenance burden.

## Sources

Sources were consulted September 13–14, 2026. Undated product/help pages are live snapshots; prices and availability require refresh at procurement. Numbered links are the source inventory as well as claim-level references.

[^1]: Robert McNeel & Associates, [Rhino downloads](https://www.rhino3d.com/download/), current stable/WIP separation.
[^2]: Blender Foundation, [Blender 5.2 LTS release record](https://www.blender.org/releases/5-2/), July 14 and August 25, 2026 releases.
[^3]: Autodesk, [Modeling modes in Fusion](https://help.autodesk.com/view/fusion360/ENU/?contextId=DESIGN_HISTORY), current help.
[^4]: Robert McNeel & Associates, [Modeling Simplified](https://www.rhino3d.com/stories/modeling/), Rhino 8 workflows.
[^5]: Robert McNeel & Associates, [PushPull](https://www.rhino3d.com/features/push-pull/), Extrude/Extend interaction.
[^6]: Autodesk, [Create solids with Press Pull](https://help.autodesk.com/cloudhelp/ENU/Fusion-Model/files/GUID-02F9ADA3-7556-42A9-8AD1-552728D537AB.htm), current command behavior.
[^7]: Autodesk, [Create an as-built joint](https://help.autodesk.com/cloudhelp/ENU/Fusion-Assemble/files/ASM-CREATE-AS-BUILT-JOINT.htm).
[^8]: Autodesk, [Joint types](https://help.autodesk.com/cloudhelp/ENU/Fusion-Assemble/files/GUID-8818AE31-958A-4A59-989B-9875A174C67A.htm).
[^9]: Autodesk Support, [How to search and set custom shortcut commands in Autodesk Fusion](https://www.autodesk.com/support/technical/article/caas/sfdcarticles/sfdcarticles/How-to-set-the-custom-shortcut-to-various-commands-in-Fusion-360.html), current indexed support article.
[^10]: Blender Foundation, [Search](https://docs.blender.org/manual/en/3.0/interface/controls/templates/operator_search.html), version 3.0 manual; used for the established search pattern, not a claim of latest-version parity.
[^11]: Robert McNeel & Associates, [Compute: Features](https://developer.rhino3d.com/en/guides/compute/features/), additional functionality beyond openNURBS.
[^12]: item Industrietechnik, [Profile 8 40x40 light, natural, 0.0.026.33](https://www.item24.com/en-us/profile-8-40x40-light-natural-2633).
[^13]: item Industrietechnik, [Angle Bracket Set 8 40x40 with black cap, 0.0.411.15](https://www.item24.com/en-us/angle-bracket-set-8-40x40-with-black-cap-41115).
[^14]: item Industrietechnik, [Universal-Fastening Set 8, 0.0.026.92 technical sheet](https://cdn.item24.com/product-assets/DOK_PROD_2692_%23SEN_%23AIN_%23V1.pdf), status July 18, 2025.
[^15]: item Industrietechnik, [Fastening Set 8 5–7 mm with Countersunk Screw M6, 0.0.680.95](https://www.item24.com/en-us/fastening-set-8-5-7mm-with-countersunk-screw-m6-68095).
[^16]: item Industrietechnik, [Fastening Set 8 2–5 mm with Countersunk Screw M8, 0.0.680.96](https://www.item24.com/en-gb/fastening-set-8-2-5mm-with-countersunk-screw-m8-68096), UK page; not a US offer.
[^17]: PJRC, [Teensy 4.1](https://www.pjrc.com/store/teensy41.html), manufacturer pin/power documentation.
[^18]: Texas Instruments, [SNx4HCT245 datasheet, SCLS020H](https://www.ti.com/lit/ds/symlink/sn74hct245.pdf), revised December 2022, especially pp. 3–5 and functional modes.
[^19]: Molex, [Application Specification 2080210001-AS-000](https://www.molex.com/content/dam/molex/molex-dot-com/products/automated/en-us/applicationspecificationspdf/208/208021/2080210001-AS-000.pdf), cable routing section 5.
[^20]: Molex, [SlimSAS Cable Assemblies Application Specification 2073680002](https://www.molex.com/content/dam/molex/molex-dot-com/products/automated/en-us/applicationspecificationspdf/207/207368/2073680002-000.pdf?inline=), revision A, June 16, 2020, section 3.1.4.
[^21]: Protolabs, [Sheet metal design guidelines](https://www.protolabs.com/services/sheet-metal-fabrication/design-guidelines/) and [sheet metal service capabilities](https://www.protolabs.com/services/sheet-metal-fabrication/).
[^22]: Alt Tab, [Easy HDRI creator listing on Blendkit](https://www.blendkit.com/asset-gallery-detail/2347b643-69bd-4f8d-8008-ffba17e706e3/), ground projection/library controls.
[^23]: Alt Tab, [Easy HDRI product documentation on Superhive](https://superhivemarket.com/products/alt-tab-easy-hdri/docs), license and compatibility listing.
[^24]: Blender Foundation, [Sampling, Blender 5.2 LTS manual](https://docs.blender.org/manual/nl/latest/render/cycles/render_settings/sampling.html), English body in Dutch-localized route, updated August 5, 2026; current English route was not retrievable.
[^25]: NVIDIA, [Nsight Graphics](https://developer.nvidia.com/nsight-graphics) and [GPU Trace overview](https://docs.nvidia.com/nsight-graphics/UserGuide/gpu-trace-overview.html).
[^26]: NVIDIA, [Nsight Systems User Guide](https://docs.nvidia.com/nsight-systems/UserGuide/), Vulkan tracing.
[^27]: NVIDIA, [NRD repository and integration documentation](https://github.com/NVIDIA-RTX/NRD), README v4.18.0, current snapshot.
[^28]: Intel/RenderKit, [Open Image Denoise](https://github.com/RenderKit/oidn), supported backends and license.
[^29]: NVIDIA, [RTXDI](https://github.com/NVIDIA-RTX/RTXDI), current SDK repository.
[^30]: NVIDIA, [RTXGI README](https://github.com/NVIDIA-RTX/RTXGI/blob/main/Readme.md), NRC/SHaRC and example requirements.
[^31]: Andrew Burnes/NVIDIA, [Gamescom 2026: DLSS 4.5 Ray Reconstruction released](https://www.nvidia.com/en-us/geforce/news/gamescom-2026-nvidia-geforce-rtx-dlss-4-5-announcements/), August 25, 2026.
[^32]: NVIDIA, [DLSS Linux library directory](https://github.com/NVIDIA/DLSS/tree/main/lib/Linux_x86_64), current repository snapshot.
[^33]: NVIDIA, [Streamline README](https://raw.githubusercontent.com/NVIDIA-RTX/Streamline/main/README.md), build instructions.
[^34]: NVIDIA, [NRD license](https://raw.githubusercontent.com/NVIDIA-RTX/NRD/master/LICENSE.txt), exact repository license must be reviewed at chosen pin.
[^35]: NVIDIA, [RTXDI license](https://github.com/NVIDIA-RTX/RTXDI/blob/main/LICENSE.txt), January 31, 2025 text in current repository.
[^36]: Danila Rukhovich et al., [CAD-Recode official implementation](https://github.com/filaPro/cad-recode), ICCV 2025.
[^37]: CAD-Recode authors, [Repository license](https://raw.githubusercontent.com/filaPro/cad-recode/main/LICENSE.md), CC BY-NC 4.0.
[^38]: Xiang Xu et al., [BrepGen official implementation](https://github.com/samxuxiang/BrepGen), SIGGRAPH 2024.
[^39]: BrepGen authors, [Repository use restrictions](https://raw.githubusercontent.com/samxuxiang/BrepGen/main/LICENSE).
[^40]: Maksim Kolodiazhnyi et al., [cadrille official implementation](https://github.com/col14m/cadrille), code license and evaluation workflow.
[^41]: Maksim Kolodiazhnyi, [cadrille author model card revision](https://huggingface.co/maksimko123/cadrille/commit/2f422d1169e4362e2288b0e0f54bb3a2b504e0f9), June 2, 2025; checkpoint terms must be verified per exact revision.
[^42]: Princeton LIPS, [SketchGraphs](https://github.com/PrincetonLIPS/SketchGraphs), code and dataset-rights distinction.
[^43]: Model Context Protocol, [Tools specification, 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/server/tools), schemas and structured results.
[^44]: Model Context Protocol, [Cancellation specification, 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/cancellation), cancellation races.
[^45]: Apple, [Human Interface Guidelines: Materials](https://developer.apple.com/design/human-interface-guidelines/materials), current guidance.
[^46]: Apple, [Meet Liquid Glass, WWDC25 session 219](https://developer.apple.com/videos/play/wwdc2025/219/), material hierarchy and restraint.
[^47]: Ari Seff et al., [Vitruvion: A Generative Model of Parametric CAD Sketches](https://arxiv.org/abs/2109.14124), September 2021, revised April 2022.
[^48]: Ahmet Serdar Karadeniz et al., [DAVINCI](https://arxiv.org/abs/2410.22857) and [full paper](https://arxiv.org/html/2410.22857v1), BMVC 2024; linked dataset has its own rights requirements.
[^49]: Evan Casey et al., [Aligning Constraint Generation with Design Intent in Parametric CAD](https://arxiv.org/abs/2504.13178), April 2025, revised August 2025.
[^50]: Karl D. D. Willis et al., [JoinABLe paper](https://arxiv.org/abs/2111.12772) and [official implementation](https://github.com/AutodeskAILab/JoinABLe), CVPR 2022.
[^51]: Autodesk, [JoinABLe MIT code license](https://raw.githubusercontent.com/AutodeskAILab/JoinABLe/main/LICENSE); this license does not replace the separately linked dataset license.
[^52]: Zheng Wei and Xiaodong Wei, [Scalable Field-Aligned Reparameterization for Trimmed NURBS](https://arxiv.org/abs/2410.14318), October 2024, and [full preprint](https://arxiv.org/html/2410.14318v1).
[^53]: Bo Yuan et al., [Clarify Before You Draw](https://arxiv.org/abs/2602.03045), revised June 15, 2026, [full paper](https://arxiv.org/html/2602.03045v2), and [official Pro-CAD repository](https://github.com/BoYuanVisionary/Pro-CAD).
[^54]: Yali Du et al., [CIT-CAD: Constraint Intent Tree-based CAD Code Generation and Verification](https://arxiv.org/abs/2609.07434), September 7, 2026 preprint.
