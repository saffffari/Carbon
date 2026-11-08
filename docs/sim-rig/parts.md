# Sim rig, deployed frame: geometry and connections in item vocabulary

> Buying list with real sources is `components.md`; this file is the
> geometry reference and uses item's part names because the configurator
> was the first plan.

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
| 2 | Profile 8 40×80 natural | 1450 | square | side rails, 80 vertical, 520 clear between them |
| 2 | Profile 8 40×80 natural | 625 | 60° both ends | uprights, 80 in the fore-aft plane, foot at x = 1330 on the rail top, leaning back toward the seat |
| 2 | Profile 8 40×80 natural | 400 | square | wheel-deck rails, about 195 mm cantilever back toward the driver |
| 2 | Profile 8 40×80 natural | 500 | square | pedal deck rails, 300 mm apart, on both pedal cross members |
| 1 | Profile 8 40×80 natural | 600 | square | front seat rail, over the full width (the seat tilt comes from this rail being 40 taller than the rear one) |
| 1 | Profile 8 40×40 natural | 600 | square | rear seat rail, carries the back hinges |
| 2 | Profile 8 40×40 natural | 640 | square | back posts, raked 25°, hinged on the rear seat rail |
| 1 | Profile 8 40×40 natural | 380 | square | back top rail between the posts |
| 2 | Profile 8 40×40 natural | 300 | square, 3 pin holes | back stays, pinned to the side rail top for 3 back angles |
| 2 | Profile 8 40×40 natural | 520 | square | pedal cross members between the side rails |
| 1 | Profile 8 40×40 natural | 520 | square | wheel-deck cross tie, behind the upright tops |
| 2 | Profile 8 40×40 natural | 300 | 45° foot, mitred to the upright | knee struts, side rail top at x = 1440 back into the upright at z ≈ 340 |

Total profile ≈ 10.3 m: 6.55 m of 40×80 and 3.8 m of 40×40.

## Connections

| Qty | Connection | Where | Note |
|---:|---|---|---|
| 4 | Angle bracket set 8 40×40 | pedal cross members to side rails | standard 90° |
| 2 | Angle bracket set 8 40×40 | deck cross tie to deck rails | standard 90° |
| 2 | 60° joint for 40×80 to 40×80 | upright foot to side rail top | item: mitre + angle joint / knuckle joint 8 for the configurator to resolve; must take moment, not just shear |
| 2 | Joint for 40×80 to 40×80 at 60° | upright top to deck-rail underside | same family as the foot |
| 4 | 45° joint for 40×40 | knee strut to side rail, knee strut to upright | mitred ends, 45° angle bracket or universal fastening set |
| 8 | Fastening set 8 / T-slot nuts M8 with screws | pedal deck rails on both cross members (4 crossings, 2 each) | the heavy-brake path: bolt every crossing |
| 4 | Fastening set 8 / T-slot nuts M8 | seat rails on side rails | |
| 2 | Hinge 8 (or pivot pin through two T-nut blocks) | back posts to the rear seat rail | must carry the back loads; verify rating |
| 2 | Angle bracket set 8 40×40 | back top rail to posts | |
| 2 | Pivot joint for 40×40 + 1 quick-release pin each | stays to posts, stays to side rails | 3 holes in the rail face give 3 back angles |
| 8 | Caps 8 40×80 | open ends of side rails, deck rails, pedal deck rails | cosmetic |

## Hardware the configurator does not sell

| Qty | Part | Note |
|---:|---|---|
| 1 | Wheelbase plate, 10 mm aluminium, 240×180 | drill to the ClubSport DD bottom pattern from the Fanatec quick guide; 4 slots for M8 T-nuts into the deck rails |
| 1 | Pedal mounting | CSL Elite V2 base to the two deck rails with T-nuts; add the Fanatec pedal plate if you want the incline |
| 4 | Leveling casters, M12 stem type (options below) | one per corner under the side rails; roll the rig, then screw each foot down to lift its wheel |
| 4 | M12 threaded base for a 40-wide profile face: item Base Plate with M12 thread, or a 4040 "caster foot connector" block | takes the caster stem; T-nuts into the single bottom slot of the 40×80 |
| 2 | Plywood boards 18 mm birch, 450×450 seat and 450×580 back | no screws: the straps hold them to the rails |
| 2 | Rebond (chip) foam 50 mm, 450×450 and 40 mm 450×580 | the grey speckled block; firm, heavy, stays put |
| 2 | Soft PU foam 30 mm, 450×450 and 20 mm 450×580 | top layer |
| 4 | Ratchet straps 25 mm, orange, loop about 1.3 m seat / 1.6 m back | cushion retention and the stripe |

