# Carbon product and interaction design

## Product thesis

Carbon is the fastest path from an existing part to a small manufacturing
change. It is not a general CAD environment.

> Open anything. Select the problem. Type the change. Save. Never "enter CAD."

The application should feel closer to a camera, instrument, or hand tool than
an engineering suite. There are no workbenches to activate, trees to rebuild,
or setup dialogs before the user can touch geometry.

The product wins when a modification that would require launching and
navigating a full CAD system becomes one selection, one command, one number,
and Enter.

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

### Lightweight profiles, not a sketch workbench

Polyline, rectangle, circle, arc, and slot tools operate on the selected
planar face or an explicit work plane. They reuse the main viewport, snapping,
command line, and selection system. A closed profile becomes immediately
available to Offset or Extrude; the user is not moved into a separate sketch
application.

### Operations are surgical

The primary modeling vocabulary is:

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

Carbon is designed for high-frequency minor edits such as hole clearance,
face offsets, pockets, slots, tabs, stock removal, trimming, and chamfers.

The approved September 2026 extension includes static sourced assemblies,
electronics inspection, technical drawing hand-off and bounded native NURBS
patch authoring. Deep parametric history, general continuity-controlled
surfacing, arbitrary trimmed B-rep solid editing, variable-radius blends and
a full constraint solver remain outside the consolidated baseline. A parametric
timeline belongs to the separately requested follow-up branch.

The parametric line is drawn at parameters, not constraints: a committed
feature exposes its typed values for re-editing (TARGET), but sketches never
carry solved relationships and edits never cascade through a dependency
graph.

New-feature filter: a feature must serve the open → understand → fix →
hand-off loop, hide behind one verb or one toggle, and fit one line in the
controls table. Implementation complexity is acceptable; new document nouns
and workflow modes are not.

When a proposed feature conflicts with opening speed, interaction latency, or
the one-command edit loop, the fast minor-edit workflow wins.

## Visual design language

### Material discipline

Carbon keeps an opaque modeling viewport behind selective blurred, tinted
glass controls. The sidebar and compact viewport overlays use a restrained
neutral/cool tint with sufficient blur and ink contrast to stay readable over
arbitrary geometry. Translucency belongs to useful controls, not the geometry
itself; it must never obscure a selected face, dimension or operation preview.

Neutral gray remains the primary background. Panel identity comes from
semantic controls, legible ink and fine edges, with subtle corner rounding.
Tint is restrained; glossy decoration, excessive blur and full-window chrome
must not compete with the model. Environment and material controls sit in a
disclosable bottom drawer because they are used less often than geometry.

The interface retains compact instrument-like labels and clear semantic colors
while adopting the requested contemporary glass material. It shares Photon's
Vulkan core but owns its interaction and visual language.

### Palette

| Hex | Role | Source |
|---|---|---|
| `#0d0d0d` | Viewport canvas; never pure black | House neutral |
| `#121212` | UI wells and panels | Neutral monoramp |
| `#2c2c2c` | Grid, hairline borders, inactive strokes | Neutral monoramp |
| `#3f3f3f` | Raised elements and hover | Neutral monoramp |
| `#7a7a7a` | Muted and secondary text | Neutral monoramp |
| `#f2f2f2` | Primary ink, wireframe, text, object mode | House neutral |
| `#ff6600` | Selection, highlight, face mode | TE safety orange |
| `#2f8fdd` | Snap indicators and point mode | Brightened OP-1 blue |
| `#24bd7e` | Edge mode and positive status | Brightened OP-1 green |
| `#e24b4a` | X axis and destructive warnings only | Brightened TE red |

Axes remain CAD-conventional: X red, Y green, Z blue.

### Four-color rule

`Tab` cycles OBJECT → POINT → EDGE → FACE. Each mode owns one encoder color:

- OBJECT — white `#f6f4f4`
- POINT — blue `#2f8fdd`
- EDGE — green `#24bd7e`
- FACE — orange `#ff6600`

The mode color appears in the mode strip, sub-object pre-highlight and gizmo
accents. Committed selection remains orange. Persistent wire color can identify
components/materials without hover, while active operation previews use
distinct semantic colors. The selected state must remain unambiguous against
those colors. Printed technical drawing strokes are always pure black and
follow the separate drawing standard, regardless of viewport wire colors.

### Typography and chrome

Use Inter for compact, readable interface labels and monospace numeric readouts. Mixed-case labels
are appropriate when they make a tool easier to understand. Controls use
subtle rounding, restrained tinted blur and clear hit targets. Orange remains
the primary committed-selection accent. Technical output uses the mandated
Neue Haas typography and its own page composition rather than screenshot UI.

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
