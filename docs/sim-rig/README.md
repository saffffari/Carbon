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
| `sheet5_detachable.{pdf,png,svg}` | Option B: the seat is a rigid chair with its own legs that slides onto the rig and pins in three positions; only the 1000 mm rig cart stows |
| `parts.md` | Cut list and connections in item vocabulary (the geometry reference), hardware it does not sell, what the frame still lacks |
| `components.md` | What to actually buy: generic 40-series 8 mm-slot extrusion and connectors, clone leveling casters, pins, plate, foam, straps, with sources and price ranges seen on 2026-11-07 |
| `build_drawings.py` | Parametric source of all three sheets (2Photon paper register) |

Regenerate after changing a parameter at the top of the script:

```sh
cd /home/alex/2photon-design && MPLBACKEND=Agg .venv/bin/python /home/alex/elements/carbon/docs/sim-rig/build_drawings.py
```

## Design decisions recorded 2026-11-07

- Sourcing (2026-11-07): not an item order. The rig is not a precision
  instrument; generic European-standard 40-series extrusion with 8 mm slots
  is the same system dimensionally and a fraction of the price. item stays
  the design reference (and the caster to clone). See `components.md`.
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
- Not designed yet: the stow mechanism for option A (hinged upright foot,
  pinned strut, nesting modules), gussets, exact heights against the desk.

## Two ways to stow (2026-11-07, to test)

| | A: one folding unit (sheets 1 to 4) | B: detachable chair + rig cart (sheet 5) |
|---|---|---|
| Seat | folds forward on a hinge, pinned stays | rigid chair with fixed back, lives in the room as furniture |
| Rig | whole frame, 1450 long, folds and nests | 1000 mm cart with pedals and wheel deck, nothing folds |
| Stowed size | one block, depends on the fold | cart 1000 × 600 × 735 rolled away; the chair stays out |
| Brake load into the seat | through the seat rails bolted to the side rails | through two pins into the chair runners; pins must be steel, 10 mm or more |
| Guest adjustment | separate slide or re-bolting | the three pin holes, 50 mm steps, for free |
| Hardware | hinges, stays, lock pins, nesting guides | two runners, two guide blocks, two pins, four chair legs |
| Risk | rigidity of the folding joints under 12 Nm and load-cell braking | chair stability as a standalone chair at 320 mm seat height; two things to store |

B is the easier build and the one Alex's shell-seat references point at (one
seat, two bases). A keeps everything in one piece. Test B first.