## Leveling casters: the item part and what else does the same job

The caster in Alex's photo is item's Jacking Castor D62, article 0.0.674.53:
62 mm polyamide wheel, 340 kg rating, knuckle foot with 12 mm compensation,
die-cast housing powder-coated RAL 9006 with the red knob, 1.2 kg, mounts
with an M12 (or M16 via the included adapter) into a base plate. item does
not publish the price without a shop login; a dealer lists the larger D80 ESD
variant at about 163 EUR each, so expect the D62 to be well above the clones.

| Option | Rating per caster | Wheel | Mount | Price seen | Note |
|---|---:|---:|---|---|---|
| item Jacking Castor D62, 0.0.674.53 | 340 kg | 62 mm | M12 / M16 stem into a base plate | not public | the red knob and RAL 9006 silver you like; same system as the profiles |
| Footmaster GD-60F | 250 kg | 50 mm | 73 mm plate, 58 mm hole pattern | 43 to 78 USD each | the original design the clones copy; ivory or black; GD-60S is the stem version |
| Footmaster GD-80F | 500 kg | 63 to 75 mm | plate | 61 to 140 USD each | heavier than the rig needs |
| VEVOR GD-80S set of 4 | 500 kg claimed | 63 mm | M12 stem, 35 mm bolt | 50 USD per set | the cheap route: 103 mm tall, 15 mm lift, aluminium body, nylon wheel |
| McMaster 4304N203 | unverified | | | not read | the earlier candidate; McMaster's page needs a browser, check it there |

Why stem type: the side rails stand with the 80 vertical, so the face on the
floor is 40 wide with one slot. A 73 mm plate with a 58 mm hole pattern cannot
bolt to that face; an M12 stem into a threaded base plate can. The rig plus
driver is about 150 kg, so 250 kg per caster is already plenty; buy on
finish and feel, not on rating.

## Ordering strategy

- Profiles, connectors, caps, T-nuts, base plates: item's configurator, cut
  to length, with end machining (core-bore tapping) wherever a standard
  fastening set is used. That is the cheap part of the order.
- Casters: one of the rows above. The item D62 matches the system visually;
  the VEVOR set is one fifth of the Footmaster price and uses the same stem.
- Straps: pick red rather than orange if the casters are item's, so the knobs
  and the straps are one accent. Orange reads as a second color next to them.
- Wheelbase plate: local waterjet or laser service from a DXF, 10 mm 5083 or
  6061, with the Fanatec bottom pattern.

## Option B additions: detachable chair (sheet 5)

| Qty | Part | Note |
|---:|---|---|
| 2 | Profile 8 40×40 natural, 520 | chair runners under the seat rails; three Ø10.5 holes at 50 mm in the dock zone |
| 4 | Profile 8 40×40 natural, 2 × 300 and 2 × 340 | chair legs (front taller: the seat tilt), glides underneath |
| 2 | Profile 8 40×40 natural, 400 | rear brace legs for the back stays |
| 2 | Guide blocks, UHMW or POM, 40 × 40 × 60 | on the rig rails' inner faces, so the runners slide without aluminium on aluminium |
| 2 | Pins Ø10 steel with ring or T-handle, 100 long | through the rig rail and runner; they carry the brake push |
| 4 | Angle bracket sets 8 40×40 | legs to seat rails |

The rig itself shrinks to 1000 mm side rails and loses the seat cross rails;
everything else in the tables above stays.

## What this frame still lacks

- The stow mechanism beyond the folding back: hinge at the upright foot,
  lock pin at the knee strut foot, how the two modules nest. Not drawn.
- Diagonal braces are the uprights and knee struts only; no gussets.
- Heights assume a seat board at 170 to 250 mm and the wheelbase plate at
  735 mm above the floor. Check against your desk height and riser before
  cutting.
