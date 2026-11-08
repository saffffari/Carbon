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
| `sheet4_chair.{pdf,png,svg}` | The desk chair, cantilever: base frame on casters, A-frame 250 legs to an apex pin, lever arms carrying the seat, back posts on a pinned stay, sliding lumbar rail, armrests, a coil shock from the arms down to the base |
| `components.md` | What to buy: the all-40×40 stock order, plywood panels, shock, apex pin and lever plates, casters, pins, with sources and price ranges seen on 2026-11-07 |
| `parts.md` | Earlier item-vocabulary geometry of the folding version, kept for reference |
| `build_drawings.py` | Parametric source of the four sheets (2Photon paper register) |
| `build_drawings_v1_folding.py`, `build_drawings_v2_cart.py` | Earlier iterations, kept for reference |

Regenerate after changing a parameter at the top of the script:

```sh
cd /home/alex/2photon-design && MPLBACKEND=Agg .venv/bin/python /home/alex/elements/carbon/docs/sim-rig/build_drawings.py
```

## Design decisions recorded 2026-11-07 (v4, the one to build)

- Two objects in one language: a 40×40 cart (cube frame on four 250 legs)
  and a 40×40 chair (base frame, A-frame legs, lever arms), both on leveling
  casters, both 580 wide. They meet end to end; two 250 splice rails bolted
  to the cart's upper rails pin into the chair's lever arms. Pinned, the
  joint carries the brake push and locks the suspension.
- All 40×40, every piece a stock 1000, 500 or 250, square ends. Stiffness
  comes from plywood webs: a birch base on the cart's lower frame, birch
  gusset wings at the uprights, a doubled birch wheelbase plate. A 40×80
  would have been a stiffer single rail; two 40×40 with a glued and bolted
  ply web is a stiffer built-up beam, and it is the warmer object.
- Uprights are vertical 250 posts on the upper rails, no diagonals, braced by
  the wings; the 500 deck rails cantilever 230 back toward the driver.
- Pedals raised to the chair: pedal rails on low cross members at 183 above
  the floor against a 451 seat board. Wheel axis about 849 above the floor.
- The chair is the desk chair, a cantilever after the extrusion spring chair
  Alex found: a 500 base frame on casters, two 250 legs a side meeting on a
  12 mm apex pin, and a 500 lever arm each side hanging from the pin on 6 mm
  lever plates. The weight sits 170 behind the pin; a 250 × 75 mountain-bike
  coil shock runs from under the arms' rear cross member down to the front
  base cross member, 184 below the pin, so the seat moves about 1:1 with the
  stroke (11 mm sag at 80 kg on a 350 lb/in spring, up to 70 of travel). No
  lock to build: the splice pins hold the arms when racing. Birch seat with
  waterfall edge, 500 back posts on pivots with a pinned 250 stay (10° desk,
  20° racing), a lumbar rail that slides in the posts' slots, armrests on 250
  posts.
- Sourcing: generic European-standard 40-series 8 mm-slot extrusion, Amazon
  bracket kits, zinc pivot joints for the back, a ground steel pin in bronze
  bushes at the apex, clone leveling casters, a used MTB shock. item is the design
  reference only. One accent color on the straps and the coil.
- Not designed: the wheelbase plate hole pattern (from the Fanatec guide),
  spring rate for Alex's weight (the sheet assumes 80 kg and 350 lb/in), cable routing, and a
  check of pedal and wheel distances against his own measurements.
