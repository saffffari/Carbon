# Carbon product and interaction design

## Product thesis

Carbon is both Rhino and Fusion (Alex, 2026-11-29), and it still feels like
an instrument: no workbenches to activate, no setup dialogs, no modes to
enter before touching geometry.

> Open anything. Select the problem. Type the change. Save. Never "enter CAD."

From Rhino it takes the **command line** (type any command, by its Rhino or
Fusion name), free **NURBS curves and surfaces**, and direct moves that just
happen. From Fusion it takes the **timeline** (every change is a feature you
can click, retype, suppress or roll back to), constrained **sketches on
faces**, solid features, and **named parameters**. Neither tradition's
menus come along: one selection, one command, one number, and Enter is
still the whole interaction.

## Timeline and command line

**CURRENT (2026-11-29).** A blank window is an exact document.

1. **The command line** is hidden until `Space`, then one field in the bottom
   bar, its completions opening upwards: letters complete to commands (`bo` → BOX, `fil` → FILLET,
   `interpcrv` → CURVE), arrows choose, `Enter` runs, an empty `Enter`
   repeats the last command, `Esc` or a click elsewhere puts it away. While
   a command runs the same field takes its value, and the value may be an
   expression that names parameters (`len / 2`). `name = expression`
   defines or retypes a parameter from anywhere. What the running command
   wants is the **prompt line**, in the bottom bar after the timeline; a
   finished result sits there for four seconds and fades.
2. **The timeline** opens the bar docked along the bottom of the viewport:
   one glyph per feature in order (the same glyph as the tool that
   made it; the name in the tooltip), and a white bar, the marker, after
   the last active one. The four transport glyphs move the marker; features
   after it are rolled back (faint). A click selects a chip (orange) and
   lights up the bodies it made; a double-click on a sketch reopens it;
   right-click offers edit, suppress, roll back here, delete. A failed
   feature is red with a red underline and says why on hover; a suppressed
   one is struck through.
3. **The feature editor** opens at the bottom right when a chip is
   selected: every number of the feature as a text cell (type `12`, or
   `len`, or `len / 2 + 3`), its settings as rows of words (DIST SYM TWO
   THRU; NEW JOIN CUT INTER), and SUPPRESS / ROLL BACK HERE / DELETE.
   Enter replays. Nothing is a modal dialog.
4. **The browser** replaces the object list in the sidebar: the document's
   name, its parameters (and a row to type a new one), its bodies (an eye
   each; the volume is the tooltip), its sketches and curves. No tool is
   listed there: tools live on the toolbar.
5. **The mesh commands keep their hands.** Q sketches on a face, E extrudes,
   X chamfers, D drills, P push-pulls, U combines, the gumball moves; in an
   exact document each of those commits a feature. New keys: `Shift+F`
   fillet, `Shift+S` shell, `Shift+R` revolve, `Shift+W` sweep, `Shift+L`
   loft, `Shift+B` box, `Shift+C` curve.

