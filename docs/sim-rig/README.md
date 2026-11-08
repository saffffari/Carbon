# Sim rig: concept drawings and parts

Alex's stowable racing cockpit around a Fanatec ClubSport DD, CSL Elite
Pedals V2 and a CSL P1 V2 wheel, no monitor on the rig. This folder is the
design record that feeds item's configurator; Carbon's rail system builds the
axis-aligned deployed base (`data/cockpit-base.aluframe`) but cannot yet lay
the raked uprights or knee struts drawn here.

| File | What |
|---|---|
| `sheet1_side.{pdf,png,svg}` | Side elevation, deployed: raked 40×80 uprights, 257 mm cantilevered wheel deck, 45° knee struts, pedal deck, seat boards, casters and pads |
| `sheet2_plan.{pdf,png,svg}` | Plan: 600 outside / 520 clear, pedal deck rails 300 apart on two cross members |
| `sheet3_front.{pdf,png,svg}` | Front: the torsion box of uprights, deck rails, cross tie and plate |
| `parts.md` | Cut list and connections for the configurator, hardware it does not sell, what the frame still lacks |
| `build_drawings.py` | Parametric source of all three sheets (2Photon paper register) |

Regenerate after changing a parameter at the top of the script:

```sh
cd /home/alex/2photon-design && MPLBACKEND=Agg .venv/bin/python /home/alex/elements/carbon/docs/sim-rig/build_drawings.py
```

## Design decisions recorded 2026-11-07

- 40×80 everywhere a moment lives (side rails, uprights, deck, pedal deck,
  seat rails), 40×40 for ties and struts. Line 8 throughout.
- Uprights rake forward at 60° and stop 257 mm short of the deck end so the
  wheelbase floats; a 45° knee strut from behind triangulates only the lower
  third. ClubSport DD is 12 Nm: the deck cross tie and the plate close the
  torsion box, and the pair of uprights works together through the side rails.
- The load-cell brake is the heaviest load on the rig. Its deck is two 40×80
  rails spanning two cross members and bolted at every crossing, so braking
  force runs along the rails into both side rails.
- Casters at the rear corners, leveling pads at the front. Seat is two plywood
  boards with cushions held by orange ratchet straps.
- Not designed yet: the stow mechanism (hinged upright foot, pinned strut,
  sliding or folding seat module), gussets, exact heights against the desk.
