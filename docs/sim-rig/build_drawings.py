"""Sim rig v2: a 1 m cart on leveling casters plus a detachable chair, every
extrusion a stock 1000, 500 or 250 mm piece, all angled joints on pivot
joints so nothing is mitred. Four sheets in the 2Photon paper register.

    cd /home/alex/2photon-design && .venv/bin/python \
        /home/alex/elements/carbon/docs/sim-rig/build_drawings.py

Coordinates: X forward toward the wheel, Y left, Z up, millimetres. The cart
side rails' bottom face is z = 0 and x = 0 is the cart's rear end; the chair
stands behind it at negative x. Leveling casters (VEVOR GD-80S, 103 mm) put
the floor at z = -103.
"""
import sys
sys.path.insert(0, "/home/alex/2photon-design")
import numpy as np
import figstyle as fs
import draw2d as d

OUT = "/home/alex/elements/carbon/docs/sim-rig"
C = fs.use("2photon", "journal")

# ------------------------------------------------------------ stock pieces (mm)
# 40x80: 2 x 1000, 7 x 500.   40x40: 9 x 500, 8 x 250.   Nothing else.
FLOOR = -103                   # VEVOR GD-80S leveling caster, wheel down
CASTER_R = 31.5                # 63 mm wheel
RAIL_L = 1000                  # cart side rails 40x80, 80 vertical
RAIL_Y = 270                   # side rail centres: 500 clear, 580 outside
RAIL_H, RAIL_W = 80, 40
PED_X = (200, 600)             # pedal cross members 40x40 x 500, between the rails
PED_RAIL = (150, 650)          # pedal deck rails 40x80 x 500 along X, on the cross members
PED_Y = 150
UP_FOOT = 950                  # upright pivot on the rail top
RAKE = 55                      # degrees from horizontal, leaning back toward the chair
UP_LEN = 500                   # upright 40x80 x 500, square ends, pivot joints both ends
JOINT = 20                     # pivot joint stand-off at each end
DECK_X = (330, 830)            # wheel-deck rails 40x80 x 500 along X
TIE_X = 700                    # deck cross tie 40x40 x 500
COL_X = 760                    # column brace 40x40 x 250, vertical, rail top to upright
PLATE = (360, 590, 10)         # wheelbase plate x0, x1, thickness
BASE = (380, 620, 95, 180)     # ClubSport DD body x0, x1, half width, height; shaft toward the chair
WHEEL_X, WHEEL_D = 310, 300
# chair
LEG_X = (-400, 100)            # legs 40x40 x 250 at both runner ends; the front pair straddles the cart
LEG_Y = 320                    # legs outboard of the cart rails: 10 mm clearance each side
RUN = (-420, 80)               # runners 40x40 x 500 at y = +-270, on the legs
SEAT_REAR_X, SEAT_FRONT_X = -360, 0   # seat rails 40x40 x 500 and 40x80 x 500 between the runners
BACK_DEG, BACK_LEN = 25, 500   # back posts 40x40 x 500
BOARD_T, CHIP_T, SOFT_T = 18, 50, 30
BACK_CHIP_T, BACK_SOFT_T = 40, 20
PIN_X = (100, 150, 200)        # pin holes in the cart rail: seat-to-pedal in 50 mm steps

