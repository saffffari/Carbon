# Carbon Rechner System

**CURRENT:** The component record, serialization, electrical, procurement,
materialization and instruction-plan cores exist in `src/rechner/`. Workshop
now exposes component/pin/net/route inspection, local-CAD publication, powered
light controls, priced BOM and evidence reports in the app. See
[docs/WORKSHOP.md](docs/WORKSHOP.md) for the implemented interaction and limits.

**TARGET:** This document also describes broader assembly, sourcing and build
automation goals. A schema field or headless evaluator does not imply a
complete interactive workflow. Automatic datasheet extraction, verified
orthogonal cable layout, complete fastener/panel fit selection, machining
certification and a generated illustrated assembly manual remain targets.
Current drawings use the actual mesh and optional BOM/notes; they do not
invent tolerances, assembly order or approval stamps.

This document is authoritative for Carbon's home-workshop component system.
It extends [ALUFRAME.md](ALUFRAME.md), [GEOMETRY.md](GEOMETRY.md), and
[DESIGN.md](DESIGN.md); it does not weaken their geometry or interaction
contracts.

## Mission

Carbon is the durable system of record for designing, buying, wiring,
articulating, building, and visualizing real workshop projects.

> Browse a real part. Drop it where it belongs. Connect it. Know what to buy.

The Rechner System joins five views of the same project:

1. **Geometry** — real vendor CAD or explicitly labeled user/proxy geometry.
2. **Assembly** — instances, mates, joints, cables, and semantic collections.
3. **Electrical** — components, pins, nets, routed conductors, and powered lights.
4. **Procurement** — supplier records, variants, prices, orders, deliveries, BOM.
5. **Presentation** — one-click Blender/Cycles handoff with provenance intact.

No subsystem may maintain a conflicting identity or quantity model. A placed
component is one record consumed by the object tree, connections, BOM,
procurement, and export.

## Non-negotiable truth rules

- `VENDOR CAD` means geometry supplied by that vendor and retained with source
  URL/package, version, and content hash.
- Generated or hand-authored substitutes are `PROXY`, never silently vendor CAD.
- An orderable entry requires a supplier plus supplier part/article identity.
- Price and availability are dated regional snapshots, never timeless facts.
- `QUOTE` is reserved for a supplier response. Carbon produces an estimate or
  request for quote unless a supplier explicitly returns a quote.
- Missing CAD, price, variant, mate, pin, or compatibility data is visible and
  queryable. Zero is not a substitute for unknown.
- The source CAD and supplier snapshot are immutable; derived tessellation,
  LODs, thumbnails, and Blender assets are disposable caches.

## Canonical records

```text
SupplierPartDefinition
  id, supplier, supplier_part_no, revision, name, description
  category_path, tags, parameter_schema, parameter_values
  source, cad_assets[], media[], price_snapshots[], compatibility[]
  ports[], electrical_pins[], joint_templates[], render_recipe

ComponentInstance
  id, definition_id, selected_variant, transform, appearance
  parent_assembly, semantic_collections[], geometry_binding

Assembly
  id, name, parent, child_instances[], child_assemblies[]

Mate
  id, port_a, port_b, kind, alignment, hardware[], machining[]

Joint
  id, instance_a, instance_b, kind, frame_a, frame_b
  limits, position, damping, driven_state

ElectricalNet
  id, name, class, endpoints[], conductor_route, gauge, color, connector_parts[]

RoutedElement
  id, kind(cable|tension|rod|wire), endpoints[], waypoints[]
  stock_definition, diameter, material, bend_radius, slack_or_tension

ProcurementItem
  id, supplier_record, project_quantity, order_quantity, status
  selected_offer, ordered_at, expected_at, delivered_at, receipt
```

IDs are stable and serialized. Supplier definitions and geometry caches are
shared; instances contain transforms and overrides, not copied triangle soups.

## Supplier adapters

### item — CURRENT PRIORITY

The official item Solid Edge/PartManager distribution and item-published STEP
sample solutions seed the catalog. Public item data or user-authorized exports
add metadata and prices. Protected endpoints are not bypassed.

Profiles remain parametric length records. Fixed components are shared CAD
instances. Article numbers, assemblies, accessories, and official filenames
remain traceable to the source snapshot.

### Amazon — after the item vertical slice

Amazon records are user-added procurement links, not a scraped CAD library.
They retain URL/ASIN, title, selected variant, seller, pack quantity, specs,
image, price history, order state, expected/actual delivery, and receipt.
Geometry is absent unless the user explicitly attaches a CAD/proxy asset.

