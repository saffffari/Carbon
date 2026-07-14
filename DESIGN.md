# 6Photon — visual design language

OP-1 display aesthetic: flat vector graphics on near-black, monospace all-caps labels
(0.12em letter-spacing), four accent colors that each *mean* something — like the OP-1's
four color-coded encoders. Standalone app; cherry-picks Photon's Vulkan core but does NOT
inherit its amber/BASF UI theme.

## Palette

| Hex       | Role                                              | Source |
|-----------|---------------------------------------------------|--------|
| `#0d0d0d` | viewport canvas ("5% black", never pure)          | house tone (iconer BLACK_TONE), dead neutral |
| `#121212` | UI wells / panels                                 | neutral monoramp |
| `#2c2c2c` | grid lines, hairline borders, inactive strokes    | neutral monoramp |
| `#3f3f3f` | raised elements, hover                            | neutral monoramp |
| `#7a7a7a` | muted / secondary text                            | neutral monoramp |
| `#f2f2f2` | primary ink: wireframe lines, text, object-mode   | house tone (iconer WHITE_TONE) |
| `#ff6600` | **selection + highlight + face mode** — TE safety orange | TE brand orange |
| `#2f8fdd` | snap indicators, point mode                       | brightened from OP-1 encoder blue `#1270b8` for dark bg |
| `#24bd7e` | edge mode, positive status (SNAP ON)              | brightened from OP-1 encoder green `#1aa167` |
| `#e24b4a` | X axis / destructive only                         | TE red `#ce2021` brightened |

Axes stay CAD-conventional: X red, Y green, Z blue (gnomon + space-invader cube).

## The four-color rule (the OP-1-ism)

Tab cycles OBJECT → POINT → EDGE → FACE. Each mode owns one encoder color:
- OBJECT = white `#f6f4f4`
- POINT  = blue  `#2f8fdd`
- EDGE   = green `#24bd7e`
- FACE   = orange `#ff6600`

Mode color appears in: the mode indicator strip, sub-object hover pre-highlight, and
gizmo accents. Actual *selection* is always orange regardless of mode.
Discipline rule: max ONE accent color doing work per screen region — everything else
stays in the gray monoramp. TE's whole trick is restraint.

## Typography

Monospace everywhere. Labels ALL-CAPS with 0.12em tracking; numbers/readouts mixed.
Flat everything: no gradients, no glow, no rounded-blob UI. 1px hairlines.
LINEWORK chrome: buttons and toggles are outlined, not filled — structure is
drawn in strokes on the dark neutral ground. Orange appears ONLY as selection
and the view cube; everything else speaks in ink and grays.

## References

- TE palette + philosophy: https://blakecrosley.com/guides/design/teenage-engineering
  (5 colors: orange #ff6600, true black, white, aluminum #d4d4d4, screen-green)
- OP-XY grayscale monoramp: https://lospec.com/palette-list/teenageengineering-op-xy
- OP-1 layout guide (official): https://teenage.engineering/guides/op-1/original/layout
- OP-1 screen graphics, redrawn vector (Figma community): https://www.figma.com/community/file/1107218520343060211/op-1-screen-graphics
- Full OP-1 field vector kit (Figma community): https://www.figma.com/community/file/1129880749733211997/teenage-engineering-op-1-field
- Encoder color hexes (color-hex TE palette): blue #1270b8 · green #1aa167 · red #ce2021 · yellow #ffc003 · gray #bdbdbd