LEG_TOP = FLOOR + 250          # 147: runners sit here, 67 above the cart rail top
RUN_Z = LEG_TOP
SR_Z = RUN_Z + 40              # seat rails on the runners
rake = np.radians(RAKE)
up0 = np.array([UP_FOOT, RAIL_H + JOINT])
up1 = up0 + np.array([-np.cos(rake), np.sin(rake)]) * UP_LEN
DECK_Z = up1[1] + JOINT        # deck rails' underside
up_u = (up1 - up0) / np.linalg.norm(up1 - up0); up_n = np.array([-up_u[1], up_u[0]])
# column meets the upright axis
COL_TOP = RAIL_H + JOINT + 250 - JOINT
col_x = up0[0] - (COL_TOP - up0[1]) / np.tan(rake)
CANTILEVER = (up1[0] - RAIL_H / 2 / np.sin(rake)) - DECK_X[0]
pu = np.array([-np.sin(np.radians(BACK_DEG)), np.cos(np.radians(BACK_DEG))])
fx = np.array([np.cos(np.radians(BACK_DEG)), np.sin(np.radians(BACK_DEG))])
hh = np.array([SEAT_REAR_X, SR_Z + 40.0])
# stay 250 from the runner's rear end up to the post axis
_a = np.array([RUN[0] + 20, RUN_Z + 40.0])
_t = np.roots([1.0, 2 * np.dot(hh - _a, pu), np.dot(hh - _a, hh - _a) - 250.0 ** 2]).max()
STAY1 = hh + pu * _t


def isect(p, u, q, v):
    p, u, q, v = map(lambda a: np.asarray(a, float), (p, u, q, v))
    s, _ = np.linalg.solve(np.array([u, -v]).T, q - p)
    return p + s * u


