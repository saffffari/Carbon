# Sim rig, deployed frame: parts for the item configurator

Concept 2026-11-07 for Alex's rig: Fanatec ClubSport DD (12 Nm), CSL Elite
Pedals V2 (load cell), CSL P1 V2 wheel. No monitor on the rig. The three
sheets in this folder (`sheet1_side`, `sheet2_plan`, `sheet3_front`) are the
geometry; `build_drawings.py` regenerates them from the parameters at its top.
Everything is Line 8 (8 mm slot). Verify every article number and the exact
connector type in item's configurator before ordering; nothing below is a
confirmed item part number.

## Profiles (cut to length by item)

| Qty | Profile | Cut (mm) | Ends | Role |
|---:|---|---:|---|---|
| 2 | Profile 8 40×80 natural | 1200 | square | side rails, 80 vertical, 520 clear between them |
| 2 | Profile 8 40×80 natural | 625 | 60° both ends | raked uprights, 80 in the fore-aft plane, foot at x = 808 on the rail top |
| 2 | Profile 8 40×80 natural | 400 | square | wheel-deck rails, 257 mm cantilever past the upright |
| 2 | Profile 8 40×80 natural | 500 | square | pedal deck rails, 300 mm apart, on both pedal cross members |
| 2 | Profile 8 40×80 natural | 600 | square | seat cross rails, over the full width, on the side rails |
| 2 | Profile 8 40×40 natural | 520 | square | pedal cross members between the side rails |
| 1 | Profile 8 40×40 natural | 520 | square | wheel-deck cross tie, behind the upright tops |
| 2 | Profile 8 40×40 natural | 300 | 45° foot, mitred to the upright | knee struts, side rail top at x = 700 into the upright at z ≈ 335 |

Total profile ≈ 8.4 m: 6.65 m of 40×80 and 1.64 m of 40×40.

## Connections

| Qty | Connection | Where | Note |
|---:|---|---|---|
| 4 | Angle bracket set 8 40×40 | pedal cross members to side rails | standard 90° |
| 2 | Angle bracket set 8 40×40 | deck cross tie to deck rails | standard 90° |
| 2 | 60° joint for 40×80 to 40×80 | upright foot to side rail top | item: mitre + angle joint / knuckle joint 8 for the configurator to resolve; must take moment, not just shear |
| 2 | Joint for 40×80 to 40×80 at 60° | upright top to deck-rail underside | same family as the foot |
| 4 | 45° joint for 40×40 | knee strut to side rail, knee strut to upright | mitred ends, 45° angle bracket or universal fastening set |
| 8 | Fastening set 8 / T-slot nuts M8 with screws | pedal deck rails on both cross members (4 crossings, 2 each) | the heavy-brake path: bolt every crossing |
| 4 | Fastening set 8 / T-slot nuts M8 | seat cross rails on side rails | |
| 8 | Caps 8 40×80 | open ends of side rails, deck rails, pedal deck rails | cosmetic |

## Hardware the configurator does not sell

| Qty | Part | Note |
|---:|---|---|
| 1 | Wheelbase plate, 10 mm aluminium, 240×180 | drill to the ClubSport DD bottom pattern from the Fanatec quick guide; 4 slots for M8 T-nuts into the deck rails |
| 1 | Pedal mounting | CSL Elite V2 base to the two deck rails with T-nuts; add the Fanatec pedal plate if you want the incline |
| 2 | Leveling casters, McMaster 4304N203 (candidate) | rear corners, under the side rails, on T-nut mounting plates |
| 2 | Leveling pads M8 | front, under the side rails near x = 1130 |
| 2 | Plywood boards 18 mm, 450×450 seat and 450×600 back | two hinges, notched stay for 3 back positions |
| 2 | Ratchet straps 25 mm, orange | cushion retention and the stripe |

## What this frame still lacks

- The stow mechanism: hinge at the upright foot, lock pin at the knee strut
  foot, telescoping or sliding seat module, folding backrest. Not drawn.
- Diagonal braces are the uprights and knee struts only; no gussets.
- Heights assume a seat board at 170 to 250 mm and the wheelbase plate at
  735 mm above the floor. Check against your desk height and riser before
  cutting.
