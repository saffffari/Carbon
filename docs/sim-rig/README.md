# Sim rig: concept drawings and parts

Alex's stowable racing cockpit around a Fanatec ClubSport DD, CSL Elite
Pedals V2 and a CSL P1 V2 wheel, no monitor on the rig. This folder is the
design record that feeds item's configurator; Carbon's rail system builds the
axis-aligned deployed base (`data/cockpit-base.aluframe`) but cannot yet lay
the raked uprights or knee struts drawn here.

| File | What |
|---|---|
| `sheet1_side.{pdf,png,svg}` | Side, joined for racing: the cart (pedals raised, vertical 250 uprights with birch wings, 500 deck rails, doubled birch plate) pinned to the chair through 250 splice rails |
| `sheet2_plan.{pdf,png,svg}` | Plan, joined: two 580 wide cube frames, every cross piece a 500 |
| `sheet3_front.{pdf,png,svg}` | Cart, front: lower frame with the birch base, legs, upper frame, uprights, deck, plate |
| `sheet4_chair.{pdf,png,svg}` | The desk chair, sprung: rocker on the front legs, coil shock at the rear, lock plates, back posts on a pinned stay, sliding lumbar rail, armrests |
| `components.md` | What to buy: the all-40×40 stock order, plywood panels, shock and hinge, casters, pins, with sources and price ranges seen on 2026-11-07 |
| `parts.md` | Earlier item-vocabulary geometry of the folding version, kept for reference |
| `build_drawings.py` | Parametric source of the four sheets (2Photon paper register) |
| `build_drawings_v1_folding.py`, `build_drawings_v2_cart.py` | Earlier iterations, kept for reference |

Regenerate after changing a parameter at the top of the script:

```sh
cd /home/alex/2photon-design && MPLBACKEND=Agg .venv/bin/python /home/alex/elements/carbon/docs/sim-rig/build_drawings.py
```

## Design decisions recorded 2026-11-07 (v3, the one to build)

- Two objects in one language: a cart and a chair, each a 40×40 cube frame
  on four 250 legs and four leveling casters, lower frame plus upper frame,
  580 wide. They meet end to end; two 250 splice rails bolted to the cart's
  upper rails pin into the chair's rocker rails. Pinned, the joint carries
  the brake push and locks the suspension.
- All 40×40, every piece a stock 1000, 500 or 250, square ends. Stiffness
  comes from plywood webs: a birch base on the cart's lower frame, birch
  gusset wings at the uprights, a doubled birch wheelbase plate. A 40×80
  would have been a stiffer single rail; two 40×40 with a glued and bolted
  ply web is a stiffer built-up beam, and it is the warmer object.
- Uprights are vertical 250 posts on the upper rails, no diagonals, braced by
  the wings; the 500 deck rails cantilever 230 back toward the driver.
- Pedals raised to the chair: pedal rails on low cross members at 183 above
  the floor against a 451 seat board. Wheel axis about 849 above the floor.
- The chair is the desk chair. Its upper frame is a rocker hinged on the
  front legs and carried at the rear by a 190 × 50 mountain-bike coil shock,
  about 40 mm of travel for the back; 250 lock plates on the rear legs pin it
  rigid. Birch seat with waterfall edge, 500 back posts on pivots with a
  pinned 250 stay (10° desk, 20° racing), a lumbar rail that slides in the
  posts' slots, armrests on 250 posts.
- Sourcing: generic European-standard 40-series 8 mm-slot extrusion, Amazon
  bracket kits, zinc pivot joints for the back, a proper steel-pin hinge for
  the rocker, clone leveling casters, a used MTB shock. item is the design
  reference only. One accent color on the straps and the coil.
- Not designed: the wheelbase plate hole pattern (from the Fanatec guide),
  spring rate for Alex's weight (start at 350 lb/in), cable routing, and a
  check of pedal and wheel distances against his own measurements.
