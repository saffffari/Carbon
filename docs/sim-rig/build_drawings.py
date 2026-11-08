"""Sim rig v4: two 40x40 objects that speak the same language. A desk chair
built for Alex's back that also races (a cantilever: lever arms on an A-frame
pin, a coil shock down to the base, after the extrusion spring chair), and a
1 m rig cart with vertical uprights, plywood webs and a plywood wheelbase
plate. They join end to end with pinned 250 splice rails. Every extrusion is a stock 1000,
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
# chair: a cantilever on an A-frame, after the extrusion spring chair
CHAIR = (-500, 0)               # base rails 500 on the casters
ARM = (-470, 30)                # lever arms 500 at the cart's upper rail height, overhanging the joint for the splice
APEX = (-150, UP[0] - 30)       # apex pin: 30 under the arms' underside, carried by the arms' lever plates
LEG_RUN = float(np.sqrt(LEG ** 2 - (APEX[1] - P) ** 2))   # 250 legs, pivot to pivot
FOOT_F, FOOT_R = APEX[0] + LEG_RUN, APEX[0] - LEG_RUN      # leg pivots on the base rail top
BASE_X = (-460, -213)           # base cross members, end on; the front one carries the shock's lower eye
ARMX_X = -410                   # cross member under the arms' rear: the shock's upper eye hangs from it
SHOCK_LEN = 250                 # 250 x 75 coil shock, eye to eye
SHOCK_UP = (ARMX_X, UP[0] - P - 20)
SHOCK_LOW = (BASE_X[1], SHOCK_UP[1] - float(np.sqrt(SHOCK_LEN ** 2 - (SHOCK_UP[0] - BASE_X[1]) ** 2)))
HIP_X = -320                    # where the weight sits
BACK_X = -450                   # back posts pivot on the arms
BACK_DESK, BACK_SIM = 10, 20
STAY_X = -300                   # back stay foot on the arms
ARM_X = -250                    # armrest posts on the arms
LUMBAR = 200
SEAT_CHIP, SEAT_SOFT = 40, 20
SPLICE = (-125, 125)


def lever_numbers(mass_kg=80.0, lb_in=350.0):
    """Static sag of the seat for a rider mass and spring rate: moment arms about the pin."""
    u = np.subtract(SHOCK_LOW, SHOCK_UP); u = u / np.linalg.norm(u)
    r = np.subtract(APEX, SHOCK_UP)
    arm_shock = abs(r[0] * u[1] - r[1] * u[0])
    arm_hip = APEX[0] - HIP_X
    k = lb_in * 4.448 / 25.4                       # N/mm
    force = mass_kg * 9.81 * arm_hip / arm_shock
    comp = force / k
    return arm_shock, arm_hip, force, comp, comp * arm_hip / arm_shock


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
    # base frame on the casters, two 250 legs to the apex pin, the lever arms above it
    d.rect(ax, (CHAIR[0], LOW[0]), CHAIR[1] - CHAIR[0], P, weight="heavy", fill="paper")
    for cx in (CHAIR[0] + 40, CHAIR[1] - 40):
        caster(ax, cx)
    for x in BASE_X:
        d.rect(ax, (x - P / 2, LOW[0]), P, P, weight="heavy", fill="paper")                 # base cross members, end on
    apex = np.array(APEX, float)
    for foot in (FOOT_F, FOOT_R):
        member(ax, (foot, P), apex, P, weight="heavy", fill="paper")
        pivot(ax, (foot, P))
    d.rect(ax, (APEX[0] - P / 2, APEX[1] - P / 2), P, P, weight="heavy", fill="paper")     # apex tie, end on; the pin runs through its bore
    d.rect(ax, (ARMX_X - P / 2, UP[0] - P), P, P, weight="heavy", fill="paper")             # cross member under the arms' rear, end on
    d.rect(ax, (ARM[0], UP[0]), ARM[1] - ARM[0], P, weight="heavy", fill="paper")           # lever arm
    d.poly(ax, [(APEX[0] - 75, UP[1] - 6), (APEX[0] + 75, UP[1] - 6), (APEX[0] + 45, APEX[1] - 28), (APEX[0] - 45, APEX[1] - 28)],
           weight="medium", fill="shade")                                                   # lever plate on the arm's outer face
    pivot(ax, apex, r=9)
    d.rect(ax, (SHOCK_LOW[0] - 10, P), 20, SHOCK_LOW[1] - P, weight="medium", fill="shade")            # lower eye tab
    d.rect(ax, (SHOCK_UP[0] - 10, SHOCK_UP[1]), 20, UP[0] - P - SHOCK_UP[1], weight="medium", fill="shade")  # upper eye tab
    shock(ax, SHOCK_LOW, SHOCK_UP)
    # seat: plywood on the arms, waterfall front edge, foam, straps
    sb0, sb1 = ARM[0] + 10, ARM[1]
    d.rect(ax, (sb0, UP[1]), sb1 - sb0, PLY, weight="medium", fill="shade")
    d.rect(ax, (sb0 + 10, UP[1] + PLY), sb1 - sb0 - 30, SEAT_CHIP, weight="medium", fill="grey")
    d.rect(ax, (sb0 + 10, UP[1] + PLY + SEAT_CHIP), sb1 - sb0 - 30, SEAT_SOFT, weight="medium", fill="paper")
    top = UP[1] + PLY + SEAT_CHIP + SEAT_SOFT
    d.line(ax, (sb0, top), (sb1, top), weight="medium", color=C["red"])
    d.line(ax, (sb0, UP[0]), (sb1 - 30, UP[0]), weight="medium", color=C["red"])
    d.poly(ax, [(sb1 - 8, top), (sb1, top), (sb1, UP[0]), (sb1 - 8, UP[0])], weight="medium", fill="red")
    d.poly(ax, [(sb0, top), (sb0 + 8, top), (sb0 + 8, UP[0]), (sb0, UP[0])], weight="medium", fill="red")
    # back posts on pivots at the arms' rear, lumbar rail, board, foam, straps
    a = np.radians(back_deg)
    pu = np.array([-np.sin(a), np.cos(a)]); fx = np.array([np.cos(a), np.sin(a)])
    h = np.array([BACK_X, UP[1] + 0.0])
    member(ax, h, h + pu * 500, P, weight="heavy", fill="paper")
    pivot(ax, h)
    bb0 = h + pu * 60 + fx * P / 2; bb1 = h + pu * 490 + fx * P / 2
    member(ax, bb0 + fx * PLY / 2, bb1 + fx * PLY / 2, PLY, weight="medium", fill="shade")
    member(ax, bb0 + fx * (PLY + 15) + pu * 10, bb1 + fx * (PLY + 15) - pu * 10, 30, weight="medium", fill="paper")
    lum = h + pu * LUMBAR
    d.poly(ax, [lum - fx * P / 2 - pu * P / 2, lum + fx * P / 2 - pu * P / 2, lum + fx * P / 2 + pu * P / 2, lum - fx * P / 2 + pu * P / 2],
           weight="heavy", fill="paper")
    member(ax, lum + fx * (P / 2 + PLY + 15 + 25) - pu * 60, lum + fx * (P / 2 + PLY + 15 + 25) + pu * 60, 50,
           weight="medium", fill="grey")
    d.line(ax, h + pu * 60 + fx * (P / 2 + PLY + 15 + 4), h + pu * 490 + fx * (P / 2 + PLY + 15 + 4), weight="medium", color=C["red"])
    d.line(ax, h + pu * 60 - fx * P / 2, h + pu * 490 - fx * P / 2, weight="medium", color=C["red"])
    s0 = np.array([STAY_X, UP[1] + 0.0])
    t = np.roots([1.0, 2 * np.dot(h - s0, pu), np.dot(h - s0, h - s0) - 250.0 ** 2]).max()
    s1 = h + pu * t
    member(ax, s0, s1, P, weight="heavy", fill="paper")
    pivot(ax, s0); pivot(ax, s1)
    if arms:
        d.rect(ax, (ARM_X - P / 2, UP[1]), P, LEG, weight="heavy", fill="paper")
        d.rect(ax, (ARM[0], UP[1] + LEG), 500, P, weight="heavy", fill="paper")
        d.rect(ax, (ARM[0], UP[1] + LEG + P), 500, PLY, weight="medium", fill="shade")
    if joined:
        d.rect(ax, (SPLICE[0], UP[0]), SPLICE[1] - SPLICE[0], P, weight="medium", fill="shade")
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
d.dim(ax, (CHAIR[0], LOW[0]), (CHAIR[1], LOW[0]), "chair base 500", offset=-170, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z + P), (DECK_X[1], DECK_Z + P), "deck 500", offset=300, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z), (UPRIGHT_X - P / 2, DECK_Z), "%d floating" % (UPRIGHT_X - P / 2 - DECK_X[0]), offset=-60, tick=14)
d.dim(ax, (CHAIR[0] - 80, FLOOR), (CHAIR[0] - 80, hub), "%.0f wheel axis" % (hub - FLOOR), offset=230, tick=14)
d.dim(ax, (CHAIR[0] - 80, FLOOR), (CHAIR[0] - 80, seat_top), "%.0f seat board" % (seat_top - FLOOR), offset=110, tick=14)
d.dim(ax, (PED_X[1] + 60, FLOOR), (PED_X[1] + 60, 2 * P), "%d pedal rails" % (2 * P - FLOOR), offset=-60, tick=14)
d.label(ax, 1060, 560, "vertical 250 uprights on the upper rail,\nbirch gusset wings both ways:\nno diagonals, no mitres", ha="left", va="bottom")
d.label(ax, 1060, 400, "wheelbase plate: two 18 birch glued,\nbolted to the 500 deck rails", ha="left", va="bottom")
d.label(ax, 1060, 170, "birch base panel on the lower frame:\nthe diaphragm that stops racking", ha="left", va="bottom")
d.leader(ax, (-40, UP[0] + P / 2 - 6), (-60, -310), "250 splice rails bolted to the cart, pinned into the chair's arms:\ntwo pins each side carry the brake push and lock the spring", ha="right")
d.label(ax, -580, 980, "same language: 40 x 40 stock, leveling casters,\nbirch and straps; the chair's lever arm is pinned here", ha="right", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "Side, joined for racing",
           "The cart's upper rails and the chair's lever arms meet at one height and pin together through 250 splice rails, which also "
           "lock the chair's spring. "
           "Pedals are raised to the chair; the wheel deck sits on short vertical uprights braced by birch wings.")
fs.save(fig, "sheet1_side", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 2: plan, joined
fig, ax = fs.figure("double", ratio=0.48); fs.blank(ax)
yo, yi = Y + P / 2, Y - P / 2
for s in (1, -1):
    y0 = yi if s > 0 else -yo
    d.rect(ax, (CART[0], y0), CART[1] - CART[0], P, weight="heavy", fill="paper")
    d.rect(ax, (ARM[0], y0), ARM[1] - ARM[0], P, weight="heavy", fill="paper")                  # lever arm over the base rail
    d.rect(ax, (SPLICE[0], s * (yo + 20) - P / 2), SPLICE[1] - SPLICE[0], P, weight="medium", fill="shade")  # splices outside
    d.rect(ax, (DECK_X[0], y0), DECK_X[1] - DECK_X[0], P, weight="heavy", fill="paper")
    d.rect(ax, (UPRIGHT_X - P / 2, y0), P, P, weight="medium", fill="shade")
    d.rect(ax, (PED_X[0], s * PED_Y - P / 2), PED_X[1] - PED_X[0], P, weight="heavy", fill="paper")
    for cx in (CART[0] + 70, CART[1] - 70, CHAIR[0] + 40, CHAIR[1] - 40):
        d.circle(ax, (cx, s * Y), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (ARM[0], s * (yo + 20) - P / 2 + s * 40), 500, P, weight="medium", fill="shade")  # armrests, outside
for x in (CART[0] + P / 2, PED_X[0], PED_X[1], CART[1] - P / 2, BASE_X[0], BASE_X[1], APEX[0], ARMX_X):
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
           "Both objects are 580 wide and meet at x = 0. Splice rails sit on the outer faces; the chair's lever arms run over "
           "its base rails; the base panel fills the cart's lower frame around the pedal rails.")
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
arm_s, arm_h, f_shock, comp, sag = lever_numbers()
fig, ax = fs.figure("double", ratio=0.6); fs.blank(ax)
d.line(ax, (-750, FLOOR), (250, FLOOR), weight="hairline", style="dashed")
top = chair_side(ax, BACK_DESK, arms=True, joined=False)
d.dim(ax, (CHAIR[0], LOW[0]), (CHAIR[1], LOW[0]), "base 500", offset=-170, tick=14)
d.dim(ax, (ARM[0], UP[1]), (ARM[1], UP[1]), "arm 500", offset=-60, tick=14)
d.dim(ax, (CHAIR[1] + 100, FLOOR), (CHAIR[1] + 100, UP[1] + PLY), "%.0f seat board" % (UP[1] + PLY - FLOOR), offset=-60, tick=14)
d.dim(ax, (CHAIR[1] + 100, UP[1] + PLY), (CHAIR[1] + 100, UP[1] + LEG + P + PLY), "%d to the armrest" % (LEG + P), offset=-120, tick=14)
d.dim(ax, (HIP_X, FLOOR + 40), (APEX[0], FLOOR + 40), "%d hip to pin" % arm_h, offset=0, tick=14)
a_ = np.radians(BACK_DESK); pu = np.array([-np.sin(a_), np.cos(a_)])
h = np.array([BACK_X, UP[1] + 0.0])
d.dim(ax, h, h + pu * 500, "back 500 at %d\u00b0 (pin: %d\u00b0 for racing)" % (BACK_DESK, BACK_SIM), offset=150, tick=14)
d.leader(ax, (APEX[0], APEX[1] + 9), (330, 770), "the pin: 12 mm steel through both leg tops and the apex tie's\nbore; each arm hangs on a 6 mm lever plate with a bronze bush", ha="left")
d.label(ax, 330, 630, "lumbar: a 500 rail in the posts' slots with a rebond\nblock strapped to it, %d above the seat" % LUMBAR, ha="left", va="bottom")
d.label(ax, 330, 500, "seat: 18 birch on the arms, 40 rebond under 20 soft,\ntwo straps; waterfall front edge; armrests on 250 posts", ha="left", va="bottom")
d.label(ax, 330, 270, "250 x 75 coil shock from under the arms' rear cross member down\nto a tab on the front base cross member. Weight %d behind the pin,\nshock %.0f below it: the seat moves about 1:1 with the stroke;\n%.0f mm sag at 80 kg on a 350 lb/in spring, up to 70 of travel" % (arm_h, arm_s, sag), ha="left", va="bottom")
d.label(ax, 330, 60, "no lock to build: pinned to the cart the splice rails hold\nthe arms, so the chair is rigid for racing; at the desk it\nfloats. Leveling casters roll, then sit", ha="left", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "The desk chair, cantilever",
           "A 500 base frame on casters, two 250 legs a side to an apex pin, a 500 lever arm each side carrying seat, back and "
           "armrests, and a coil shock from the arms down to the base. The arms sit at the cart's rail height, so the same splice "
           "pins join and lock them.")
fs.save(fig, "sheet4_chair", outdir=OUT, suffix_mode=False)

print("legs %.0f pivot to pivot, feet at %.0f and %.0f; shock %.0f x %.0f from (%.0f, %.0f) to (%.0f, %.0f)"
      % (LEG, FOOT_F, FOOT_R, SHOCK_LEN, 75, *SHOCK_UP, *SHOCK_LOW))
print("lever: shock arm %.0f, hip arm %.0f, shock force %.0f N, compression %.1f mm, seat sag %.1f mm (80 kg, 350 lb/in)"
      % (arm_s, arm_h, f_shock, comp, sag))
print("seat board %.0f above floor, wheel axis %.0f, pedal rails %d, deck underside %d, cart top %d above floor"
      % (UP[1] + PLY - FLOOR, hub - FLOOR, 2 * P - FLOOR, DECK_Z - FLOOR, DECK_Z + P + 2 * PLY - FLOOR))
