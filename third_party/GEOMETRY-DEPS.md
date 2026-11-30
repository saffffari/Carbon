# Geometry dependency notes

Per the dependency policy in AGENTS.md: every geometry dependency is pinned,
isolated behind an adapter, and recorded here with its license posture.

## Manifold — v3.5.2 (pinned in CMakeLists.txt)

- Upstream: https://github.com/elalish/manifold
- License: Apache-2.0. Redistribution (source or binary) requires the license
  text and NOTICE attribution; no copyleft obligations. Compatible with
  proprietary distribution.
- Role: robust manifold solid-mesh booleans, extrusion, split, and provenance
  (originalID/faceID) evaluation behind `src/geom/evaluate.cpp`. No UI or
  command code may call Manifold directly.

## Clipper2 — transitively vendored by Manifold's CrossSection module

- Upstream: https://github.com/AngusJohnson/Clipper2 (version pinned by the
  Manifold v3.5.2 build)
- License: BSL-1.0. Attribution required in source distributions only; binary
  redistribution carries no obligations. Compatible with proprietary
  distribution.
- Role: 2D polygon clipping and offsetting ONLY, reached through
  `manifold::CrossSection`. Its triangulator must not be used without
  independent adversarial validation (AGENTS.md); triangulation of extrusion
  caps uses Manifold's own triangulator instead.

## OpenCASCADE — V7_9_1 (project-local build, see README)

- License: LGPL-2.1 with additional exception. STEP/IGES import bridge only.
  Proprietary distribution must satisfy its notice and relinking obligations.

## Scene import (glTF, COLLADA, 3MF, USD)

All three are fetched by `FetchContent` at the commit (or archive hash)
below, compiled only into the importers behind `src/mesh_import.hpp`
(`src/import_gltf.cpp`, `import_collada.cpp`, `import_3mf.cpp`,
`import_usd.cpp`), and never reached from UI or command code. Every import
is a tessellation with read-only imported materials: never exact geometry.

### cgltf — v1.15 (commit 360db1a95480fe102ae9c69b27c5d101167ff5ba)

- Upstream: https://github.com/jkuhlmann/cgltf
- License: MIT. Redistribution keeps the copyright notice and license text;
  no copyleft.
- Role: glTF 2.0 / GLB parsing, external and data-URI buffers, accessor
  unpacking (quantized, sparse) and validation, in `src/cgltf_impl.cpp`.

### pugixml — v1.15 (commit ee86beb30e4973f5feffe3ce63bfa4fbadf72f38)

- Upstream: https://github.com/zeux/pugixml
- License: MIT.
- Role: the XML DOM of COLLADA documents and 3MF model parts. 3MF packages
  are opened with the miniz (MIT) that tinyexr already brings.

### tinyusdz — v0.9.1 (archive of commit a04ee0bcbd1a930e30cc40938fcee3526a6fa8eb, SHA-256 5ec1a79171a8835a7dadbd28b444f27dcafedecae4bad6a488d080cbcd93a2dd)

- Upstream: https://github.com/lighttransport/tinyusdz
- License: Apache-2.0. Redistribution (source or binary) requires the license
  text and attribution (NOTICE); no copyleft. The helpers compiled with it are
  permissive: lz4 (BSD-2), OpenUSD integer coding (Apache-2.0), fpng
  (Unlicense), optional-lite / expected-lite / simple_match (BSL-1.0),
  fast_float (Apache-2.0 / MIT), floaxie and jsteemann/atoi (Apache-2.0),
  dtoa_milo, jeaiii, tinycolorio and nlohmann/json (MIT), mapbox earcut and
  eternal (ISC), string_id (zlib), linalg (Unlicense), stb_image_resize2
  (public domain / MIT). No GPL code is compiled (checked: the only GPL text
  in the tree is the unused Blender/Python folder).
- Role: USDA / USDC / USDZ reading, layer composition (sublayers, references,
  payloads, inherits, variants) and the Tydra render-scene converter, built as
  the static library `carbon_tinyusdz` (C++17, upstream warnings silenced,
  `<cstdint>` forced in for GCC 13+). Not compiled: its viewer, Python, audio,
  EXR/TIFF, MaterialX, OBJ/FBX/VOX importers and its own stb_image /
  stb_image_write implementations (it links Carbon's, `src/stb_impl.cpp`).
  Textures are decoded by Carbon for their mean colour.
