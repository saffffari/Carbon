"""Sim rig v3: two 40x40 cube frames that speak the same language. A desk
chair built for Alex's back that also races, and a 1 m rig cart with
vertical uprights, plywood webs and a plywood wheelbase plate. They join
end to end with pinned 250 splice rails. Every extrusion is a stock 1000,
500 or 250 of 40x40, square ends. Four sheets in the 2Photon paper register.

    cd /home/alex/2photon-design && .venv/bin/python \
        /home/alex/elements/carbon/docs/sim-rig/build_drawings.py

Coordinates: X forward toward the wheel, Y left, Z up, millimetres. z = 0 is
the caster top (bottom of both lower frames); the floor is z = -103 (VEVOR
GD-80S leveling casters). x = 0 is the joint: the cart runs 0..1000, the
chair -500..0.
"""
import sys
sys.path.insert(0, "/home/alex/2photon-design")
import numpy as np
import figstyle as fs
import draw2d as d

OUT = "/home/alex/elements/carbon/docs/sim-rig"
C = fs.use("2photon", "journal")

FLOOR = -103
CASTER_R = 31.5
P = 40                          # the profile
Y = 270                         # side rail centres: 500 clear, 580 outside
LEG = 250                       # all legs and uprights
LOW = (0, P)                    # lower frame z range
UP = (P + LEG, 2 * P + LEG)     # upper frame z range: 290..330
PLY = 18
# cart
CART = (0, 1000)
PED_X = (200, 700)              # low cross members carrying the pedal rails (500 apart, 500 rails)
PED_Y = 150
UPRIGHT_X = 400                 # vertical uprights on the upper side rails
DECK_X = (150, 650)             # deck rails 500 on the uprights, cantilevered both ways
DECK_Z = UP[1] + LEG            # deck rails' underside: 580
PLATE = (240, 470)              # doubled plywood wheelbase plate
BASE = (250, 490, 95, 180)      # ClubSport DD body x0, x1, half width, height; shaft toward the chair
WHEEL_X, WHEEL_D = 180, 300
# chair
CHAIR = (-500, 0)
BACK_X = -480                   # back posts pivot on the upper side rails' rear ends
BACK_DESK, BACK_SIM = 10, 20    # degrees back from vertical
STAY_X = -300                   # stay foot on the upper side rail
ARM_X = -250                    # armrest posts
LUMBAR = 200                    # lumbar rail above the seat board
SEAT_CHIP, SEAT_SOFT = 40, 20
SPLICE = (-125, 125)            # 250 splice rails on the outer faces of the upper side rails
# suspension: the chair's upper frame is a rocker, hinged at the front legs,
# carried at the rear by a mountain-bike coil shock; pins lock it for racing
SHOCK_LOW = (-430, 100)         # lower eye on a 500 cross member between the rear legs (z 60..100)
SHOCK_UP = (-400, UP[0])        # upper eye under the rocker's rear rail
SHOCK_EYE = 190                 # eye to eye, a common MTB coil length (190 x 50)
SAG = 0                         # drawn at ride height; the shock gives about 40 mm at the rear in use


def member(ax, p0, p1, width, **kw):
    p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
    u = p1 - p0; u /= np.linalg.norm(u); n = np.array([-u[1], u[0]])
    pts = [p0 + n * width / 2, p0 - n * width / 2, p1 - n * width / 2, p1 + n * width / 2]
    d.poly(ax, pts, **kw)
    return pts


def ghost(ax, pts):
    d.poly(ax, pts, weight="hairline", style="dotted", fill=None)


def pivot(ax, p, r=7):
    d.circle(ax, p, r, weight="medium", fill="paper")
    d.circle(ax, p, 2, weight="hairline", fill="ink")


