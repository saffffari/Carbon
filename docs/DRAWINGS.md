# Carbon technical drawing export

**CURRENT:** the Technical Drawings window exports the visible, committed mesh
to a new directory containing landscape 11 x 17 inch PDF and editable SVG
sheets, reproducible `request.json`, a verification manifest and a 5120 x 2880
technical view set (axonometric, front, top and right SVGs, each with an optional
native-size PNG). Source meshes are
unchanged. The worker is cancellable and runs outside the viewport thread after
a bounded snapshot copy.

The first sheet aligns front, top and right views in third-angle projection at
one stated physical scale. Dimensions are overall mesh extents in millimeters.
They are not nominal dimensions, manufacturing tolerances, or analytic CAD
measurements. Notes and a supplied BOM continue onto additional sheets as
needed. Title, client, studio and revision are optional. A stamp is used only
when the user supplies its authentic PNG file; no identity or approval is
invented. Machine-shop information remains user-supplied.

Technical paths use black ink and physical stroke weights of 0.18, 0.35, 0.55,
0.80 and 1.00 pt, quantized by camera depth. Dimensions and construction lines
are 0.10 pt. Caps and joins are round. Hidden edges are omitted by continuous
edge-interval clipping against projected opaque triangles. Feature edges and
view silhouettes are retained, and same-weight adjoining segments are joined
without smoothing geometry. The tolerance is recorded in the generator:
`max(projected_extent * 1e-8, 1e-8)` model millimeters.

**Limitations:** imported mesh curves retain their source tessellation. The
generator does not reconstruct analytic arcs, hole/thread tolerances, manufacturing
processes, section cuts, exploded assembly steps or certified shop drawings.
All surfaces are opaque. No receiver-shadow pass has been verified, so shadows
are omitted. `verification.json` records successful generation and export
parameters; it does not replace visual inspection or fabrication review.

Runtime requirements are Python 3, NumPy, Pycairo, fontconfig and the installed
Neue Haas Grotesk Display Pro Medium, Thin and ExtraLight fonts under
`~/.local/share/fonts/NHaasGrotesk/`. Missing fonts fail explicitly. Cairo embeds
fonts in PDF; SVG text stays editable and references the same installed fonts.
`CARBON_DRAWING_PYTHON` optionally selects the Python executable. No package is
installed and no network request is made by export.

The application and local MCP adapter use the same `DrawingExport::start`
operation with `DrawingExportOptions` (new output directory, optional title,
client, studio, revision, authentic stamp path, notes, PNG flag). A successful
start acknowledges a background job, not a completed PDF. Poll returns its job
ID, running state, success flag, status text and output path. Cancel requests
termination; partial output has no final verification manifest. Existing
directories are rejected and source geometry is never changed.

Reproduce an export in a new destination:

```sh
python3 tools/drawing_export.py path/to/request.json path/to/new-output
python3 tools/test_drawing_export.py
```

The 5K canvas follows Apple's published Studio Display native resolution:
[Studio Display specifications](https://www.apple.com/studio-display/specs/).