6. **One palette of glyphs** heads the sidebar and holds every tool: Sketch; Extrude, Revolve, Sweep, Loft; the primitives; Fillet,
   Chamfer, Shell, Draft, Hole, Push/pull; Combine, Split, Mirror, Pattern;
   curves and surfaces. Rarely used siblings share one button (the small
   chevron lists them; the button then shows the last one used). While a
   sketch is open the same bar holds the sketch tools, the constraints, Look
   at, Extrude, Finish and Discard instead; the running command's options
   (an extrude's NEW / JOIN / CUT / INTERSECT / THROUGH) sit right under it.
   A glyph's word and key are its tooltip; the running tool sits in a solid
   well; a second click puts it away; groups wrap whole. Under the palette,
   one row holds the four selection modes, the four display modes and the
   view layouts; the selected thing's name and size end the sidebar. Nothing
   floats over the model: the sidebar on the left, the bottom bar, the menu
   bar, and the view cube in the corner of the active view are all the
   chrome there is (Alex, 2026-11-29: "keep as much of this stuff on the
   sidebar as you can ... so it's not covering it").
8. **One, two or four views.** The layout glyphs (or `Alt+1` / `Alt+2` /
   `Alt+4`) split the viewport the way Rhino does: Top | Perspective over
   Front | Right for four, Perspective | Top for two. The camera you were
   flying becomes the perspective tile; the others come up as fitted
   orthographic faces. Each tile names its view in its corner; the one the
   pointer is in takes the input, and the view cube sits in its corner.
7. **Right click is "what next".** A still right click (a drag still orbits,
   a double click still re-pivots) opens a short menu of the commands that
   fit the selection: a face offers sketch, push/pull, hole, shell, draft,
   delete face; an edge fillet and chamfer; a body move, mirror, pattern,
   combine, split, delete; nothing selected the creating tools; in a sketch
   the draw tools, extrude, finish and discard. The last command is always
   one row away (Repeat).

Rules that keep this an instrument: a new feature that cannot be built is
refused and nothing changes; an edit that breaks a later feature is
published, the broken chip turns red and says why, and `Ctrl+Z` takes it
back; orange stays selection (the selected chip, the picked curve); the
timeline and the command line are solid neutral panels with one hairline,
like everything else.

## Interaction contract

### Objects first

Opening a file always lands in a useful model view with object selection
active. The user should not need to create a project, choose a template, or
declare an editing mode before inspecting the part.

### Direct first, exact always

Every geometric operation supports direct manipulation for discovery and
numeric entry for authority:

1. Hover or select the thing to change.
2. Invoke a short command or obvious control.
3. Drag to preview at display-frame rate.
4. Type an exact value at any point.
5. Press Enter to commit or Escape to restore the previous revision.

Numeric input uses document units and never silently changes units, rounds a
dimension, or bakes a preview before confirmation.

### Snapping is a ladder, not a settings panel

Every command that places a point asks one snap engine and takes the
strongest thing near the pointer: a point on a body (END, MID, CEN, QUAD:
real B-rep points in an exact document), then where two tracking lines cross
(INT), then a tracking line through the command's own points or a point the
pointer rested on (X / Y / Z, drawn dashed with its distance), then an edge,
a face, and last the grid. The grid snap is soft: it takes a grid point of
the decade on screen only when the pointer is near one, and is free in
between, so precision comes from typing, never from fighting a magnet.
`Alt` held is a free point. The glyph and its label say which rung won; no
toggles, no snap toolbar.

### Primitives are drawn, then typed if you like

A box is three clicks: its base corner, the opposite corner (the base
follows the pointer as a rubber rectangle), then its height (the pointer
moving up the vertical through that corner). A cylinder is centre, rim and
height; a sphere centre and rim. Each step also takes a typed value, and a
typed value wins. Every click goes through the snap ladder, and the height
uses the same soft grid along the normal. The grid snaps per axis to the
decade that is drawn there, within a third of a cell (at most 8 px): what
you see is what you snap to, and between grid points the pointer is free.

### A dropped file lands where it was dropped

Dragging a file onto the window is how an asset enters a design: it lands on
the face under the pointer or on the grid, footprint centred and resting on
it, selected with the gumball for the next move, as one undo step. It never
replaces the document (a `.carbon`, or a drop on an empty window, opens
instead, like double-clicking). It keeps what the file carries: exact
geometry stays exact, an OBJ's materials stay on its parts. Slow reads
happen off the main thread with the elapsed time in the status line.

### Sketches live in the viewport, not in a workbench

Line, rectangle, circle, arc, slot, spline and polygon tools operate on a
pinned work plane. They reuse the main viewport, snapping, command line, and selection
system. A closed profile becomes immediately available to Offset or Extrude;
the user is not moved into a separate sketch application.

**CURRENT first slice (2026-11-21): plane, sketch, constrain, extrude,
repeat.** The loop Alex asked for, in Carbon's own terms:

1. **Pick the plane.** `Q` (or SKETCH) asks for a plane: the three origin
   planes are drawn at the origin and light up under the cursor, as does any
   flat face. Click pins it; a typed number first is the offset along its
   normal. The plane, its grid and its name stay put until the sketch is
   finished. Nothing the cursor passes over can re-pin it.
2. **Draw.** `L` `B` `K` `T` `A` make lines, rectangles, circles, slots and
   arcs as entities with names (`L3`, `C1`, `A2`); the palette adds splines
   (`N4`, through clicked points, Enter finishes, the first point closes)
   and regular polygons (centre, then a corner; a typed number is the
   sides). `A` while drawing a line makes the next segment an arc tangent
   to it, and clicking the chain's own start closes it. A typed length,
   diameter or width becomes a driving dimension; a rectangle is born
   horizontal and vertical. **Fillet** rounds a clicked corner (a typed
   radius first, or a fifth of the shorter side; a number typed next
   retypes it), **Trim** removes the piece between the nearest crossings
   (lit red under the pointer), **Project** brings a body edge in as fixed
   geometry. Any point or entity can be **dragged** with no tool running:
   every relation holds and the rest moves as little as it can.
3. **Constrain from the palette.** Dimension, coincident, horizontal,
   vertical, parallel, perpendicular, tangent, equal, concentric, midpoint,
   symmetric (two points, then the line), collinear and fix are glyphs in
   the palette. With something selected that fits, a click applies it; with
   nothing that fits, the glyph arms itself and the next clicks (geometry,
   never the glyphs drawn on it) complete it, again and again until `Esc`.
   Each also has its key for what the pointer rests on: `H` `V` `P` `N` `G`
   `=` `O` `M` `S` `I` `J` `C` `D` `X` `Y` `A`. Typing a number while
   resting on an entity sets its dimension directly: point, type, Enter; the
   number shows beside it as you type.
4. **Read and edit it.** The sketch section of the sidebar lists every
   constraint as a glyph and what it binds, with an editable value for a
   dimension and a remove mark on hover; a new one can be typed in a small
   grammar (`distance L1 305`, `tangent L1 A2`, `symmetric P1 P2 L3`). Rows and viewport glyphs are the same objects:
   hovering either lights the other, and an edit in one is visible in the
   other in the same frame. The panel states the remaining degrees of
   freedom, or FULLY DEFINED.
5. **Extrude.** `E` drags or takes a typed depth; NEW BODY / ADD / CUT /
   INTERSECT are four explicit chips (`Tab` cycles), THROUGH is a fifth and
   means a cut through everything, both ways. Until a chip is chosen the
   direction decides: into a body cuts, away from it adds. The feature lands
   in the FEATURES list.
6. **Repeat.** `Q` on a face of the result starts the next sketch there.
7. **Retype later.** Each feature row shows its depth, mode and dimensions;
   retyping one replays the list. A change that cannot be built changes
   nothing and says which feature refused.

Rules that keep this an instrument: a relation that conflicts is refused, not
half-applied; nothing solves while a tool is mid-click; glyphs are small
monochrome marks in the sketch ink, dimensions are numbers in the mono face;
the only orange is the selected entity. `Esc` backs out one step at a time
(typed number, selection, then a second `Esc` to discard the sketch) and
`Ctrl+Z` undoes inside the sketch before it touches the model.

### Operations are surgical

In a mesh document (STL, OBJ, PLY, a STEP file opened for viewing) the
primary modeling vocabulary is:

- Offset or PushPull a supported face.
- Add, Cut, or Intersect an extruded profile.
- Add or modify a hole, pocket, slot, boss, or tab.
- Tap a hole or place a standard metric fastener (TARGET).
- Chamfer a supported straight edge.
- Move, copy, rotate, scale, hide, delete, or recolor geometry.

### Threads speak shop language (TARGET)

Thread features accept standard designations directly: typing `M5` where a
hole diameter is expected switches the hole to a tapped hole and derives the
drill diameter from the thread table. Tap suggestions for existing holes are
stated as decisions (`TAP M5×0.8?`), never as forms.

### Finishing is a setting, not a mode (TARGET)

Bevel and subdivision are per-body finishing settings applied to derived
geometry. They read as a few controls in the sidebar, recompute automatically
after every commit, and never open a modifier editor. Selection and commands
keep operating on the base geometry; the finished result is what is displayed
and exported.

Unsupported topology must fail clearly and leave the document unchanged.
Carbon must never imply that a mesh approximation is exact B-rep geometry.

### Preview is disposable; commits are atomic

Pointer movement may update GPU preview state but may not mutate the committed
document. A commit produces one validated revision and one undo step. A failed
validation restores the prior revision and reports the specific reason.

### The original is sacred

Carbon never overwrites an imported source file by default. Editable intent
belongs in a Carbon document/sidecar; manufacturing exports are explicit new
files.

## Product boundaries

Since 2026-11-29 Carbon is a full modeler in exact documents (see "Timeline
and command line" and GEOMETRY.md "Exact modeling core"); the paragraphs
below describe the mesh editor, which keeps its narrow scope. It is designed
for high-frequency minor edits such as hole clearance, face offsets,
pockets, slots, tabs, stock removal, trimming, and chamfers.

The approved September 2026 extension includes static sourced assemblies,
electronics inspection, technical drawing hand-off and bounded native NURBS
patch authoring. Deep parametric history, general continuity-controlled
surfacing, arbitrary trimmed B-rep solid editing, variable-radius blends and
a full constraint solver remain outside the consolidated baseline.

The November 2026 extension draws the parametric line here: one sketch may
carry solved relations between its lines, circles and slots, and a flat,
ordered list of sketch features may be retyped and replayed. Features connect
only through the plane a sketch sits on and the body an extrusion targets.
There is no reorderable tree, no cascade through arbitrary faces and edges,
and no history for the direct tools; a direct edit detaches the feature list
and the interface says so. [GEOMETRY.md](GEOMETRY.md) holds the contract.

New-feature filter: a feature must serve the open → understand → fix →
hand-off loop, hide behind one verb or one toggle, and fit one line in the
controls table. Implementation complexity is acceptable; new document nouns
and workflow modes are not.

When a proposed feature conflicts with opening speed, interaction latency, or
the one-command edit loop, the fast minor-edit workflow wins.

## Visual design language

### Material discipline

Carbon is an opaque near-black instrument. Panels are SOLID, dead-neutral grey
with no tint and no translucency; structure comes from value steps and one
hairline weight, never from a border drawn around every control. Controls are
flat segments: a solid well when active, muted text when idle. Nothing blurs,
nothing glows, nothing is decorated. The viewport is the subject; chrome is a
thin margin around it.

Environment and material controls sit in a bottom drawer that F9 or VIEW
opens, with no tab left behind when it is closed, because they are used less
often than geometry. The Frame (rail) panel and the item catalog appear in
the sidebar only while a frame is being built (rails exist, or a frame tool
runs; `W` starts one); an exact document's sidebar is the browser alone.

### Palette

| Hex | Role | Source |
|---|---|---|
| `#050505` | Viewport canvas (cleared pre-tonemap so ACES lands here) and input wells: the stage is the darkest thing on screen | Neutral monoramp |
| `#0d0d0d` | Panels, menu bar, popups, bottom bar: one solid frame a step lighter than the stage, so the viewport stands out | House neutral |
| `#161616` | Pressed / active segment of a control | Neutral monoramp |
| `#1c1c1c` | Hover | Neutral monoramp |
| `#1a1a1a` | The one hairline weight (panel edges, separators) | Neutral monoramp |
| `#6c6c6c` | Muted and secondary text | Neutral monoramp |
| `#3a3a3a` | Disabled glyphs | Neutral monoramp |
| `#f2f2f2` | Primary ink, wireframe, text, object mode, grid lattice | House neutral |
| `#ff7a2e` | Selection, highlight, face mode, the view cube | TE orange, lifted (2026-11-07) |
| `#2f8fdd` | Snap indicators and point mode | Brightened OP-1 blue |
| `#24bd7e` | Edge mode and positive status | Brightened OP-1 green |
| `#e24b4a` | Destructive warnings and the gumball X handle only | Brightened TE red |

The construction grid is neutral ink at four opacities, never colored: a
fixed real-unit cascade (1 / 10 / 100 / 1000 mm; 0.1 / 1 / 10 / 100 in when
the document reads in inches), each decade fading out as its cells shrink
below ~14 px, axes a step brighter than the heaviest lattice, lines resolved
analytically in `shaders/grid.frag` so they stay antialiased at any zoom and
a soft rim instead of a square edge. Axis colors exist only on the gumball
handles, where they name a drag direction.

### The shaded view

Bodies are the brightest thing on a near-black stage, and they must read as
form at a glance: three tones on a box (lit ~#cecece, turned ~#afafaf, shaded
~#5c5c5c), a full light-to-dark sweep on anything curved, never a wash of
near-white. The rig in `shaders/mesh.frag`:

- **Key** — one directional light that follows the camera (upper left, a
  little toward the viewer, nudged to world up), weight `KEY_W`. It carries
  the shape.
- **Fill** — the active HDRI's irradiance SH, with the HDRI's own level
  divided out (`FILL_W`): any environment gives the same key-to-fill balance.
  The HDRI shapes direction and a little colour; it never floods the view.
- **Reflection** — the SH at the reflected direction (`SPEC_W`), its value
  range boosted for metals (bright panel, dark floor) but not its colour, so
  aluminium stays neutral instead of picking up a blue cast.
- **Ambient** — the drawer's fill knob, a small flat lift, unscaled.
- Contact AO and one soft bounce of screen-space GI in a single view. The
  bounce is depth-aware blurred where it is applied (raw, its per-pixel
  rotation printed a crosshatch on shaded faces) and keeps only 40% of its
  hue: it shapes corners, it never recolours a part.

The default material is dead-neutral grey (`#a8a8a8` albedo) — measured
faces differ by at most one level between channels. Frame parts carry real
finishes the moment they are placed: rails and connectors aluminium, caps
black anodized, feet steel.

Solid means solid: SHADED and RENDERED never draw hidden structure through a
body. Hidden lines are an x-ray read for WIREFRAME and GHOSTED only (VIEW →
HIDDEN LINES is disabled elsewhere).

Selection is orange, and only two marks of it: the part's **outer contour**
(a silhouette edge with the part on one side only, tested by rays a few
pixels to either side; occluded runs dim) and a light orange **wash over its
visible surface**. The wash is drawn on the GPU through the ghost pipeline,
depth-tested against the surface already there, so a T-slot rail's dozen
stacked inner walls are washed once. Drawn as 2D triangles it stacked per
wall and turned a rail into a solid orange bar. The hover pre-highlight is
the same wash in ink.

### Four-color rule

`Tab` cycles OBJECT → POINT → EDGE → FACE. Each mode owns one encoder color:

- OBJECT — white `#f6f4f4`
- POINT — blue `#2f8fdd`
- EDGE — green `#24bd7e`
- FACE — orange `#ff6600`

The mode color appears in the mode strip, sub-object pre-highlight and gizmo
accents — never on the whole scene. Idle wire ink is neutral in every mode;
an active command family may tint it while the command runs. Committed
selection remains orange. The selected state must remain unambiguous against
those colors. Printed technical drawing strokes are always pure black and
follow the separate drawing standard, regardless of viewport wire colors.

### Typography and chrome

Use Inter for compact, readable interface labels and monospace numeric readouts. Mixed-case labels
are appropriate when they make a tool easier to understand. Controls use
small radii (3–4 px), solid fills, no borders and clear hit targets. Tool
glyphs (`src/ui_icons.*`) are **two-tone** line drawings (Alex, 2026-11-29:
"solid color is hard to read"): the part a tool acts on is stroked in the
ink, the body it acts on is a solid shape in the same ink at about a third
of its brightness. The tone follows the ink, so a selected (orange) chip
gets a dark orange body and a disabled glyph a faint one; there is no
second hue. Color belongs to modes and selection, not to tool families. Orange remains the primary
committed-selection accent. Technical output uses the mandated
Neue Haas typography and its own page composition rather than screenshot UI.

### Starting from nothing: rails first

Rails are handled, not commanded (Alex, 2026-11-29: "more like grabbing
handles and sliding ... very much on the rail grid"): a selected or hovered
rail shows a handle on each end and one on its body; drag an end to stretch
it, the body to slide it, and it moves on the profile's own lattice,
clicking onto joints, ends, faces, slot centre lines and the length that
closes a rectangle, with a pulse when a snap engages and the length counting
beside the handle. Brackets, caps and mounted parts come along; a bracket
whose joint is gone says so in red.

A blank window is a one-metre bench, not a reference cube: the 10 / 100 mm
grid reads as a floor and `W` lays the first rail where you click. RAIL stays
armed after each commit (click the next start — end and mid snaps on the rail
you just laid — drag an axis, type a length, Enter) and Escape ends the run,
so a frame goes down like bricks; a bare Enter in the run seats the bracket
on the newest joint. Connectors are a palette of four words (angle, cube,
cap, foot) placed with one click on a joint marker or a rail end. The
distance between two parallel rails is driven by typing it (`Alt+D`), and a
rail's role is one word (fixed, slides, powered) chosen in its details and
carried into the BOM. A committed body that dwarfs the scene, or the first
body of a document, is framed automatically. The selected-object panel is one
headline line per object; sourcing and component records sit behind a
disclosure.

### Discovery and low-frequency controls

Home opens the searchable shortcut reference and editor. Bindings are saved,
conflicts are rejected, and Frame All remains a separately named action.
Default `F5` opens native NURBS surfaces; `F7`, `F8` and `F9` open Technical Drawings, Workshop and the Materials &
Lighting drawer. `Alt+Left/Right` changes HDRI; the operating system's Alt+Tab
task switch is not repurposed. HDRI ground controls state their relative units.

The selected-object inspector presents measured mesh dimensions, source
identity and relevant component settings. Light/display controls operate on
recorded emitters and their powered state. An emitting surface must be
identified explicitly; a component's metal housing must not glow merely
because it contains an LED.

### One tree: what a thing belongs to, and how it is held

**CURRENT first slice (2026-11-21).** Alex asked for Fusion's component tree,
activation, relationships and joints, but easier to follow and without "tons
of capability". Fusion keeps three things apart that a person thinks of as
one: where a part sits in the browser, what it is jointed to, and what moves
when something moves. Carbon keeps them together. The tree appears in the
sidebar (COMPONENTS, in place of the flat object list) whenever a Workshop
assembly is shown in the viewport.

1. **One tree.** A row is a component: one part, or a group of parts. Nesting
   has exactly one meaning: the child is carried by its parent. Slide, turn or
   hide the parent and everything under it goes along. There is no second
   graph of relationships to consult.
2. **One word for how a part is held.** `RIGID` (it does not move inside its
   parent), `REVOLUTE` (it turns about one axis), `SLIDER` (it slides along
   one axis). Rigid is the default and is left unsaid on the row; a part that
   can move carries `TURN` or `SLIDE` and its value. That is the whole
   relationship model: no mates list, no solver, nothing that can be over- or
   under-constrained.
3. **One active component.** The assembly itself to begin with. A click in
   the viewport selects among the active component's own children; a second
   click on the same thing (or `Enter`) goes into it; `Esc` comes back out,
   one level at a time, leaving what you were in selected. Everything outside
   the active component is drawn as a faint ghost, loses its edge ink, and
   lets clicks pass through, so "what am I working on" is always visible and
   context is never in the way. The path is written at the top of the
   viewport (`2P BOX LIGHT > LIGHT ENGINE`) and each word is a way back. A
   row anywhere in the tree can be clicked directly.
4. **Hold a part with `J`.** Click a flat face on the part that moves, then
   the part that holds it (empty space means the active component), then
   choose the word (`Tab` cycles, `Enter` commits). Nothing jumps: the link is
   declared where the parts are. The face's centre and normal become the
   link's origin and axis, drawn in the viewport in the assembly violet. The
   part moves under its holder in the tree, because that is what being held
   means.
5. **Move what can move by pointing and typing.** Select a revolute or slider
   part and type a value, exactly as a sketch dimension is typed; the strip at
   the top states `NAME  SLIDER  IN  HOLDER`, the value, and two cells for
   its limits. A value outside the limits is refused, never clamped.
6. **Stacks.** Three or more siblings of the same kind, all rigid, collapse
   into one row with a count (`SEAM BRACKET x 12`); opening it lists them.
7. **Made parts show how they were made.** A component whose geometry is a
   body of a `.carbon-part` lists that body's sketch features under it while
   it is active.

Rules that keep this an instrument: a link that would make a part carry its
own holder is refused; reparenting never moves anything in space; undo
restores records and geometry together and the view stays the assembly; the
tree never shows a state the records do not hold.

Not in this slice, and visible as such rather than half-working: parts are
not dragged (a rigid part is re-placed through the records, not with the
move tool, and the gumball is off while an assembly is shown); a link's axis
comes from a flat face only; a made part's features are listed here but
edited by opening the part; a direct modelling tool used on the assembly
still detaches the view, says so, and `Ctrl+Z` brings it back.

The reference Alex pointed at is CW&T's CADgang, a viewer and markup tool
built for its makers' own work. Taken from it: a joint is two clicks (the
part that moves, then what it moves on, empty space meaning ground), a
joint's parent carries it, rows are plain names in assembly folders, and one
click isolates. Not taken: joints as a graph beside the tree, seven joint
types, exploded views.

### Workshop and hand-off truth

Components keep supplier identity, a purchase page, dated price snapshots,
CAD/drawing evidence and hashes. Pin geometry, nets and physical route metadata
share component identity. Missing evidence is visible. A custom part needs a
manufacturing strategy; a source mesh alone does not establish it.

Drawing title/client/studio/revision fields are optional and blank by default.
Only a supplied authentic stamp may appear. Overall mesh dimensions are useful
for review, but do not invent nominal fits, tolerances, thread specifications
or a fabrication approval. PDF/SVG drawings and the build review preserve that
distinction in their metadata.

### Status and failure language

Status text should be short and actionable:

- `CUT 6.00 MM`
- `SELECT A PLANAR FACE`
- `PROFILE IS OPEN`
- `RESULT WOULD BE NON-MANIFOLD — NOT COMMITTED`

Do not expose raw kernel exception text in the primary UI. Preserve detailed
diagnostics in logs and tests.

## References

- [Teenage Engineering OP-1 guide](https://teenage.engineering/guides/op-1/original/layout)
- [Teenage Engineering palette and philosophy](https://blakecrosley.com/guides/design/teenage-engineering)
- [OP-XY grayscale monoramp](https://lospec.com/palette-list/teenageengineering-op-xy)
- [OP-1 screen graphics, Figma community](https://www.figma.com/community/file/1107218520343060211/op-1-screen-graphics)
- [OP-1 Field vector kit, Figma community](https://www.figma.com/community/file/1129880749733211997/teenage-engineering-op-1-field)
