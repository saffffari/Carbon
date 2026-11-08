# Sim rig: concept drawings and parts

Alex's stowable racing cockpit around a Fanatec ClubSport DD, CSL Elite
Pedals V2 and a CSL P1 V2 wheel, no monitor on the rig. This folder is the
design record that feeds item's configurator; Carbon's rail system builds the
axis-aligned deployed base (`data/cockpit-base.aluframe`) but cannot yet lay
the raked uprights or knee struts drawn here.

| File | What |
|---|---|
| `sheet1_side.{pdf,png,svg}` | Side, docked: the 1 m cart (pedals at GT height, 55° uprights on pivot joints, 284 mm cantilevered wheel deck, column brace) rolled in between the chair's front legs and pinned |
| `sheet2_plan.{pdf,png,svg}` | Plan: 580 outside, 500 clear, every cross piece a 500; the chair's legs straddle the cart rails |
| `sheet3_front.{pdf,png,svg}` | Front: the torsion box of uprights, deck rails, cross tie and plate; chair legs dotted behind |
| `sheet4_chair.{pdf,png,svg}` | The chair alone: four 250 legs, 500 runners and rails, 500 back posts on 250 stays, seat at 388 |
| `components.md` | What to buy: the stock order (1000 / 500 / 250 only), generic connectors, pivot joints, casters, pins, plate, foam, straps, with sources and price ranges seen on 2026-11-07 |
| `parts.md` | Earlier item-vocabulary geometry of the folding version, kept for reference |
| `build_drawings.py` | Parametric source of the four sheets (2Photon paper register) |
| `build_drawings_v1_folding.py` | The earlier one-piece folding rig and its seat, kept for reference |

Regenerate after changing a parameter at the top of the script:

```sh
cd /home/alex/2photon-design && MPLBACKEND=Agg .venv/bin/python /home/alex/elements/carbon/docs/sim-rig/build_drawings.py
```

## Design decisions recorded 2026-11-07 (v2, the one to build)

- Two objects, not one. A 1 m cart on four leveling casters carries the
  pedals and the wheel deck and rolls away; a rigid chair on 250 legs stays
  in the room as furniture. The cart slides in between the chair's front legs
  and two pins through the legs into the cart rails lock it. The pins take the
  brake push; their holes (three at 50 mm, six for guests) are the
  seat-to-pedal adjustment.
- Every extrusion is a stock 1000, 500 or 250 with square ends, bought
  pre-cut and reusable. Angled joints are pivot joints, so there are no mitres.
- 40×80 for the side rails, uprights, deck rails, pedal rails and the front
  seat rail; 40×40 for everything else. 500 clear between the side rails.
- Uprights 500 long at about 55°, standing forward of the pedals and leaning
  back toward the driver, with a vertical 250 column brace under each one;
  the 500 deck rails float about 284 mm back over the knees. Rake is tuned on
  the bench with the pivot joints.
- Pedal cross members sit flush with the rail bottoms so the pedal rails are
  223 mm above the floor against a 388 mm seat: a GT position, heels about
  120 below the hips. The wheel axis lands about 813 above the floor, 425
  above the seat; the plate slides on the deck rails for reach.
- Seat: plywood on a 40×40 rear and 40×80 front rail (the 40 step is the
  tilt), plywood back on 500 posts at 25°, 50 rebond under 30 soft foam, two
  ratchet straps per board around cushion, board and rails. No screws in the
  boards, nothing folds.
- Sourcing: generic European-standard 40-series 8 mm-slot extrusion and
  connectors, clone leveling casters (VEVOR GD-80S, the Footmaster mechanism
  behind item's caster), SendCutSend plate. item is the design reference
  only. One accent color: orange straps, or red if the casters are item's.
- Not designed: the wheelbase plate hole pattern (from the Fanatec guide),
  cable routing, and a check of the pedal and wheel distances against Alex's
  own measurements before drilling the pin holes.