### McMaster-Carr — after the item vertical slice

The user searches McMaster and chooses a part; Carbon records the part and
imports the user-requested neutral CAD download. No bulk McMaster crawl. The
adapter normalizes common dimensions and mate/fastener metadata without
changing McMaster's identity.

### Offline procurement adapters

`src/rechner/procurement.*` is the bounded implementation of these two
supplier adapters. It accepts typed user entries and explicitly selected local
files only; it contains no HTTP client, login automation, page scraper, or
bulk-catalog loop.

- Amazon identity is a user-entered ASIN or an ASIN parsed locally from the
  entered product URL. A URL/ASIN conflict is rejected. Variant, pack, specs,
  image, seller, and region remain attached metadata. A pack larger than one is
  a `set` purchase unit, so the observed listing price is not misrepresented as
  a one-piece price.
- Every offer requires an observation timestamp and currency. Availability is
  stored as the user's dated observation, never presented as a live promise.
- A user-attached proxy or CAD file is SHA-256 hashed and copied individually
  into a content-addressed local cache. Mesh formats cannot claim exact-CAD
  authority.
- McMaster registration accepts one user-downloaded STEP file, checks its STEP
  header and checksum, and materializes only that file. Thread, diameter, and
  length inputs are normalized into millimeters and a typed fastener port while
  the supplier part number remains unchanged.
- Definitions use canonical `amazon:<ASIN>` and `mcmaster:<part-number>` keys.
  Order records copy supplier and SKU from that definition, preventing a BOM
  line and its delivery state from silently referring to different parts.

## Browser and object tree

The component browser is an instrument panel inside Carbon, not a web shop:

- instant local full-text search by name, article/part number, tag, and spec;
- faceted filters for supplier, family, line, dimensions, material, thread,
  electrical values, availability, CAD state, price state, and compatibility;
- category navigation for profiles, connectors, fasteners, panels, motion,
  electrical, lighting, cable/rod stock, solutions, and user parts;
- result cards show identity, critical parameters, CAD provenance, price date,
  and placement readiness;
- drag begins a lightweight preview and highlights compatible ports in 3D;
- dropping proposes one deterministic mate and required hardware/machining;
  Enter commits one undo step, Escape changes nothing.

The object tree is hierarchical and virtualized. It shows assemblies and
instances, with alternate semantic lenses over the same records:

- `ASSEMBLY`
- `MECHANICAL`
- `ELECTRICAL`
- `MOTION`
- `PROCUREMENT`
- `ISSUES`

Collections are semantic memberships, not duplicate ownership. Selecting an
entry selects the same component everywhere.

## Ports, mates, and smart placement

A port is a typed coordinate frame plus compatibility data. Initial types:

- T-slot, profile end, profile face, panel edge/face;
- circular hole, threaded hole, shaft, bearing seat;
- bracket leg and generic planar mount;
- electrical pin, socket, terminal, cable entry;
- cable/rod anchor and tension termination;
- revolute, prismatic, ball, fixed, and planar joint frames.

Drag/drop scores only compatible pairs using type, family/line, dimensions,
thread, orientation, distance, and required clearance. Carbon previews the
highest-scoring deterministic result, exposes alternatives on demand, and
never silently adds unlisted hardware or machining.

## Electrical system in 3D

Electronic component definitions own symbol identity, pins, voltage/current
limits, and optional PCB/module geometry. Instances expose pins directly in
the 3D model. Nets connect pins and can be viewed as:

- logical ratsnest;
- routed solid-core wire with orthogonal segments and bend radii;
- flexible cable/harness with slack and clips;
- conventional wiring diagram derived from the same net records.

Rules report unpowered loads, shorts between declared power domains, reversed
polarity, unconnected required pins, over-current conductors, connector mismatch,
and missing protection. These are design checks, not certification claims.

Light components bind emitters to component instances. A light emits in the
viewport/Blender only when its electrical state is powered; photometric values
come from vendor data where available and otherwise remain labeled estimates.

## Sculptural wire and rod routing

`ROUTE` uses the same endpoint and waypoint model for brass rod and solid-core
wire. Orthogonal routing is the default aesthetic grammar:

- click endpoints, drag axis-aligned legs, type exact offsets;
- configurable grid, plane, bend radius, diameter/gauge, color, and material;
- automatic collinear cleanup and bend-count/cut-length calculation;
- crossing, clearance, minimum-radius, and terminal-strain checks;
- optional paired/bundled lanes with deterministic spacing and color order.