def member(ax, p0, p1, width, **kw):
    """Square-ended bar of `width` from p0 to p1 in the drawing plane."""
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
    """Leveling caster: body under the rail, wheel, screw-down foot beside it."""
    d.rect(ax, (cx - 28, FLOOR + 2 * CASTER_R - 8), 56, -(FLOOR + 2 * CASTER_R - 8), weight="medium", fill="paper")
    d.circle(ax, (cx + 4, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (cx - 40, FLOOR), 20, 10, weight="medium", fill="ink")


def cart(ax, with_pedals=True):
    d.rect(ax, (0, 0), RAIL_L, RAIL_H, weight="heavy", fill="paper")
    for cx in (70, 930):
        caster(ax, cx)
    for px in PIN_X:
        d.circle(ax, (px, RAIL_H / 2), 5, weight="hairline", fill="paper")
    for x in PED_X:
        d.rect(ax, (x - 20, 0), 40, 40, weight="heavy", fill="paper")      # flush with the rail bottom
    d.rect(ax, (PED_RAIL[0], 40), PED_RAIL[1] - PED_RAIL[0], 80, weight="heavy", fill="paper")
    if with_pedals:
        pz = 120
        ghost(ax, [(230, pz), (560, pz), (560, pz + 28), (230, pz + 28)])
        for px in (290, 390, 490):
            ghost(ax, [(px, pz + 28), (px - 40, pz + 268), (px - 10, pz + 278), (px + 30, pz + 28)])
    member(ax, up0, up1, RAIL_H, weight="heavy", fill="paper")
    member(ax, (col_x, RAIL_H + JOINT), (col_x, COL_TOP), 40, weight="heavy", fill="paper")
    for p in (up0, up1, (col_x, RAIL_H + JOINT), (col_x, COL_TOP)):
        pivot(ax, p)
    d.rect(ax, (DECK_X[0], DECK_Z), DECK_X[1] - DECK_X[0], RAIL_H, weight="heavy", fill="paper")
    ghost(ax, [(TIE_X - 20, DECK_Z), (TIE_X + 20, DECK_Z), (TIE_X + 20, DECK_Z + 40), (TIE_X - 20, DECK_Z + 40)])
    d.rect(ax, (PLATE[0], DECK_Z + RAIL_H), PLATE[1] - PLATE[0], PLATE[2], weight="medium", fill="red")
    bz = DECK_Z + RAIL_H + PLATE[2]
    ghost(ax, [(BASE[0], bz), (BASE[1], bz), (BASE[1], bz + BASE[3]), (BASE[0], bz + BASE[3])])
    hub = bz + BASE[3] / 2
    ghost(ax, [(WHEEL_X + 25, hub - 30), (BASE[0], hub - 30), (BASE[0], hub + 30), (WHEEL_X + 25, hub + 30)])
    ghost(ax, [(WHEEL_X, hub - WHEEL_D / 2), (WHEEL_X + 25, hub - WHEEL_D / 2),
               (WHEEL_X + 25, hub + WHEEL_D / 2), (WHEEL_X, hub + WHEEL_D / 2)])
    return hub


def chair(ax, docked=True, legs_fill="shade"):
    for lx in LEG_X:
        d.rect(ax, (lx - 20, FLOOR), 40, 250, weight="medium", fill=legs_fill)
        d.circle(ax, (lx, FLOOR + 6), 6, weight="hairline", fill="paper")
    d.rect(ax, (RUN[0], RUN_Z), RUN[1] - RUN[0], 40, weight="heavy", fill="paper")
    d.rect(ax, (SEAT_REAR_X - 20, SR_Z), 40, 40, weight="heavy", fill="paper")
    d.rect(ax, (SEAT_FRONT_X - 20, SR_Z), 40, 80, weight="heavy", fill="paper")
    b0 = np.array([SEAT_REAR_X - 20, SR_Z + 40.0]); b1 = np.array([SEAT_FRONT_X + 70, SR_Z + 80.0])
    bu = (b1 - b0) / np.linalg.norm(b1 - b0); bn = np.array([-bu[1], bu[0]])
    def layer(p0, p1, below, t, fill):
        member(ax, p0 + bn * (below + t / 2), p1 + bn * (below + t / 2), t, weight="medium", fill=fill)
    layer(b0, b1, 0, BOARD_T, "shade")
    layer(b0 + bu * 10, b1 - bu * 10, BOARD_T, CHIP_T, "grey")
    layer(b0 + bu * 10, b1 - bu * 10, BOARD_T + CHIP_T, SOFT_T, "paper")
    top = BOARD_T + CHIP_T + SOFT_T
    d.line(ax, b0 + bn * top, b1 + bn * top, weight="medium", color=C["red"])          # strap over the cushion
    d.poly(ax, [b1 - bu * 8 + bn * top, b1 + bn * top, b1, b1 - bu * 8], weight="medium", fill="red")
    d.poly(ax, [b0 + bn * top, b0 + bu * 8 + bn * top, b0 + bu * 8, b0], weight="medium", fill="red")
    d.line(ax, (SEAT_REAR_X - 20, SR_Z), (SEAT_FRONT_X - 20, SR_Z), weight="medium", color=C["red"])  # under the rails
    member(ax, hh, hh + pu * BACK_LEN, 40, weight="heavy", fill="paper")
    bb0 = hh + pu * 60 + fx * 20; bb1 = hh + pu * (BACK_LEN - 10) + fx * 20
    member(ax, bb0 + fx * BOARD_T / 2, bb1 + fx * BOARD_T / 2, BOARD_T, weight="medium", fill="shade")
    member(ax, bb0 + fx * (BOARD_T + BACK_CHIP_T / 2) + pu * 10, bb1 + fx * (BOARD_T + BACK_CHIP_T / 2) - pu * 10, BACK_CHIP_T, weight="medium", fill="grey")
    member(ax, bb0 + fx * (BOARD_T + BACK_CHIP_T + BACK_SOFT_T / 2) + pu * 10, bb1 + fx * (BOARD_T + BACK_CHIP_T + BACK_SOFT_T / 2) - pu * 10, BACK_SOFT_T, weight="medium", fill="paper")
    btop = BOARD_T + BACK_CHIP_T + BACK_SOFT_T + 20
    d.line(ax, hh + pu * 60 + fx * btop, hh + pu * (BACK_LEN - 10) + fx * btop, weight="medium", color=C["red"])
    d.line(ax, hh + pu * 60 - fx * 20, hh + pu * (BACK_LEN - 10) - fx * 20, weight="medium", color=C["red"])
    member(ax, _a, STAY1, 40, weight="heavy", fill="paper")                              # stay 250 on pivots
    for p in (_a, STAY1):
        pivot(ax, p)
    if docked:
        d.circle(ax, (PIN_X[0], RAIL_H / 2), 6, weight="medium", fill="red")           # the pin through the leg
    return b1


# ------------------------------------------------------------ sheet 1: side, docked
fig, ax = fs.figure("double", ratio=0.58); fs.blank(ax)
d.line(ax, (-700, FLOOR), (1250, FLOOR), weight="hairline", style="dashed")
hub = cart(ax)
chair(ax, docked=True)
d.dim(ax, (0, 0), (RAIL_L, 0), "cart 1000", offset=-170, tick=14)
d.dim(ax, (RUN[0], RUN_Z), (RUN[1], RUN_Z), "runners 500", offset=-70, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z + RAIL_H), (DECK_X[1], DECK_Z + RAIL_H), "deck 500", offset=320, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z), (up1[0] - RAIL_H / 2 / np.sin(rake), DECK_Z), "%.0f floating" % CANTILEVER, offset=-60, tick=14)
d.dim(ax, up0, up1, "upright 500 at %d°" % RAKE, offset=-120, tick=14)
d.dim(ax, (RUN[0] - 80, FLOOR), (RUN[0] - 80, hub), "%.0f wheel axis" % (hub - FLOOR), offset=220, tick=14)
d.dim(ax, (RUN[0] - 80, FLOOR), (RUN[0] - 80, SR_Z + 80 + BOARD_T), "%.0f seat" % (SR_Z + 80 + BOARD_T - FLOOR), offset=100, tick=14)
d.dim(ax, (PED_RAIL[1] + 40, FLOOR), (PED_RAIL[1] + 40, 120), "%.0f pedal deck" % (120 - FLOOR), offset=-60, tick=14)
d.label(ax, 1060, 380, "column brace 250, vertical,\non pivot joints: the triangle\nunder the upright", ha="left", va="bottom")
d.label(ax, 1060, 190, "upright 500 at %d° on pivot joints,\nsquare ends; tune the rake on the bench" % RAKE, ha="left", va="bottom")
d.leader(ax, (PIN_X[0], RAIL_H / 2 - 6), (-60, -200), "pins through the chair's front legs into the cart rail,\nthree holes at 50 mm (drill six for guests): they take\nthe brake push and set the seat-to-pedal distance", ha="right")
d.label(ax, -620, 640, "chair on 250 legs; the cart\nrolls in between the front legs", ha="right", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "Side, docked",
           "A 1 m cart on four leveling casters carries pedals and the raked wheel deck; the chair stands on its own "
           "250 legs and the cart slides in between them until two pins lock it. Every extrusion is a stock 1000, 500 or 250.")