def caster(ax, cx):
    d.rect(ax, (cx - 28, FLOOR + 55), 56, -FLOOR - 55, weight="medium", fill="paper")
    d.circle(ax, (cx + 4, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (cx - 40, FLOOR), 20, 10, weight="medium", fill="ink")


def frame_side(ax, x0, x1, legs_x):
    """Side view of a cube frame: lower rail, legs, upper rail; the cross
    members show as squares behind the rails (same z) and are not drawn."""
    d.rect(ax, (x0, LOW[0]), x1 - x0, P, weight="heavy", fill="paper")
    d.rect(ax, (x0, UP[0]), x1 - x0, P, weight="heavy", fill="paper")
    for lx in legs_x:
        d.rect(ax, (lx - P / 2, P), P, LEG, weight="heavy", fill="paper")


def cart_side(ax):
    frame_side(ax, CART[0], CART[1], (CART[0] + P / 2, CART[1] - P / 2))
    for cx in (CART[0] + 70, CART[1] - 70):
        caster(ax, cx)
    for x in PED_X:
        d.rect(ax, (x - P / 2, LOW[0]), P, P, weight="heavy", fill="paper")           # low cross members, end on
    d.rect(ax, (PED_X[0], P), PED_X[1] - PED_X[0], P, weight="heavy", fill="paper")  # pedal rails on them
    d.rect(ax, (CART[0] + P, P), CART[1] - CART[0] - 2 * P, PLY, weight="medium", fill="shade")  # plywood base
    pz = 2 * P
    ghost(ax, [(230, pz), (560, pz), (560, pz + 28), (230, pz + 28)])
    for px in (290, 390, 490):
        ghost(ax, [(px, pz + 28), (px - 40, pz + 268), (px - 10, pz + 278), (px + 30, pz + 28)])
    d.rect(ax, (UPRIGHT_X - P / 2, UP[1]), P, LEG, weight="heavy", fill="paper")      # vertical upright
    # plywood gusset wings both ways, the knee brace in birch
    for sgn in (1, -1):
        d.poly(ax, [(UPRIGHT_X + sgn * P / 2, UP[1]), (UPRIGHT_X + sgn * (P / 2 + 220), UP[1]),
                    (UPRIGHT_X + sgn * P / 2, UP[1] + 220)], weight="medium", fill="shade")
    d.rect(ax, (DECK_X[0], DECK_Z), DECK_X[1] - DECK_X[0], P, weight="heavy", fill="paper")
    d.rect(ax, (PLATE[0], DECK_Z + P), PLATE[1] - PLATE[0], 2 * PLY, weight="medium", fill="red")
    bz = DECK_Z + P + 2 * PLY
    ghost(ax, [(BASE[0], bz), (BASE[1], bz), (BASE[1], bz + BASE[3]), (BASE[0], bz + BASE[3])])
    hub = bz + BASE[3] / 2
    ghost(ax, [(WHEEL_X + 25, hub - 30), (BASE[0], hub - 30), (BASE[0], hub + 30), (WHEEL_X + 25, hub + 30)])
    ghost(ax, [(WHEEL_X, hub - WHEEL_D / 2), (WHEEL_X + 25, hub - WHEEL_D / 2),
               (WHEEL_X + 25, hub + WHEEL_D / 2), (WHEEL_X, hub + WHEEL_D / 2)])
    return hub


def shock(ax, p0, p1):
    """Coil-over: body from the upper eye, coil over the body, eyes at both ends."""
    p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
    u = (p1 - p0) / np.linalg.norm(p1 - p0); n = np.array([-u[1], u[0]])
    L = np.linalg.norm(p1 - p0)
    member(ax, p0 + u * 15, p0 + u * (L - 15), 14, weight="medium", fill="ink")           # shaft and body
    member(ax, p1 - u * 110, p1 - u * 15, 36, weight="medium", fill="paper")              # damper body
    pts = []
    for i in range(0, 25):
        t = 20 + (L - 60) * i / 24
        pts.append(p0 + u * t + n * (30 if i % 2 else -30))
    d.polyline(ax, pts, weight="heavy", color=C["red"])                                   # the coil
    for p in (p0, p1):
        d.circle(ax, p, 9, weight="medium", fill="paper"); d.circle(ax, p, 3, weight="hairline", fill="ink")


def chair_side(ax, back_deg, arms=True, joined=False):
    # fixed base: lower frame and four legs; the upper frame is the rocker
    d.rect(ax, (CHAIR[0], LOW[0]), CHAIR[1] - CHAIR[0], P, weight="heavy", fill="paper")
    for lx in (CHAIR[0] + P / 2, CHAIR[1] - P / 2):
        d.rect(ax, (lx - P / 2, P), P, LEG, weight="heavy", fill="paper")
    d.rect(ax, (SHOCK_LOW[0] - P / 2, 60), P, P, weight="heavy", fill="paper")             # shock cross member, end on
    d.rect(ax, (CHAIR[0] + P / 2 - P / 2, UP[0] - 8), P, 8, weight="medium", fill="ink")    # bump stop on the rear leg
    # rocker: hinged on the front legs, sagged at the rear
    piv = np.array([CHAIR[1] - P / 2, UP[0] + 0.0])
    sag_a = np.arctan2(SAG, CHAIR[1] - CHAIR[0] - P)
    ru = np.array([-np.cos(sag_a), -np.sin(sag_a)])                                       # toward the rear, dropping
    rn = np.array([-ru[1], ru[0]])
    rock0 = piv + ru * 0; rock1 = piv + ru * (CHAIR[1] - CHAIR[0] - P / 2)
    member(ax, rock0 + rn * P / 2 + ru * (-P / 2), rock1 + rn * P / 2, P, weight="heavy", fill="paper")
    pivot(ax, piv)
    shock(ax, SHOCK_LOW, (SHOCK_UP[0], UP[0] - SAG * (CHAIR[1] - SHOCK_UP[0]) / (CHAIR[1] - CHAIR[0])))
    # lock plates: 250 on the outer face of each rear leg, pin into the rocker rail
    d.rect(ax, (CHAIR[0] - 10, 100), P - 10, 250, weight="medium", fill="shade")
    d.circle(ax, (CHAIR[0] + 5, UP[0] + P / 2 - SAG), 6, weight="medium", fill="paper" if not joined else "red")
    for cx in (CHAIR[0] + 70, CHAIR[1] - 70):
        caster(ax, cx)
    # seat: plywood on the upper frame, waterfall front edge, foam, straps
    sb0, sb1 = CHAIR[0] + 10, CHAIR[1] + 30
    d.rect(ax, (sb0, UP[1]), sb1 - sb0, PLY, weight="medium", fill="shade")
    d.rect(ax, (sb0 + 10, UP[1] + PLY), sb1 - sb0 - 30, SEAT_CHIP, weight="medium", fill="grey")
    d.rect(ax, (sb0 + 10, UP[1] + PLY + SEAT_CHIP), sb1 - sb0 - 30, SEAT_SOFT, weight="medium", fill="paper")
    top = UP[1] + PLY + SEAT_CHIP + SEAT_SOFT
    d.line(ax, (sb0, top), (sb1, top), weight="medium", color=C["red"])
    d.line(ax, (sb0, UP[0]), (sb1 - 30, UP[0]), weight="medium", color=C["red"])
    d.poly(ax, [(sb1 - 8, top), (sb1, top), (sb1, UP[0]), (sb1 - 8, UP[0])], weight="medium", fill="red")
    d.poly(ax, [(sb0, top), (sb0 + 8, top), (sb0 + 8, UP[0]), (sb0, UP[0])], weight="medium", fill="red")
    # back posts on pivots at the rear of the upper side rails
    a = np.radians(back_deg)
    pu = np.array([-np.sin(a), np.cos(a)]); fx = np.array([np.cos(a), np.sin(a)])
    h = np.array([BACK_X, UP[1] + 0.0])
    member(ax, h, h + pu * 500, P, weight="heavy", fill="paper")
    pivot(ax, h)
    # back board on the posts' front face from 60 up, lumbar rail (slides in the slots) with its block
    bb0 = h + pu * 60 + fx * P / 2; bb1 = h + pu * 490 + fx * P / 2
    member(ax, bb0 + fx * PLY / 2, bb1 + fx * PLY / 2, PLY, weight="medium", fill="shade")
    member(ax, bb0 + fx * (PLY + 15) + pu * 10, bb1 + fx * (PLY + 15) - pu * 10, 30, weight="medium", fill="paper")
    lz = h + pu * (LUMBAR + 20) - fx * 0
    member(ax, lz - fx * P / 2 - pu * P / 2 + pu * P / 2, lz + fx * P / 2 - pu * P / 2 + pu * P / 2, P,
           weight="heavy", fill="paper") if False else None
    lum = h + pu * LUMBAR
    d.poly(ax, [lum - fx * P / 2 - pu * P / 2, lum + fx * P / 2 - pu * P / 2, lum + fx * P / 2 + pu * P / 2, lum - fx * P / 2 + pu * P / 2],
           weight="heavy", fill="paper")                                                  # lumbar rail, end on
    member(ax, lum + fx * (P / 2 + PLY + 15 + 25) - pu * 60, lum + fx * (P / 2 + PLY + 15 + 25) + pu * 60, 50,
           weight="medium", fill="grey")                                                  # lumbar block
    d.line(ax, h + pu * 60 + fx * (P / 2 + PLY + 15 + 4), h + pu * 490 + fx * (P / 2 + PLY + 15 + 4), weight="medium", color=C["red"])
    d.line(ax, h + pu * 60 - fx * P / 2, h + pu * 490 - fx * P / 2, weight="medium", color=C["red"])
    # stay 250 from the upper rail to the post, pinned: desk or sim angle
    s0 = np.array([STAY_X, UP[1] + 0.0])
    t = np.roots([1.0, 2 * np.dot(h - s0, pu), np.dot(h - s0, h - s0) - 250.0 ** 2]).max()
    s1 = h + pu * t
    member(ax, s0, s1, P, weight="heavy", fill="paper")
    pivot(ax, s0); pivot(ax, s1)
    if arms:
        d.rect(ax, (ARM_X - P / 2, UP[1]), P, LEG, weight="heavy", fill="paper")
        d.rect(ax, (ARM_X - 60, UP[1] + LEG), 500 if False else 360, P, weight="heavy", fill="paper")
        d.rect(ax, (ARM_X - 60, UP[1] + LEG + P), 360, PLY, weight="medium", fill="shade")
    if joined:
        for sx in SPLICE:
            pass
        d.rect(ax, (SPLICE[0], UP[0]), SPLICE[1] - SPLICE[0], P, weight="medium", fill="shade")   # splice, outer face
        for px in (-90, -40, 40, 90):
            d.circle(ax, (px, UP[0] + P / 2), 6, weight="medium", fill="red" if px < 0 else "paper")
    return top


# ------------------------------------------------------------ sheet 1: side, joined (sim mode)
fig, ax = fs.figure("double", ratio=0.56); fs.blank(ax)
d.line(ax, (-700, FLOOR), (1200, FLOOR), weight="hairline", style="dashed")
hub = cart_side(ax)
top = chair_side(ax, BACK_SIM, arms=True, joined=True)
seat_top = UP[1] + PLY
d.dim(ax, (CART[0], LOW[0]), (CART[1], LOW[0]), "cart 1000", offset=-170, tick=14)
d.dim(ax, (CHAIR[0], LOW[0]), (CHAIR[1], LOW[0]), "chair 500", offset=-170, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z + P), (DECK_X[1], DECK_Z + P), "deck 500", offset=300, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z), (UPRIGHT_X - P / 2, DECK_Z), "%d floating" % (UPRIGHT_X - P / 2 - DECK_X[0]), offset=-60, tick=14)
d.dim(ax, (CHAIR[0] - 80, FLOOR), (CHAIR[0] - 80, hub), "%.0f wheel axis" % (hub - FLOOR), offset=230, tick=14)
d.dim(ax, (CHAIR[0] - 80, FLOOR), (CHAIR[0] - 80, seat_top), "%.0f seat board" % (seat_top - FLOOR), offset=110, tick=14)
d.dim(ax, (PED_X[1] + 60, FLOOR), (PED_X[1] + 60, 2 * P), "%d pedal rails" % (2 * P - FLOOR), offset=-60, tick=14)
d.label(ax, 1060, 560, "vertical 250 uprights on the upper rail,\nbirch gusset wings both ways:\nno diagonals, no mitres", ha="left", va="bottom")
d.label(ax, 1060, 400, "wheelbase plate: two 18 birch glued,\nbolted to the 500 deck rails", ha="left", va="bottom")
d.label(ax, 1060, 170, "birch base panel on the lower frame:\nthe diaphragm that stops racking", ha="left", va="bottom")
d.leader(ax, (-40, UP[0] + P / 2 - 6), (-60, -310), "250 splice rails bolted to the cart, pinned into the chair:\ntwo pins each side, the joint carries the brake push", ha="right")
d.label(ax, -580, 980, "same frame, same casters: a cube on 250 legs,\nboth objects; the chair's rocker is pinned here", ha="right", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "Side, joined for racing",
           "Two 40×40 cube frames on 250 legs and leveling casters meet end to end and pin together through 250 splice rails. "
           "Pedals are raised to the chair; the wheel deck sits on short vertical uprights braced by birch wings.")
