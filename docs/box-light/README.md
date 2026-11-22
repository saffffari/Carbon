# 2P box light

A 304.8 mm (12 in) open aluminium cube with an LED matrix set back behind a
milky acrylic diffuser. First product modelled with Carbon's sketch features:
the made parts were drawn on screen, plane by plane, and the bought parts are
vendor CAD placed in a Workshop assembly.

**Status: design model, not a released drawing set.** Nothing has been
ordered or built. The list under [Not verified](#not-verified) is what stands
between this and a first article.

**Reading of the brief that this follows, still to be confirmed by Alex:** an
open tube with no front or back plate, the diffuser inset in the tube, the
matrix behind it showing live data, the electronics exposed at the open back,
mains off the object.

## Files

| File | What it is |
|---|---|
| `data/box-light/2p-box-light.carbon-part` | The four plates and the diffuser as 19 sketch features. Open it in Carbon; every dimension and depth is editable. |
| `data/box-light/2p-box-light.carbon-assembly` | Workshop record: one component tree of 142 placed parts in two groups (SHELL, LIGHT ENGINE), 98 mates, supplier numbers, links, dated prices. Open with `WORKSHOP > LOAD`, then `SHOW IN VIEWPORT`; the tree appears in the sidebar. |
| `data/box-light/build_assembly.py` | Writes the assembly from the part's own hole table (`build/part_check --json`), `sourcing.json` and the vendor CAD frames. `--check` fails when the files are stale. |
| `data/box-light/sourcing.json` | What each supplier page said when it was read (2026-11-22 UTC): specs, pack sizes, prices, CAD links, and the notes on every part that was rejected. |
| `data/box-light/CAD-SOURCES.md` | Every CAD file with its source link and SHA-256. The files themselves are in `data/box-light/cad/`, which is not tracked. |
| `data/box-light/derive_upright.py` | FreeCAD script: McMaster's rail as sold, cut to 291.7 mm and cross-drilled. |
| `docs/box-light/drawings/` | Carbon drawing exports (PDF and SVG): the assembly with its BOM, one set per made part, and the upright. |
| `docs/box-light/views/` | Viewport captures of the assembly: `assembly-iso`, `assembly-front` (the tunnel and the diffuser), `assembly-back`, `assembly-light-engine` (inside, from the back); and the component tree at work: `tree`, `tree-shell-active`, `tree-engine-out-40`, `tree-hold-words`, `tree-made-part`. |

The part was produced by `tools/carbon_review_session.py --scenario boxlight`,
which drives the real pointer and keyboard: pick a plane, draw, constrain,
extrude, sketch on the new face. To change the design, open the part and
retype a number, or change the scenario and run it again; then run
`build_assembly.py`.

## The object

Millimetres. X is width, Y is depth with the front at y = 0, Z is up.

```text
y:   0 ......... 101.6  107.95   117.45    130.95  132.95   142.95 ......... 304.8
     open tunnel |diffuser| 9.5 gap |LED panels|bracket| uprights | open back
```

**Shell.** Four plates of 6061-T651, 6.35 mm, mill finish. Top and bottom run
the full 304.8 mm; the two sides (292.1 high) stand between them. Square
cuts and butt joints, no mitres. Every edge is broken 0.3 mm at 45 degrees: a
chamfer, not a radius. No fastener shows outside. The seams are held from
inside by 12 corner brackets behind the diffuser (y = 170, 225, 280) and
located at the front by 2 mm dowel pins (y = 25.4, 76.2) pressed into the
side plates' edges. The one hole on the outside is for the button.

**Light engine.** A 286.1 mm square diffuser of white light-diffusing
acrylic, 6.35 mm, matte on both faces with polished edges, 101.6 mm back
from the front with a 3.0 mm reveal all round. Six M3 heat-set inserts in
its back face take set screws and 25 mm standoffs to two uprights: 10 mm
T-slot rails that stand between the top and bottom plates on four more
corner brackets. Two 64 x 32 LED matrices stack to 64 x 64 and hang on the
uprights by eight flat brackets. The LED face is 9.5 mm behind the diffuser.

**Control.** A Matrix Portal S3 plugs onto the lower panel and is left
exposed at the open back, about 160 mm inside. One signal-red 16 mm push
button stands in the top plate at x 228.6, y 254.0; it is the only red on
the object. The 2P seal sits beside it at x 261.6, y 254.0: matte, not red,
artwork and size not decided. Power is 5 V over USB-C from a wall supply;
mains never reaches the object. There is no logo in the light.

**Feet.** Four 1/2 in rubber bumpers under the bottom plate, 25.4 mm in from
each corner, on low-profile M3 screws.

## The tree

The assembly is one tree (DESIGN.md "One tree"): nesting means "carried by".

```text
2P BOX LIGHT
  SHELL                      group
    BOTTOM PLATE             carries the 4 feet, each with its screw
    LEFT PLATE, RIGHT PLATE  each carries its 4 dowels
    TOP PLATE                carries the push button
    SEAM BRACKET x 12        each carries its 2 screws
  LIGHT ENGINE               group, SLIDER 0 to 160 mm out through the front
    DIFFUSER                 carries 6 inserts, each with its set screw
    UPRIGHT LEFT, RIGHT      each carries 2 end brackets, 3 standoffs, washers, screws
    LED PANEL LOWER, UPPER   each carries 4 brackets; the lower one the controller
  WALL SUPPLY                off the object, not drawn
```

Everything is held rigid except the light engine, which is a slider along
-Y from the diffuser's front face: with the four upright-bracket screws out
of the plates it comes out through the front as one piece, and typing a
value shows it there. Going into LIGHT ENGINE and holding the diffuser as a
slider turns the 9.5 mm gap to the LEDs into a number that can be typed; the
`components` review scenario does exactly that. A plate that is active lists
the sketch features it was made with.

## Made parts

| Part | Stock | Finished size | Work |
|---|---|---|---|
| Bottom plate | 6061-T651 plate, 1/4 in, mill finish | 304.8 x 304.8 x 6.35 | 8 x M3 blind on the inner face (6 seam, 2 upright), 4 dowel slip holes dia 2.05 x 4.0, 4 x M3 blind on the underside for the feet |
| Top plate | same | 304.8 x 304.8 x 6.35 | 8 x M3 blind and 4 dowel slip holes on the inner face; button hole dia 16.2 through with a dia 22 x 3.35 counterbore from inside |
| Left plate, right plate (mirror) | same | 304.8 x 292.1 x 6.35 | 6 x M3 blind on the inner face; 2 dowel press holes dia 2.00 x 4.5 in the top edge and 2 in the bottom edge, at mid thickness |
| Diffuser | white light-diffusing cast acrylic, 1/4 in | 286.1 x 286.1 x 6.35 | Both faces matte, edges polished; 6 holes dia 5.0 x 4.6 in the back face for heat-set inserts |
| Upright, 2 off | McMaster 5969N14 rail, 6063-T5 anodised | 10 x 10 x 291.7 | Cut square both ends; 3 x dia 3.2 through, slot to slot, at 45.85, 145.85, 245.85 from one end |

Rules for the plates: mill all four edges to size within 0.1 mm and square
within 0.1 mm over 300 mm; hole positions within 0.1 mm; all holes from the
inner face, none through; M3 x 0.5 blind means tap drill 2.5 x 5.0 deep with
at least 4.0 mm of thread (4.5 mm for the four feet); faces stay as rolled,
with the film on until assembly. Stock thickness may be up to 0.38 mm off
nominal: measure it and trim the side plates' height so the box stays 304.8
high.

The full hole table, with every centre in assembly coordinates, is printed by

```sh
build/part_check data/box-light/2p-box-light.carbon-part
```

and each drawing's notes carry the same holes measured from that plate's own
corner.

## Hardware

| Qty | Part | Where |
|---|---|---|
| 16 | Corner bracket 5969N42 (12 x 12 x 10, zinc) | 12 in the seams, 4 at the upright ends |
| 8 | Extended surface bracket 5969N36 (40 x 10 x 2) | LED panel boss to upright |
| 48 | M3 x 5 flat head screw 5969N25, supplied with the brackets | 28 into the plates' tapped holes, 8 into the panel bosses, 12 into slot nuts |
| 12 | M3 slot nut 5969N21, supplied with the brackets | 4 in the uprights' back slots, 8 in their front slots |
| 6 | Heat-set insert 94180A331, M3 brass | diffuser back face |
| 6 | Set screw 92015A105, M3 x 8 | joins insert and standoff |
| 6 | Hex standoff 95947A018, M3 x 25 female-female | diffuser to upright |
| 6 | Socket head screw 91292A115, M3 x 16, with washer 93475A210 | from behind, through the upright's cross hole into the standoff |
| 8 | Dowel pin 91585A214, 2 x 8 | 4.5 mm in the side plate's edge, 3.5 mm in the top or bottom plate |
| 4 | Bumper 9540K702 with screw 92855A309, M3 x 8 low profile | feet |

The brackets bring more screws and nuts than are used (64 of each), so no
separate fastener pack is needed for them.

Assembly order: inserts into the diffuser; slot nuts into the rails;
brackets onto the panels and the panels onto the rails; standoffs; rails
onto the bottom plate; side plates down onto their dowels; top plate; the
twelve seam brackets last, from the open back.

## Bill of materials

Prices as read on 2026-11-22 UTC, in USD, before shipping and tax. Small
hardware is sold in packs; the last column is what the order costs with whole
packs.

| Qty | Part | Supplier | Number | Each | Order |
|---|---|---|---|---|---|
| 4 | Plate stock for the four plates, 13 x 13 in, made to order | McMaster-Carr | 89015K324 | $84.50 | $338.00 |
| 1 | Diffuser | none yet | | QUOTE REQUIRED | QUOTE REQUIRED |
| 2 | Rail for the uprights, 12 in | McMaster-Carr | 5969N14 | $9.03 | $18.06 |
| 16 | Corner bracket | McMaster-Carr | 5969N42 | $5.42 | $86.72 |
| 8 | Extended surface bracket | McMaster-Carr | 5969N36 | $6.73 | $53.84 |
| 6 | Hex standoff M3 x 25 | McMaster-Carr | 95947A018 | $0.89 | $5.34 |
| 6 | Heat-set insert M3 | McMaster-Carr | 94180A331 | pack of 100 | $20.44 |
| 6 | Set screw M3 x 8 | McMaster-Carr | 92015A105 | pack of 50 | $12.71 |
| 6 | Socket head screw M3 x 16 | McMaster-Carr | 91292A115 | pack of 100 | $8.44 |
| 6 | Washer M3 | McMaster-Carr | 93475A210 | pack of 100 | $2.89 |
| 8 | Dowel pin 2 x 8 | McMaster-Carr | 91585A214 | pack of 100 | $16.58 |
| 4 | Rubber bumper | McMaster-Carr | 9540K702 | pack of 25 | $3.89 |
| 4 | Low-profile screw M3 x 8 | McMaster-Carr | 92855A309 | pack of 25 | $7.55 |
| 2 | LED matrix 64 x 32, 4 mm pitch | Adafruit | 2278 | $39.95 | $79.90 |
| 1 | Matrix Portal S3 | Adafruit | 5778 | $19.95 | $19.95 |
| 1 | Push button 16 mm, red, momentary | Adafruit | 1439 | $1.50 | $1.50 |
| 1 | USB-C supply 5.1 V 3 A | Adafruit | 4298 | $8.74 | $8.74 |

**Priced lines: $684.55 with whole packs** ($618.64 counting only the pieces
used), plus the diffuser. The plate price is computed, not quoted: McMaster
sells that sheet made to order at $0.50 per square inch with a 13 x 13 in
minimum and shows no piece total. The LED matrix was out of stock at Adafruit
when read.

The same lines, with links and capture times, come from the record:

```sh
build/workshop_check data/box-light/2p-box-light.carbon-assembly --bom /tmp/box-light-bom.csv
```

## Drawings

`docs/box-light/drawings/<name>/` each hold a Carbon drawing export (11 x 17
in PDF and SVG: front, top and right views at one stated scale, an
axonometric, and the notes): `assembly`, `bottom-plate`, `left-plate`,
`right-plate`, `top-plate`, `diffuser`, `upright`. Per
[docs/DRAWINGS.md](../DRAWINGS.md) these sheets dimension overall extents
only. Hole positions, depths, threads, edge breaks and finishes are in the
notes on each sheet and in the tables above; they are not drawn as dimensions,
and no tolerance scheme beyond the notes exists. A machinist needs the notes
together with the sheet.

Each set's `request.json` reproduces it with `tools/drawing_export.py`; the
two that embed meshes of vendor CAD (`assembly`, `upright`) are not tracked.

The assembly sheet is drawn with the small interior hardware hidden (screws,
slot nuts, washers, set screws, inserts, dowels, standoffs, the controller):
the drawing worker's hidden-line pass does not finish in reasonable time on
the full 700 000 triangles of threaded vendor CAD. Those parts are in the
sheet's bill of materials, in the model and in the Blender package.

## Blender hand-off

With the assembly shown in the viewport, `FILE > EXPORT BLENDER PACKAGE`
writes `data/box-light/2p-box-light-blender/` (not tracked: it contains
vendor geometry). It follows [BLENDER.md](../../BLENDER.md): `scene.json`,
`import_carbon.py` and the mesh payloads, with every solid named by its
Workshop component and supplier number. Render it with

```sh
blender --python data/box-light/2p-box-light-blender/import_carbon.py
```

Carbon's presets stand in for the real finishes: the diffuser is an opaque
white and the LED face does not emit. Translucent acrylic and a lit matrix
are material work for the Blender scene.

## Not verified

These are assumptions in the model. Each one is also written on the
component it concerns in the assembly record.

- **The reading of the brief** (open tube, matrix inside, open back).
- **Plate stock.** McMaster has no 1/4 in 6061-T651 mill-finish piece
  guaranteed to reach 304.8 mm at 12 x 12 in; the model assumes the
  made-to-order 13 x 13 in sheet, trimmed. A 300.0 mm cube would fit the
  cheaper 12 x 12 in stock piece (89155K242, $51.36 each).
- **Diffuser.** No supplier; McMaster lists no translucent white acrylic.
  Transmission should be chosen on a sample in front of the lit panels, and
  the 9.5 mm gap with it.
- **LED panels.** Adafruit's CAD (255 x 128 x 13.5) and its product page
  (255 x 127 x 15) disagree and the page warns that batches vary. The M3 boss
  positions used here come from the CAD. Measure a panel before cutting.
- **Controller position.** The panel's HUB75 header is not in its CAD; the
  board is drawn 20 mm from the panel edge at mid height.
- **Button.** Adafruit gives no cut-out diameter or maximum panel thickness;
  the 16.2 mm hole and the 3.0 mm left under the counterbore are estimates.
- **Bracket screw seats.** The brackets' own screws are flat (countersunk)
  head; McMaster's CAD of the brackets shows plain holes. They are drawn
  flush. If the real holes are plain, the heads stand 1.7 mm proud and two
  of them meet inside a corner bracket.
- **Thread reach.** The brackets' screws reach 3.1 mm into the plates; fine
  for a static shell, thin for anything that is carried by its top plate.
- **Heat-set inserts in cast acrylic.** The insert's page says "for
  plastic". Try one on an offcut.
- **Power.** Two panels can draw about 8 A at full white; the supply gives
  3 A. A firmware brightness cap is assumed and not tested.
- **Wiring** (HUB75 ribbon between panels, panel power leads, button leads)
  is not modelled.
- **Mass, stability and heat** are not calculated.

## Regenerating

```sh
cmake --build build -j
python3 tools/carbon_review_session.py --scenario boxlight --out /tmp/boxlight   # draws the part on screen
cp /tmp/boxlight/2p-box-light.carbon-part data/box-light/
freecadcmd data/box-light/derive_upright.py                                      # needs cad/mcmaster/
python3 data/box-light/build_assembly.py
build/workshop_check data/box-light/2p-box-light.carbon-assembly
```
