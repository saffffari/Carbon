# Carbon to Blender hand-off

**Status: CURRENT first vertical slice.** Carbon can write a rendering package
from `FILE > EXPORT BLENDER PACKAGE`. The package preserves the evaluated
scene, material assignments, item24 identity, hidden state, and exact
translated instances, then supplies a generated Blender importer that sets up
Cycles, procedural surface variation, a camera, and a neutral studio rig.

This is a rendering hand-off. It is not an exact manufacturing export and it
does not claim to reconstruct an arbitrary subdivision control cage from a CAD
tessellation.

## Use

1. Finish or cancel any active Carbon transform.
2. Choose `FILE > EXPORT BLENDER PACKAGE`.
3. Carbon writes a new `<document>-blender` directory beside the source. If
   that name exists, Carbon chooses `-2`, `-3`, and so on. Existing packages
   and artist edits are never overwritten.
4. In Blender, open the Scripting workspace and run `import_carbon.py`, or run:

```sh
blender --python /path/to/document-blender/import_carbon.py
```

A Workshop view belongs to its assembly: the package is written beside the
`.carbon-assembly` it was published from and takes its name. Automation can
name the destination itself with `carbon_save_copy` and a new directory whose
name ends in `-blender`; an existing directory is refused, never replaced.

The script creates a clean new `CARBON | <document>` Blender scene containing
a same-named collection. Re-running it creates another scene and does not
delete or reset an earlier import or existing Blender work.

## Package contract

```text
document-blender/
  scene.json             2photon.carbon-blender/v1 metadata
  import_carbon.py       generated Blender importer and render setup
  meshes/
    geom-*.cmesh         compact little-endian geometry payloads
```

`scene.json` records:

- Source millimeters and an explicit `0.001` meter conversion for Blender.
- One geometry table and a separate instance table. Exact translated copies
  share one geometry payload and one Blender Mesh datablock.
- Persistent Carbon solid ids, Aluframe entity ids, kind, supplier, catalog
  key, article number, verification state, and mounted-part source path.
- For a Workshop view: each solid's component name, kind, supplier and
  supplier number, definition key and verification state, so the Blender
  Outliner groups a sourced assembly by supplier and kind like a Frame.
- Every Carbon material preset in sRGB plus metallic, roughness, and
  imperfection strength.
- The topology and render-finishing decisions for each geometry.

Hidden Carbon bodies remain present but hidden in viewport and render. item24
profiles and connectors are organized under supplier and kind collections so
the Blender Outliner still reads like a build, not an anonymous mesh dump.

## Topology policy

Carbon currently owns an evaluated welded triangle mesh with logical faces.
The bridge therefore preserves those triangles verbatim. Logical planar faces
stay flat shaded, curved logical faces stay smooth, and logical-face boundaries
become sharp Blender edges.

Automatic CAD-to-quad retopology is intentionally not performed. Pairing
triangles by appearance can change silhouette, material boundaries, holes, and
manufacturing detail, while triangulated CAD output is not a valid Catmull-
Clark control cage. `Subdivision` is disabled and labeled on every object.

A non-destructive three-segment angle bevel plus weighted normals is added only
when the exported solid is a closed oriented 2-manifold and the conservative
width is at least 0.01 mm. Width is 5 percent of the shortest tessellated edge,
capped at 0.25 mm. Open or ambiguous geometry receives no automatic modifier.
The base mesh remains unchanged in either case.

**TARGET:** component-specific procedural exporters may provide purpose-built
quad control cages for geometry that Carbon can regenerate analytically. That
must be a validated per-component path, not a generic retopology claim.

## Materials and imperfections

The importer builds Principled BSDF materials from Carbon preset values and
adds low-amplitude procedural roughness and bump variation. It does not copy
the separately licensed PNG maps under `assets/imperfections`; the manifest
records that provenance explicitly. This keeps each generated package portable
and avoids silently redistributing third-party texture assets.

Cycles is selected when available. The importer does not force a GPU device or
change global Blender preferences. It adds three area lights, a camera, a
neutral world, AgX when available, metric units, 128 samples, and denoising as
a useful render starting point. These are generated rendering objects, not
functional lights from the Carbon assembly model.

## Current limits

- Exact translated duplicates are instanced. Rotated copies and independently
  tessellated equivalent parts remain separate meshes in this slice.
- Carbon camera and HDRI placement are not transferred yet.
- Rechner core now owns joints, electrical terminals, powered-component state,
  and functional light records. The live App document/export adapter does not
  yet translate those semantic records into Blender objects or animation.
- The importer creates a prepared Blender scene but does not save a `.blend`
  file automatically.

## Verification

```sh
cmake --build build -j
./build/blender_export_test
```

The headless test covers translated instance sharing, material boundaries,
catalog provenance, JSON escaping, binary payload size, open-surface finishing,
existing-output protection, and malformed-input failure. The generated script
is also runtime-tested against the installed Blender build when Blender API
compatibility changes.
