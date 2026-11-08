# Sim rig: concept drawings and parts

Alex's stowable racing cockpit around a Fanatec ClubSport DD, CSL Elite
Pedals V2 and a CSL P1 V2 wheel, no monitor on the rig. This folder is the
design record that feeds item's configurator; Carbon's rail system builds the
axis-aligned deployed base (`data/cockpit-base.aluframe`) but cannot yet lay
the raked uprights or knee struts drawn here.

| File | What |
|---|---|
| `sheet1_side.{pdf,png,svg}` | Side elevation, deployed: 40×80 uprights forward of the pedals leaning back toward the driver, wheel deck cantilevered back over the knees, 45° knee struts from the front, pedal deck, seat, casters and pads |
| `sheet2_plan.{pdf,png,svg}` | Plan: 600 outside / 520 clear, pedal deck rails 300 apart on two cross members |
| `sheet3_front.{pdf,png,svg}` | Front: the torsion box of uprights, deck rails, cross tie and plate |
| `sheet4_seat.{pdf,png,svg}` | Seat module: plywood seat on a 40×40 and a 40×80 rail for the tilt, plywood back on raked 40×40 posts hinged on the rear rail, rebond + soft foam, orange ratchet straps, the fold |
| `parts.md` | Cut list and connections for the configurator, hardware it does not sell, what the frame still lacks |
| `build_drawings.py` | Parametric source of all three sheets (2Photon paper register) |

Regenerate after changing a parameter at the top of the script:

```sh
cd /home/alex/2photon-design && MPLBACKEND=Agg .venv/bin/python /home/alex/elements/carbon/docs/sim-rig/build_drawings.py
```

## Design decisions recorded 2026-11-07

- 40×80 everywhere a moment lives (side rails, uprights, deck, pedal deck,
  seat rails), 40×40 for ties and struts. Line 8 throughout.
- Uprights stand forward of the pedals and lean back at 60° toward the
  driver; the deck cantilevers about 195 mm back over the knees so the
  wheelbase floats; a 45° knee strut from the front triangulates only the
  lower third. ClubSport DD is 12 Nm: the deck cross tie and the plate close the
  torsion box, and the pair of uprights works together through the side rails.
- The load-cell brake is the heaviest load on the rig. Its deck is two 40×80
  rails spanning two cross members and bolted at every crossing, so braking
  force runs along the rails into both side rails.
- Leveling casters at all four corners instead of casters plus pads: roll
  the rig, then screw each foot down to lift its wheel. The item Jacking
  Castor D62 (red knob, RAL 9006) is the reference; Footmaster GD-60S/F and
  the VEVOR GD-80S set are the same mechanism cheaper. Stem type, because the
  40 mm face on the floor has one slot. See `parts.md`.
- One accent color. If the casters are item's, the straps go red to match
  the knobs; otherwise orange.
- Seat (sheet 4, from Alex's references: the strapped foam bench, the layered
  foam block under one buckle, the aluminium Chandigarh chair, the orange
  cushions on the folded-steel lounger): a plywood seat on a 40×40 rear rail
  and a 40×80 front rail, so the 6° tilt comes from stock heights; a plywood
  back on 40×40 posts raked 25°, hinged on the rear rail and pinned by two
  stays with three positions; 50 mm rebond foam under 30 mm soft foam on the
  seat, 40 + 20 on the back; two 25 mm orange ratchet straps per board wrap
  cushion, board and rails, so nothing is screwed to the boards and the
  cushions stay on when the back folds forward onto the seat.
- Not designed yet: the stow mechanism (hinged upright foot, pinned strut,
  sliding or folding seat module), gussets, exact heights against the desk.