fs.save(fig, "sheet1_side", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 2: plan, joined
fig, ax = fs.figure("double", ratio=0.48); fs.blank(ax)
yo, yi = Y + P / 2, Y - P / 2
for s in (1, -1):
    y0 = yi if s > 0 else -yo
    d.rect(ax, (CART[0], y0), CART[1] - CART[0], P, weight="heavy", fill="paper")
    d.rect(ax, (CHAIR[0], y0), CHAIR[1] - CHAIR[0], P, weight="heavy", fill="paper")
    d.rect(ax, (SPLICE[0], s * (yo + 20) - P / 2), SPLICE[1] - SPLICE[0], P, weight="medium", fill="shade")  # splices outside
    d.rect(ax, (DECK_X[0], y0), DECK_X[1] - DECK_X[0], P, weight="heavy", fill="paper")
    d.rect(ax, (UPRIGHT_X - P / 2, y0), P, P, weight="medium", fill="shade")
    d.rect(ax, (PED_X[0], s * PED_Y - P / 2), PED_X[1] - PED_X[0], P, weight="heavy", fill="paper")
    for cx in (CART[0] + 70, CART[1] - 70, CHAIR[0] + 70, CHAIR[1] - 70):
        d.circle(ax, (cx, s * Y), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (ARM_X - 60, y0), 360, P, weight="medium", fill="shade")                 # armrests
for x in (CART[0] + P / 2, PED_X[0], PED_X[1], CART[1] - P / 2, CHAIR[0] + P / 2, CHAIR[1] - P / 2):
    d.rect(ax, (x - P / 2, -yi), P, 2 * yi, weight="heavy", fill="paper")
d.rect(ax, (CART[0] + P, -yi), CART[1] - CART[0] - 2 * P, 2 * yi, weight="hairline", fill=None)   # base panel outline
d.rect(ax, (230, -150), 330, 300, weight="medium", fill="red")
d.rect(ax, (PLATE[0], -150), PLATE[1] - PLATE[0], 300, weight="medium", fill=None)
ghost(ax, [(BASE[0], -BASE[2]), (BASE[1], -BASE[2]), (BASE[1], BASE[2]), (BASE[0], BASE[2])])
ghost(ax, [(CHAIR[0] + 10, -225), (CHAIR[1] + 30, -225), (CHAIR[1] + 30, 225), (CHAIR[0] + 10, 225)])
d.dim(ax, (CART[1] + 60, -yo), (CART[1] + 60, yo), "580", offset=0, tick=14)
d.dim(ax, (PED_X[0], -yi), (PED_X[0], yi), "500 clear", offset=-30, tick=14)
d.dim(ax, (CHAIR[0], yo), (CHAIR[1], yo), "500", offset=170, tick=14)
d.dim(ax, (CART[0], yo), (CART[1], yo), "1000", offset=170, tick=14)
d.dim(ax, (PED_X[1], -PED_Y), (PED_X[1], PED_Y), "300", offset=60, tick=14)
d.label(ax, 500, -400, "every cross piece a 500; splices and armrests ride outside the rails", ha="center", va="top")
d.fit(ax, pad=40)
fs.caption(ax, "Plan, joined",
           "Two frames 580 wide meet at x = 0. Splice rails sit on the outer faces of the upper rails; the base panel fills "
           "the cart's lower frame around the pedal rails.")
fs.save(fig, "sheet2_plan", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 3: cart front
fig, ax = fs.figure("single", ratio=1.25); fs.blank(ax)
d.line(ax, (-420, FLOOR), (420, FLOOR), weight="hairline", style="dashed")
for s in (1, -1):
    y0 = yi if s > 0 else -yo
    d.rect(ax, (y0, LOW[0]), P, P, weight="heavy", fill="paper")
    d.rect(ax, (y0, P), P, LEG, weight="heavy", fill="paper")
    d.rect(ax, (y0, UP[0]), P, P, weight="heavy", fill="paper")
    d.rect(ax, (y0, UP[1]), P, LEG, weight="heavy", fill="paper")
    d.rect(ax, (y0, DECK_Z), P, P, weight="heavy", fill="paper")
    d.circle(ax, (s * Y, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (s * PED_Y - P / 2, P), P, P, weight="heavy", fill="paper")
d.rect(ax, (-yi, LOW[0]), 2 * yi, P, weight="heavy", fill="paper")
d.rect(ax, (-yi, UP[0]), 2 * yi, P, weight="heavy", fill="paper")
d.rect(ax, (-yi, P), 2 * yi, PLY, weight="medium", fill="shade")
d.rect(ax, (-150, DECK_Z + P), 300, 2 * PLY, weight="medium", fill="red")
bz = DECK_Z + P + 2 * PLY
ghost(ax, [(-BASE[2], bz), (BASE[2], bz), (BASE[2], bz + BASE[3]), (-BASE[2], bz + BASE[3])])
d.circle(ax, (0, bz + BASE[3] / 2), WHEEL_D / 2, weight="hairline", style="dotted")
d.dim(ax, (-yo, FLOOR), (yo, FLOOR), "580", offset=-90, tick=14)
d.dim(ax, (yo, FLOOR), (yo, bz), "%.0f to the base" % (bz - FLOOR), offset=110, tick=14)
d.dim(ax, (-PED_Y, 2 * P), (PED_Y, 2 * P), "300", offset=40, tick=14)
d.label(ax, -yo - 30, UP[1] + LEG / 2, "upper frame carries the\nuprights and the deck", ha="right", va="center")
d.fit(ax, pad=40)
fs.caption(ax, "Cart, front",
           "Lower frame with the birch base, four 250 legs, upper frame, two 250 uprights, deck rails and the doubled birch plate.")
fs.save(fig, "sheet3_front", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 4: the desk chair
fig, ax = fs.figure("double", ratio=0.6); fs.blank(ax)
d.line(ax, (-750, FLOOR), (250, FLOOR), weight="hairline", style="dashed")
top = chair_side(ax, BACK_DESK, arms=True, joined=False)
d.dim(ax, (CHAIR[0], LOW[0]), (CHAIR[1], LOW[0]), "500", offset=-170, tick=14)
d.dim(ax, (CHAIR[1] + 100, FLOOR), (CHAIR[1] + 100, UP[1] + PLY), "%.0f seat board" % (UP[1] + PLY - FLOOR), offset=-60, tick=14)
d.dim(ax, (CHAIR[1] + 100, UP[1] + PLY), (CHAIR[1] + 100, UP[1] + LEG + P + PLY), "%d to the arm" % (LEG + P), offset=-120, tick=14)
a = np.radians(BACK_DESK); pu = np.array([-np.sin(a), np.cos(a)])
h = np.array([BACK_X, UP[1] + 0.0])
d.dim(ax, h, h + pu * 500, "back 500 at %d° (pin: %d° for racing)" % (BACK_DESK, BACK_SIM), offset=150, tick=14)
d.label(ax, 330, 760, "lumbar: a 500 rail in the posts' slots with a rebond block\nstrapped to it, %d above the seat; two T-nuts set its height" % LUMBAR, ha="left", va="bottom")
d.label(ax, 330, 620, "seat: 18 birch on the rocker, 40 rebond under 20 soft,\ntwo straps; waterfall front edge past the rail", ha="left", va="bottom")
d.label(ax, 330, 480, "armrests: 250 posts, 500 rails, a birch pad;\ntwo T-nuts out for racing if they foul the wheel", ha="left", va="bottom")
d.label(ax, 330, 290, "the rocker hinges on the front legs; a 190 x 50 coil shock\nbetween a low cross member and the rocker's rear carries\nyou with about 40 mm of travel; rubber stops on the rear\nleg tops bottom it out", ha="left", va="bottom")
d.label(ax, 330, 90, "lock plates: 250 on the rear legs' outer faces, one pin\neach side into the rocker rail; pinned for racing or when\nyou want a plain chair. Leveling casters roll, then sit", ha="left", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "The desk chair, sprung",
           "A 40 x 40 cube on 250 legs whose upper frame is a rocker: hinged on the front legs, carried at the rear by a "
           "mountain-bike coil shock, pinned rigid through 250 lock plates for racing. Birch seat, 500 back posts on a pinned "
           "250 stay, a sliding lumbar rail, armrests. The same object pins onto the cart.")
fs.save(fig, "sheet4_chair", outdir=OUT, suffix_mode=False)

print("seat board %.0f above floor, wheel axis %.0f, pedal rails %d, deck underside %d, cart top %d above floor"
      % (UP[1] + PLY - FLOOR, hub - FLOOR, 2 * P - FLOOR, DECK_Z - FLOOR, DECK_Z + P + 2 * PLY - FLOOR))
