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
