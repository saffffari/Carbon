# 6Photon — visual design language

OP-1 display aesthetic: flat vector graphics on near-black, monospace all-caps labels
(0.12em letter-spacing), four accent colors that each *mean* something — like the OP-1's
four color-coded encoders. Standalone app; cherry-picks Photon's Vulkan core but does NOT
inherit its amber/BASF UI theme.

## Palette

| Hex       | Role                                              | Source |
|-----------|---------------------------------------------------|--------|
| `#0b0b0e` | viewport canvas (near-black, not pure black)      | OP-XY monoramp `#16161d` neighborhood |
| `#16161d` | UI wells / panels                                 | OP-XY monoramp |
| `#2f2f36` | grid lines, hairline borders, inactive strokes    | OP-XY monoramp |
| `#484850` | raised elements, hover                            | OP-XY monoramp |
| `#797982` | muted / secondary text                            | OP-XY monoramp |
| `#f6f4f4` | primary ink: wireframe lines, text, object-mode   | OP-XY monoramp (off-white, never pure #fff) |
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

## References

- TE palette + philosophy: https://blakecrosley.com/guides/design/teenage-engineering
  (5 colors: orange #ff6600, true black, white, aluminum #d4d4d4, screen-green)
- OP-XY grayscale monoramp: https://lospec.com/palette-list/teenageengineering-op-xy
- OP-1 layout guide (official): https://teenage.engineering/guides/op-1/original/layout
- OP-1 screen graphics, redrawn vector (Figma community): https://www.figma.com/community/file/1107218520343060211/op-1-screen-graphics
- Full OP-1 field vector kit (Figma community): https://www.figma.com/community/file/1129880749733211997/teenage-engineering-op-1-field
- Encoder color hexes (color-hex TE palette): blue #1270b8 · green #1aa167 · red #ce2021 · yellow #ffc003 · gray #bdbdbd