fs.save(fig, "sheet1_side", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 2: plan
fig, ax = fs.figure("double", ratio=0.5); fs.blank(ax)
yo, yi = RAIL_Y + RAIL_W / 2, RAIL_Y - RAIL_W / 2
for s in (1, -1):
    y0 = yi if s > 0 else -yo
    d.rect(ax, (0, y0), RAIL_L, RAIL_W, weight="heavy", fill="paper")
    d.rect(ax, (DECK_X[0], y0), DECK_X[1] - DECK_X[0], RAIL_W, weight="heavy", fill="paper")
    d.rect(ax, (up1[0] - 46, y0), up0[0] - up1[0] + 92, RAIL_W, weight="medium", fill="shade")
    d.rect(ax, (PED_RAIL[0], s * PED_Y - 20), PED_RAIL[1] - PED_RAIL[0], 40, weight="heavy", fill="paper")
    d.circle(ax, (70, s * RAIL_Y), CASTER_R, weight="medium", fill="paper")
    d.circle(ax, (930, s * RAIL_Y), CASTER_R, weight="medium", fill="paper")
    # chair: legs outboard, runners over the rails
    for lx in LEG_X:
        d.rect(ax, (lx - 20, s * LEG_Y - 20), 40, 40, weight="medium", fill="shade")
    d.rect(ax, (RUN[0], y0), RUN[1] - RUN[0], RAIL_W, weight="heavy", fill="paper")
for x in PED_X:
    d.rect(ax, (x - 20, -yi), 40, 2 * yi, weight="heavy", fill="paper")
d.rect(ax, (TIE_X - 20, -yi), 40, 2 * yi, weight="heavy", fill="paper")
d.rect(ax, (230, -150), 330, 300, weight="medium", fill="red")                          # pedal set
d.rect(ax, (PLATE[0], -120), PLATE[1] - PLATE[0], 240, weight="medium", fill=None)
ghost(ax, [(BASE[0], -BASE[2]), (BASE[1], -BASE[2]), (BASE[1], BASE[2]), (BASE[0], BASE[2])])
d.rect(ax, (SEAT_REAR_X - 20, -yi), 40, 2 * yi, weight="heavy", fill="paper")
d.rect(ax, (SEAT_FRONT_X - 20, -yi), 40, 2 * yi, weight="heavy", fill="paper")
ghost(ax, [(SEAT_REAR_X - 20, -225), (SEAT_FRONT_X + 70, -225), (SEAT_FRONT_X + 70, 225), (SEAT_REAR_X - 20, 225)])
d.dim(ax, (-200, -yo), (-200, yo), "580", offset=0, tick=14)
d.dim(ax, (PED_X[0], -yi), (PED_X[0], yi), "500 clear", offset=-30, tick=14)
d.dim(ax, (LEG_X[0], -LEG_Y - 20), (LEG_X[0], LEG_Y + 20), "680 over the legs", offset=-70, tick=14)
d.dim(ax, (0, yo), (RAIL_L, yo), "1000", offset=170, tick=14)
d.dim(ax, (RUN[0], -yo), (RUN[1], -yo), "500", offset=-110, tick=14)
d.dim(ax, (PED_RAIL[1], -PED_Y), (PED_RAIL[1], PED_Y), "300", offset=60, tick=14)
d.label(ax, 500, 380, "every cross piece is a 500: cross members, deck tie, seat rails", ha="center", va="bottom")
d.label(ax, LEG_X[1] + 40, -LEG_Y - 60, "front legs straddle the cart rails, 10 mm each side: they are the guide", ha="left", va="top")
d.fit(ax, pad=40)
fs.caption(ax, "Plan, docked",
           "Two 1000 side rails 500 apart; every piece across is a 500. The chair's runners sit over the rails and its "
           "legs outside them, so the cart slides in like a drawer until the pins drop.")
fs.save(fig, "sheet2_plan", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 3: front
fig, ax = fs.figure("single", ratio=1.3); fs.blank(ax)
d.line(ax, (-450, FLOOR), (450, FLOOR), weight="hairline", style="dashed")
for s in (1, -1):
    y0 = yi if s > 0 else -yo
    d.rect(ax, (y0, 0), RAIL_W, RAIL_H, weight="heavy", fill="paper")
    d.rect(ax, (y0, RAIL_H), RAIL_W, DECK_Z - RAIL_H, weight="heavy", fill="paper")
    d.rect(ax, (y0, DECK_Z), RAIL_W, RAIL_H, weight="heavy", fill="paper")
    d.circle(ax, (s * RAIL_Y, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (s * PED_Y - 20, 40), 40, 80, weight="heavy", fill="paper")
    ghost(ax, [(s * LEG_Y - 20, FLOOR), (s * LEG_Y + 20, FLOOR), (s * LEG_Y + 20, LEG_TOP), (s * LEG_Y - 20, LEG_TOP)])
d.rect(ax, (-yi, 0), 2 * yi, 40, weight="heavy", fill="paper")
d.rect(ax, (-yi, DECK_Z), 2 * yi, 40, weight="heavy", fill="paper")
ghost(ax, [(-yo, RUN_Z), (yo, RUN_Z), (yo, RUN_Z + 40), (-yo, RUN_Z + 40)])
ghost(ax, [(-225, SR_Z + 80), (225, SR_Z + 80), (225, hh[1] + BACK_LEN * np.cos(np.radians(BACK_DEG))), (-225, hh[1] + BACK_LEN * np.cos(np.radians(BACK_DEG)))])
d.rect(ax, (-120, DECK_Z + RAIL_H), 240, PLATE[2], weight="medium", fill="red")
bz = DECK_Z + RAIL_H + PLATE[2]
ghost(ax, [(-BASE[2], bz), (BASE[2], bz), (BASE[2], bz + BASE[3]), (-BASE[2], bz + BASE[3])])
d.circle(ax, (0, bz + BASE[3] / 2), WHEEL_D / 2, weight="hairline", style="dotted")
d.dim(ax, (-yo, FLOOR), (yo, FLOOR), "580", offset=-90, tick=14)
d.dim(ax, (yo, FLOOR), (yo, bz), "%.0f to the base" % (bz - FLOOR), offset=110, tick=14)
d.dim(ax, (-PED_Y, 120), (PED_Y, 120), "300", offset=40, tick=14)
d.dim(ax, (-LEG_Y - 20, LEG_TOP), (LEG_Y + 20, LEG_TOP), "680", offset=60, tick=14)
d.label(ax, -yo - 30, DECK_Z + 40, "deck cross tie 500\ncloses the box", ha="right", va="center")
d.label(ax, yo + 60, LEG_TOP + 20, "chair legs behind,\nstraddling the rails", ha="left", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "Front",
           "Uprights, deck rails, cross tie and plate form the box for the 12 Nm steering torque. The chair's legs "
           "(dotted, behind) stand 10 mm outside the cart rails.")
fs.save(fig, "sheet3_front", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 4: the chair alone
fig, ax = fs.figure("double", ratio=0.55); fs.blank(ax)
d.line(ax, (-750, FLOOR), (350, FLOOR), weight="hairline", style="dashed")
b1 = chair(ax, docked=False)
d.dim(ax, (RUN[0], RUN_Z), (RUN[1], RUN_Z), "runners 500", offset=-70, tick=14)
d.dim(ax, (LEG_X[0] - 80, FLOOR), (LEG_X[0] - 80, LEG_TOP), "legs 250", offset=100, tick=14)
d.dim(ax, (RUN[1] + 60, FLOOR), (RUN[1] + 60, SR_Z + 80 + BOARD_T), "%.0f seat" % (SR_Z + 80 + BOARD_T - FLOOR), offset=-70, tick=14)
d.dim(ax, hh, hh + pu * BACK_LEN, "back posts 500 at %d°" % BACK_DEG, offset=140, tick=14)
d.dim(ax, _a, STAY1, "stay 250", offset=-60, tick=14)
d.label(ax, 200, 560, "50 rebond under 30 soft foam, 18 birch ply;\ntwo orange ratchet straps per board wrap\ncushion, board and rails; no screws in the boards", ha="left", va="bottom")
d.label(ax, 200, 420, "seat rails: 40×40 behind, 40×80 in front,\nthe 40 step is the seat tilt", ha="left", va="bottom")
d.label(ax, 200, 300, "a chair on its own: 580 wide over the runners,\n680 over the legs, seat at %.0f" % (SR_Z + 80 + BOARD_T - FLOOR), ha="left", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "The chair",
           "Four 250 legs, two 500 runners, two 500 seat rails, two 500 back posts, one 500 top rail, two 250 stays on "
           "pivot joints. It is furniture; the cart comes to it.")
fs.save(fig, "sheet4_chair", outdir=OUT, suffix_mode=False)

print("deck underside %.0f, plate top %.0f above floor %.0f, wheel axis %.0f above floor, cantilever %.0f, "
      "column at x %.0f, seat %.0f above floor, stay top (%.0f, %.0f)"
      % (DECK_Z, DECK_Z + RAIL_H + PLATE[2], DECK_Z + RAIL_H + PLATE[2] - FLOOR, hub - FLOOR, CANTILEVER, col_x,
         SR_Z + 80 + BOARD_T - FLOOR, STAY1[0], STAY1[1]))