The committed route is editable intent (waypoints + stock), not baked mesh.
Display geometry is a derived swept tube; export may use curve/bevel geometry
where that is superior to polygonal tubes.

## Tension cable system

Tension routes add anchor frames, termination hardware, nominal free length,
pretension, working-load metadata, and display sag. The initial use is visual
high-tech construction; structural calculations are labeled estimates and do
not certify a load-bearing design.

The browser filters compatible cable, eye, fork, turnbuckle, ferrule, crimp,
and anchor parts across supplier adapters. Every physical termination appears
in the BOM. The viewport can show straight design intent, catenary preview,
tension direction, and unresolved termination warnings.

## Motion

Joints organize a moving subtree without becoming a general constraint solver.
Each joint owns a type, two frames, limits, current position, and optional drive
metadata. Direct manipulation previews articulation; typed values are exact.
Collision is reported, not silently resolved. Motion state is separate from the
manufacturing transform and does not alter BOM quantity.

## BOM, pricing, and procurement

The BOM is derived from component instances, mates, routes, and machining:

- purchased parts grouped by supplier part and selected variant;
- profiles/panels/wire/cable grouped with cut lengths and waste policy;
- inferred fasteners and terminations included explicitly;
- user-made parts separated from purchased parts;
- missing identity, price, CAD, or variant produces a blocking issue;
- every monetary total carries currency, region, timestamp, and source.

Procurement tracks desired, quoted, ordered, partially received, received,
returned, and substituted states. Delivery dates are snapshots or user records,
not promises made by Carbon.

## Performance contract

- Definitions and immutable geometry are content-addressed and shared.
- Instances upload transforms/material overrides, not duplicate vertices.
- Browser queries use an indexed local database and virtualized result rows.
- CAD tessellation, thumbnail generation, and LOD building are lazy worker jobs.
- LOD selection is screen-space driven; selected/editing parts retain authority.
- RTX BLAS is shared per geometry/LOD where Vulkan constraints allow; TLAS owns
  instances. Raster rendering uses instanced draws.
- Opening a project does not eagerly parse the entire supplier catalog or every
  source CAD file.
- Large assemblies remain interactive while unresolved assets show bounded
  placeholders with identity labels.

## Blender bridge

One action exports a self-contained scene package and opens/imports it in
Blender when authorized. It preserves hierarchy, instances, names, supplier
identity, materials, lights, cameras, and motion frames.

Topology policy is truthful:

- preserve analytic/authoritative hard-surface geometry where available;
- preserve intentional triangles on tessellated vendor CAD and complex caps;
- generate quads for Carbon-owned profiles, panels, rods, cables, and simple
  primitives where the construction naturally supports them;
- never advertise automatic clean-quad retopology of arbitrary imported CAD;
- apply weighted normals/bevels or subdivision only from an explicit render
  recipe and exclude threads/precision interfaces by default.

The Blender setup selects Cycles, maps Carbon materials to Principled BSDF,
creates real lights for powered light components, retains linked instances,
and applies controlled imperfections with source and scale metadata. The result
is render-ready but remains inspectable and reversible.

## Delivery order

1. Official item catalog ingestion, provenance, and searchable definitions.
2. Definitions/instances/assemblies/ports plus durable project persistence.
3. Shared geometry and browser/object-tree vertical slice.
4. Smart item placement, mates, hardware, panels, and quote-ready BOM.
5. Electronics, routed wiring/rod, lights, and diagram projection.
6. Tension cables and termination selection.
7. Motion joints and articulated hierarchy.
8. Amazon procurement records; then user-driven McMaster lookup/import.
9. Blender/Cycles bridge and render recipes.
10. Coverage, performance, recovery, and real-project acceptance.

## Acceptance

The Rechner System is not complete because its types compile. Acceptance needs
real end-to-end evidence:

- search the indexed item catalog and place real item components by article;
- build and reload a mixed profile/panel/fastener assembly without identity loss;
- route powered lights and multicolor solid-core wiring with correct net/BOM data;
- place an aesthetic tension cable with real terminations and correct cut list;
- articulate a jointed mechanism within declared limits;
- attach an Amazon procurement record and track delivery without invented CAD;
- user-select and import one McMaster neutral CAD part after the item milestone;
- export one-click to Blender and visually verify hierarchy, instances, Cycles
  materials, powered lights, bevel policy, and route geometry;
- demonstrate responsive browsing and interaction on a large representative
  project with recorded timings and bounded memory growth.
