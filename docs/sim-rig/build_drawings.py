"""Concept drawing set for Alex's stowable sim rig (deployed state).

Three orthographic sheets in the 2Photon paper register, drawn from one
parametric description so a dimension change here moves every view. Run:

    cd /home/alex/2photon-design && .venv/bin/python \
        /home/alex/elements/carbon/docs/sim-rig/build_drawings.py

Coordinates: X forward toward the wheel, Y left, Z up, millimetres. The side
rails' bottom face is z = 0; casters and pads put the floor at z = -75.
"""
import sys
sys.path.insert(0, "/home/alex/2photon-design")
import numpy as np
import figstyle as fs
import draw2d as d

OUT = "/home/alex/elements/carbon/docs/sim-rig"
C = fs.use("2photon", "journal")

# ------------------------------------------------------------ parameters (mm)
RAIL_L = 1450          # side rails, 40x80 with the 80 vertical
HALF_W = 280           # side rail centre to centre is 560: 520 clear, 600 outside
RAIL_H, RAIL_W = 80, 40
SEAT_X = (250, 610)    # seat cross rails (40x80 across, on top of the side rails)
PED_X = (820, 1240)    # pedal cross members (40x40 between the side rails)
PED_RAIL = (780, 1280) # pedal deck rails 40x80 along X, on the cross members
PED_Y = 150            # pedal deck rails centre offset from the rig axis
UP_FOOT = 1330         # raked upright: foot on the side rail top, forward of the pedals
RAKE_DEG = 60          # from horizontal, leaning BACK toward the seat
DECK_Z = 580           # underside of the wheel-deck rails
DECK_X = (800, 1200)   # wheel-deck rails 40x80 along X; the free end faces the driver
TIE_X = 1150           # deck cross tie 40x40, on the supported side of the upright top
STRUT_FOOT = 1440      # knee strut foot on the side rail top, 45 deg back-up into the upright
PLATE = (820, 1050, 10)       # wheelbase plate x0, x1, thickness
BASE = (840, 1080, 95, 180)   # ClubSport DD body x0, x1, half width, height; shaft toward the driver
WHEEL_X, WHEEL_D = 770, 300   # CSL P1 wheel plane and diameter
FLOOR = -75
CASTER_X, CASTER_R = 60, 37.5
PAD_X = 1350

tan_r = np.tan(np.radians(RAKE_DEG))
UP_RUN = (DECK_Z - RAIL_H) / tan_r            # horizontal run of the upright axis
UP_TOP = UP_FOOT - UP_RUN                     # upright axis x at the deck underside (leans back)
UP_LEN = (DECK_Z - RAIL_H) / np.sin(np.radians(RAKE_DEG))
# knee strut: 45 deg line from (STRUT_FOOT, RAIL_H) meets the upright axis
# knee strut: solve z-80 = x-700 against the upright axis x = UP_FOOT + (z-80)/tan
k = 1.0 / tan_r
STRUT_TOP_X = (UP_FOOT - k * STRUT_FOOT) / (1 - k)   # z-80 = STRUT_FOOT - x meets x = UP_FOOT - k (z-80)
STRUT_TOP_Z = RAIL_H + (STRUT_FOOT - STRUT_TOP_X)
STRUT_LEN = np.hypot(STRUT_TOP_X - STRUT_FOOT, STRUT_TOP_Z - RAIL_H)
CANTILEVER = (UP_TOP - RAIL_H / 2 / np.sin(np.radians(RAKE_DEG))) - DECK_X[0]


def isect(p, u, q, v):
    """Intersection of lines p + s*u and q + t*v."""
    p, u, q, v = map(lambda a: np.asarray(a, float), (p, u, q, v))
    A = np.array([u, -v]).T
    s, _ = np.linalg.solve(A, q - p)
    return p + s * u


def member(ax, p0, p1, width, cut0=None, cut1=None, **kw):
    """A bar of `width` along p0->p1 in the drawing plane. cut0/cut1 are (point,
    direction) lines the ends are trimmed against; None = square end."""
    p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
    u = p1 - p0; u /= np.linalg.norm(u); n = np.array([-u[1], u[0]])
    edges = [(p0 + n * width / 2, u), (p0 - n * width / 2, u)]
    c0 = cut0 or (p0, n)
    c1 = cut1 or (p1, n)
    a = isect(edges[0][0], u, *c0); b = isect(edges[1][0], u, *c0)
    c = isect(edges[1][0], u, *c1); e = isect(edges[0][0], u, *c1)
    d.poly(ax, [a, b, c, e], **kw)
    return a, b, c, e


def long_point(corners, p0, p1):
    """Stock length to cut: the longest extent of the trimmed bar along its axis."""
    p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
    u = (p1 - p0) / np.linalg.norm(p1 - p0)
    t = [np.dot(np.asarray(c, float) - p0, u) for c in corners]
    return max(t) - min(t)


def ghost(ax, pts, closed=True):
    d.poly(ax, pts, weight="hairline", style="dotted", fill=None, closed=closed)


# ------------------------------------------------------------ sheet 1: side
fig, ax = fs.figure("double", ratio=0.62); fs.blank(ax)
H = (1, 0)  # horizontal cut direction (a flat cut on a rail face)
# floor
d.line(ax, (-150, FLOOR), (1500, FLOOR), weight="hairline", style="dashed")
# side rail (seen edge on)
d.rect(ax, (0, 0), RAIL_L, RAIL_H, weight="heavy", fill="paper")
# casters (rear) and pads (front) under the rail
for cx in (CASTER_X, PAD_X):  # leveling casters at all four corners: wheel plus a screw-down foot
    d.circle(ax, (cx, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (cx + 30, FLOOR), 24, 12, weight="medium", fill="ink")
# seat cross rails on top (40 x 80)
for x in SEAT_X:
    d.rect(ax, (x - 20, RAIL_H), 40, 80, weight="heavy", fill="paper")
# seat boards: seat rises forward 10 deg, back leans 25 deg, small gap at the hinge
seat0 = np.array([SEAT_X[0] - 20, RAIL_H + 80 + 10])
seat_dir = np.array([np.cos(np.radians(10)), np.sin(np.radians(10))])
member(ax, seat0, seat0 + seat_dir * 450, 18, weight="medium", fill="shade")
back0 = seat0 + np.array([-30, 15])
back_dir = np.array([-np.sin(np.radians(25)), np.cos(np.radians(25))])
member(ax, back0, back0 + back_dir * 600, 18, weight="medium", fill="shade")
# pedal cross members (40 x 40, across) and pedal deck rails (40 x 80, along X)
for x in PED_X:
    d.rect(ax, (x - 20, RAIL_H), 40, 40, weight="heavy", fill="paper")
d.rect(ax, (PED_RAIL[0], RAIL_H + 40), PED_RAIL[1] - PED_RAIL[0], 80, weight="heavy", fill="paper")
# pedals (CSL Elite V2) as a ghost: base plate + three levers leaning back
pz = RAIL_H + 40 + 80
ghost(ax, [(880, pz), (1210, pz), (1210, pz + 28), (880, pz + 28)])
for px in (940, 1040, 1140):
    ghost(ax, [(px, pz + 28), (px - 40, pz + 28 + 240), (px - 10, pz + 28 + 250), (px + 30, pz + 28)])
# raked upright 40x80 (80 in this plane), flat cuts on the rail top and the deck underside
up0 = np.array([UP_FOOT, RAIL_H]); up1 = np.array([UP_TOP, DECK_Z])
up_u = (up1 - up0) / np.linalg.norm(up1 - up0); up_n = np.array([-up_u[1], up_u[0]])
up_c = member(ax, up0, up1, RAIL_H, cut0=((0, RAIL_H), H), cut1=((0, DECK_Z), H), weight="heavy", fill="paper")
UP_CUT = long_point(up_c, up0, up1)
# knee strut 40x40 at 45 deg: flat on the rail top, cut against the upright's rear face
st0 = np.array([STRUT_FOOT, RAIL_H]); st1 = np.array([STRUT_TOP_X, STRUT_TOP_Z])
rear_face = (up0 - up_n * RAIL_H / 2, up_u)   # the upright face toward the strut
st_c = member(ax, st0, st1, 40, cut0=((0, RAIL_H), H), cut1=rear_face, weight="heavy", fill="paper")
ST_CUT = long_point(st_c, st0, st1)
# wheel-deck rails (cantilever), the cross tie hidden behind them
d.rect(ax, (DECK_X[0], DECK_Z), DECK_X[1] - DECK_X[0], RAIL_H, weight="heavy", fill="paper")
ghost(ax, [(TIE_X, DECK_Z), (TIE_X + 40, DECK_Z), (TIE_X + 40, DECK_Z + 40), (TIE_X, DECK_Z + 40)])
# wheelbase plate: the subject
d.rect(ax, (PLATE[0], DECK_Z + RAIL_H), PLATE[1] - PLATE[0], PLATE[2], weight="medium", fill="red")
# wheelbase body, shaft, quick release and wheel as ghosts
bz = DECK_Z + RAIL_H + PLATE[2]
ghost(ax, [(BASE[0], bz), (BASE[1], bz), (BASE[1], bz + BASE[3]), (BASE[0], bz + BASE[3])])
hub = bz + BASE[3] / 2
ghost(ax, [(WHEEL_X + 25, hub - 30), (BASE[0], hub - 30), (BASE[0], hub + 30), (WHEEL_X + 25, hub + 30)])
ghost(ax, [(WHEEL_X, hub - WHEEL_D / 2), (WHEEL_X + 25, hub - WHEEL_D / 2),
           (WHEEL_X + 25, hub + WHEEL_D / 2), (WHEEL_X, hub + WHEEL_D / 2)])
# dimensions
d.dim(ax, (0, 0), (RAIL_L, 0), "%d" % RAIL_L, offset=-140, tick=14)
d.dim(ax, (0, FLOOR), (0, DECK_Z + RAIL_H), "735", offset=260, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z + RAIL_H), (DECK_X[1], DECK_Z + RAIL_H), "400", offset=330, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z), (UP_TOP - 46, DECK_Z), "%.0f floating" % CANTILEVER, offset=-60, tick=14)
d.dim(ax, (PED_RAIL[0], RAIL_H + 120), (PED_RAIL[1], RAIL_H + 120), "500", offset=40, tick=14)
d.leader(ax, (up0 + up1) / 2 + np.array([40, -24]), (1500, 430), "upright 40\u00d780, cut %.0f, 60\u00b0 both ends" % (5 * round(UP_CUT / 5)))
d.leader(ax, (st0 + st1) / 2 + np.array([14, 14]), (1500, 300), "knee strut 40\u00d740, cut %.0f, 45\u00b0" % (5 * round(ST_CUT / 5)))
# labels
d.label(ax, 1110, 900, "ClubSport DD on a 10 mm plate, shaft toward you,\nnothing below the deck for %.0f mm" % CANTILEVER, ha="left", va="bottom")
d.label(ax, 1480, 40, "uprights stand forward of the pedals\nand lean back; the strut triangulates\nthe lower third from the front", ha="left", va="bottom")
d.label(ax, 640, 430, "CSL Elite V2 on two 40\u00d780 deck rails\nacross two cross members, under the wheel", ha="right", va="bottom")
d.label(ax, -70, 620, "two plywood boards,\ncushions strapped on", ha="right", va="bottom")
d.label(ax, CASTER_X + 70, FLOOR + 14, "leveling casters at all four corners: roll it, then screw the feet down", ha="left", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "Side elevation, deployed",
           "40\u00d780 uprights stand forward of the pedals and lean back at 60\u00b0 toward the driver; the 400 mm deck cantilevers %.0f mm back over the knees and a 45\u00b0 knee strut from the front braces only the lower third. The pedal deck spans two cross members." % CANTILEVER)
fs.save(fig, "sheet1_side", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 2: plan
fig, ax = fs.figure("double", ratio=0.5); fs.blank(ax)
yo, yi = HALF_W + RAIL_W / 2, HALF_W - RAIL_W / 2
for s in (1, -1):
    d.rect(ax, (0, s * yi if s > 0 else -yo), RAIL_L, RAIL_W, weight="heavy", fill="paper")
# seat cross rails over the full width, pedal cross members between the rails
for x in SEAT_X:
    d.rect(ax, (x - 20, -yo), 40, 2 * yo, weight="heavy", fill="paper")
for x in PED_X:
    d.rect(ax, (x - 20, -yi), 40, 2 * yi, weight="heavy", fill="paper")
# seat board ghost
ghost(ax, [(SEAT_X[0] - 20, -225), (SEAT_X[0] + 430, -225), (SEAT_X[0] + 430, 225), (SEAT_X[0] - 20, 225)])
# pedal deck rails and the pedal set: the subject of this sheet
for s in (1, -1):
    d.rect(ax, (PED_RAIL[0], s * PED_Y - 20), PED_RAIL[1] - PED_RAIL[0], 40, weight="heavy", fill="paper")
d.rect(ax, (880, -150), 330, 300, weight="medium", fill="red")
# uprights and struts sit inline on the side rails (40 wide in Y)
for s in (1, -1):
    y0 = s * yi if s > 0 else -yo
    d.rect(ax, (UP_TOP - 46, y0), UP_RUN + 92, RAIL_W, weight="medium", fill="shade")
    d.rect(ax, (STRUT_TOP_X - 28, y0), STRUT_FOOT - STRUT_TOP_X + 56, RAIL_W, weight="medium", fill="shade")
    d.rect(ax, (DECK_X[0], y0), DECK_X[1] - DECK_X[0], RAIL_W, weight="heavy", fill="paper")
d.rect(ax, (TIE_X, -yi), 40, 2 * yi, weight="heavy", fill="paper")
# plate and wheelbase ghost
d.rect(ax, (PLATE[0], -120), PLATE[1] - PLATE[0], 240, weight="medium", fill=None)
ghost(ax, [(BASE[0], -BASE[2]), (BASE[1], -BASE[2]), (BASE[1], BASE[2]), (BASE[0], BASE[2])])
for s in (1, -1):
    d.circle(ax, (CASTER_X, s * HALF_W), CASTER_R, weight="medium", fill="paper")
    d.circle(ax, (PAD_X, s * HALF_W), CASTER_R, weight="medium", fill="paper")
d.dim(ax, (0, -yo), (0, yo), "600", offset=-110, tick=14)
d.dim(ax, (PED_X[0], -yi), (PED_X[0], yi), "520 clear", offset=-30, tick=14)
d.dim(ax, (PED_RAIL[1], -PED_Y), (PED_RAIL[1], PED_Y), "300", offset=60, tick=14)
d.dim(ax, (0, yo), (RAIL_L, yo), "%d" % RAIL_L, offset=190, tick=14)
d.dim(ax, (DECK_X[0], -yo), (DECK_X[1], -yo), "400", offset=-110, tick=14)
d.dim(ax, (PLATE[0], 120), (PLATE[1], 120), "230", offset=230, tick=14)
d.label(ax, 430, 335, "pedal deck rails bolt to both cross members:\nbrake load goes along the rails", ha="center", va="bottom")
d.label(ax, UP_TOP, -yo - 150, "raked upright and knee strut, inline over the side rail", ha="left", va="top")
d.fit(ax, pad=40)
fs.caption(ax, "Plan, deployed",
           "Everything stands on two 40×80 side rails 520 mm apart. The pedal set is the heavy load: its two "
           "40×80 deck rails cross both pedal cross members and bolt at every crossing.")
fs.save(fig, "sheet2_plan", outdir=OUT, suffix_mode=False)

# ------------------------------------------------------------ sheet 3: front
fig, ax = fs.figure("single", ratio=1.25); fs.blank(ax)
d.line(ax, (-420, FLOOR), (420, FLOOR), weight="hairline", style="dashed")
for s in (1, -1):
    y0 = s * yi if s > 0 else -yo
    d.rect(ax, (y0, 0), RAIL_W, RAIL_H, weight="heavy", fill="paper")              # side rails
    d.rect(ax, (y0, RAIL_H), RAIL_W, DECK_Z - RAIL_H, weight="heavy", fill="paper") # uprights, vertical in this view
    d.rect(ax, (y0, DECK_Z), RAIL_W, RAIL_H, weight="heavy", fill="paper")         # deck rails
    d.circle(ax, (s * HALF_W, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")  # leveling casters
    d.rect(ax, (s * PED_Y - 20, RAIL_H + 40), 40, 80, weight="heavy", fill="paper") # pedal deck rails
d.rect(ax, (-yi, RAIL_H), 2 * yi, 40, weight="heavy", fill="paper")               # front pedal cross member
d.rect(ax, (-yi, DECK_Z), 2 * yi, 40, weight="heavy", fill="paper")               # deck cross tie
ghost(ax, [(-yo, RAIL_H), (yo, RAIL_H), (yo, RAIL_H + 80), (-yo, RAIL_H + 80)])   # seat cross rails behind
ghost(ax, [(-225, RAIL_H + 90), (225, RAIL_H + 90), (225, 714), (-225, 714)])     # seat back behind
d.rect(ax, (-120, DECK_Z + RAIL_H), 240, PLATE[2], weight="medium", fill="red")   # plate: the subject
bz = DECK_Z + RAIL_H + PLATE[2]
ghost(ax, [(-BASE[2], bz), (BASE[2], bz), (BASE[2], bz + BASE[3]), (-BASE[2], bz + BASE[3])])
d.circle(ax, (0, bz + BASE[3] / 2), WHEEL_D / 2, weight="hairline", style="dotted")
d.dim(ax, (-yo, FLOOR), (yo, FLOOR), "600", offset=-90, tick=14)
d.dim(ax, (yo, FLOOR), (yo, bz), "745 to the base", offset=90, tick=14)
d.dim(ax, (-PED_Y, RAIL_H + 120), (PED_Y, RAIL_H + 120), "300", offset=40, tick=14)
d.dim(ax, (-120, bz), (120, bz), "240", offset=60, tick=14)
d.label(ax, -yo - 30, DECK_Z + 40, "deck cross tie closes\nthe torsion box", ha="right", va="center")
d.fit(ax, pad=40)
fs.caption(ax, "Front, deployed",
           "The two uprights, the deck rails, the cross tie and the plate form the box that takes the 12 Nm steering "
           "torque. No monitor on the rig; the display stays on the desk.")
fs.save(fig, "sheet3_front", outdir=OUT, suffix_mode=False)


# ------------------------------------------------------------ sheet 4: seat
# Chandigarh-style: a reclined plywood back on raked posts, a plywood seat on
# two stock rails of different height (the tilt comes from 40x40 behind and
# 40x80 in front, no wedges), rebond foam under a soft top layer, everything
# held by ratchet straps that wrap cushion, board and rails. No screws in the
# boards. The back folds forward onto the seat for stowage.
SEAT_REAR_X, SEAT_FRONT_X = 250, 610   # seat rail centres (40x40 rear, 40x80 front)
BOARD_T, CHIP_T, SOFT_T = 18, 50, 30   # plywood, rebond foam, soft foam (seat)
BACK_CHIP_T, BACK_SOFT_T = 40, 20
BACK_DEG, BACK_LEN, BACK_W = 25, 640, 450
STRAP_W = 25

fig, ax = fs.figure("double", ratio=0.6); fs.blank(ax)
d.line(ax, (-250, FLOOR), (900, FLOOR), weight="hairline", style="dashed")
d.rect(ax, (0, 0), 800, RAIL_H, weight="heavy", fill="paper")              # side rail, cut short
d.line(ax, (800, -10), (830, RAIL_H + 10), weight="hairline")               # break mark
d.line(ax, (820, -10), (850, RAIL_H + 10), weight="hairline")
d.circle(ax, (CASTER_X, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
d.rect(ax, (CASTER_X + 30, FLOOR), 24, 12, weight="medium", fill="ink")
d.rect(ax, (SEAT_REAR_X - 20, RAIL_H), 40, 40, weight="heavy", fill="paper")   # rear seat rail 40x40
d.rect(ax, (SEAT_FRONT_X - 20, RAIL_H), 40, 80, weight="heavy", fill="paper")  # front seat rail 40x80
# seat board rests on both rail tops: rear top z=120, front top z=160
b0 = np.array([SEAT_REAR_X - 20, RAIL_H + 40.0]); b1 = np.array([SEAT_FRONT_X + 70, RAIL_H + 80.0])
bu = (b1 - b0) / np.linalg.norm(b1 - b0); bn = np.array([-bu[1], bu[0]])
board = member(ax, b0, b1, BOARD_T, weight="medium", fill="shade")
# the board sits ON the rails: shift up by half its thickness
def layer(p0, p1, below, t, fill):
    q0 = p0 + bn * (below + t / 2); q1 = p1 + bn * (below + t / 2)
    return member(ax, q0, q1, t, weight="medium", fill=fill)
seat_board = layer(b0, b1, 0, BOARD_T, "shade")
layer(b0 + bu * 10, b1 - bu * 10, BOARD_T, CHIP_T, "grey")
layer(b0 + bu * 10, b1 - bu * 10, BOARD_T + CHIP_T, SOFT_T, "paper")
# two straps wrap cushion, board and both rails; seen edge-on as a band at the front edge
top = BOARD_T + CHIP_T + SOFT_T
for tpos in (0.0,):
    pass
strap_front = [b1 - bu * 10 + bn * top, b1 + bn * top, b1 + bn * (-0), b1 - bu * 70 + bn * (-0)]
d.poly(ax, [b1 - bu * 8 + bn * top, b1 + bn * top, b1 + bn * 0, b1 - bu * 8 + bn * 0],
       weight="medium", fill="red")                                         # front wrap
d.poly(ax, [b0 + bn * top, b0 + bu * 8 + bn * top, b0 + bu * 8, b0], weight="medium", fill="red")  # rear wrap
d.line(ax, b0 + bn * top, b1 + bn * top, weight="medium", color=C["red"])  # strap over the cushion
d.line(ax, (SEAT_REAR_X - 20, RAIL_H), (SEAT_FRONT_X - 20, RAIL_H), weight="medium", color=C["red"])  # strap under the rails
d.rect(ax, (SEAT_REAR_X - 20, RAIL_H), 2, 40, weight="medium", fill="red")
d.rect(ax, (SEAT_FRONT_X - 22, RAIL_H), 2, 80, weight="medium", fill="red")
# backrest: posts hinge on the rear rail top, lean back 25 deg
h = np.array([SEAT_REAR_X, RAIL_H + 40.0])
pu = np.array([-np.sin(np.radians(BACK_DEG)), np.cos(np.radians(BACK_DEG))]); pn = np.array([-pu[1], pu[0]])
post0 = h + pu * 0; post1 = h + pu * BACK_LEN
member(ax, post0, post1, 40, weight="heavy", fill="paper")                 # raked post 40x40
d.circle(ax, h, 6, weight="medium", fill="ink")                            # hinge pin
d.rect(ax, (post1 - pu * 20 - pn * 20)[0] * 0 + post1[0] - 20, post1[1] - 40, 40, 40, weight="heavy", fill="paper") if False else None
member(ax, post1 - pu * 40, post1, 40, weight="heavy", fill="paper")       # top rail, seen end on
# back board on the posts' front face, from 60 above the hinge to the top
front_face = -pn * 20  # the front of the post is toward +x: pn points to -x? use explicit
fx = np.array([np.cos(np.radians(BACK_DEG)), np.sin(np.radians(BACK_DEG))])  # front normal of the back
bb0 = h + pu * 60 + fx * 20; bb1 = h + pu * (BACK_LEN - 10) + fx * 20
member(ax, bb0 + fx * BOARD_T / 2, bb1 + fx * BOARD_T / 2, BOARD_T, weight="medium", fill="shade")
member(ax, bb0 + fx * (BOARD_T + BACK_CHIP_T / 2) + pu * 10, bb1 + fx * (BOARD_T + BACK_CHIP_T / 2) - pu * 10, BACK_CHIP_T, weight="medium", fill="grey")
member(ax, bb0 + fx * (BOARD_T + BACK_CHIP_T + BACK_SOFT_T / 2) + pu * 10, bb1 + fx * (BOARD_T + BACK_CHIP_T + BACK_SOFT_T / 2) - pu * 10, BACK_SOFT_T, weight="medium", fill="paper")
btop = BOARD_T + BACK_CHIP_T + BACK_SOFT_T + 20
d.line(ax, h + pu * 60 + fx * btop, h + pu * (BACK_LEN - 10) + fx * btop, weight="medium", color=C["red"])  # strap on the back cushion
d.line(ax, h + pu * 60 - fx * 20, h + pu * (BACK_LEN - 10) - fx * 20, weight="medium", color=C["red"])        # strap behind the posts
d.poly(ax, [h + pu * 52 + fx * btop, h + pu * 60 + fx * btop, h + pu * 60 - fx * 20, h + pu * 52 - fx * 20], weight="medium", fill="red")
d.poly(ax, [h + pu * (BACK_LEN - 10) + fx * btop, h + pu * (BACK_LEN - 2) + fx * btop, h + pu * (BACK_LEN - 2) - fx * 20, h + pu * (BACK_LEN - 10) - fx * 20], weight="medium", fill="red")
# stay: 40x40 strut from the post at 300 up, pinned to the side rail top behind
stay_top = h + pu * 300 - fx * 20
stay_foot = np.array([40.0, RAIL_H])
member(ax, stay_foot, stay_top, 40, cut0=((0, RAIL_H), H), weight="heavy", fill="paper")
for xx in (40, 90, 140):
    d.circle(ax, (xx, RAIL_H + 20), 4, weight="hairline", fill="paper")
d.label(ax, 170, -16, "pin: 3 back angles", ha="left", va="top")
# folded ghost: the back rotated forward about the hinge onto the seat
ang = np.radians(-(90 + BACK_DEG) + 6.3 + 180)  # lies parallel to the seat board
gu = np.array([np.cos(np.radians(6.3)), np.sin(np.radians(6.3))])  # folded post direction = along the seat
gn = np.array([-gu[1], gu[0]])
lift = top + 10
g0 = h + gn * lift; g1 = h + gu * BACK_LEN + gn * lift
ghost(ax, [g0 - gn * 20, g1 - gn * 20, g1 + gn * 20, g0 + gn * 20])                # posts
ghost(ax, [g0 + gu * 60 - gn * (20 + BOARD_T + BACK_CHIP_T + BACK_SOFT_T), g1 - gu * 10 - gn * (20 + BOARD_T + BACK_CHIP_T + BACK_SOFT_T),
           g1 - gu * 10 - gn * 20, g0 + gu * 60 - gn * 20])                          # board + cushions, face down
# dimensions and labels
d.dim(ax, b0, b1, "seat 450 at 6°", offset=-130, tick=14)
d.dim(ax, h, h + pu * BACK_LEN, "back posts 640 at 25\u00b0", offset=130, tick=14)
d.dim(ax, (SEAT_FRONT_X + 70, FLOOR), (SEAT_FRONT_X + 70, RAIL_H + 80 + BOARD_T), "%.0f" % (RAIL_H + 80 + BOARD_T - FLOOR), offset=-120, tick=14)
d.label(ax, 720, 560, "50 rebond foam under 30 soft foam,\n18 birch ply, no screws in the board", ha="left", va="bottom")
d.label(ax, 720, 440, "two 25 mm orange ratchet straps per board\nwrap cushion, board and both rails;\nratchets ride under the rails", ha="left", va="bottom")
d.label(ax, -60, 560, "back folds forward onto the seat\n(dotted); cushions stay strapped", ha="right", va="bottom")
d.leader(ax, h, (-40, 150), "hinge on the rear seat rail", ha="right")
d.fit(ax, pad=40)
fs.caption(ax, "Seat module, deployed and folded",
           "Plywood seat on a 40×40 and a 40×80 rail for the tilt, plywood back on raked 40×40 posts that "
           "hinge on the rear rail; orange ratchet straps hold foam and board to the rails, the stripe of the rig.")
fs.save(fig, "sheet4_seat", outdir=OUT, suffix_mode=False)


# ------------------------------------------------------------ sheet 5: detachable chair
# Option B: the seat is a chair that lives in the room; only the rig stows.
# Two 40x40 runners under the chair ride ON the rig's side rails like a
# drawer, between guide blocks; a horizontal pin through each guide block and
# runner locks them in one of three holes. The pin takes the brake push and
# the three holes are the guest seat-to-pedal adjustment. Standalone, the
# chair stands on four short legs at exactly the rail height, so the seat is
# at the same height docked or not. The rig is a 1000 mm cart, nothing folds.
RIG_X0 = 450                     # rig side rails start here (old frame coordinates)
DOCK = 300                       # engagement of the runners over the rig rails
RUN_X = (150, RIG_X0 + DOCK)     # chair runners, 600 long
LEG_X = (190, 710)               # chair legs under the runner ends
PIN_X = (RIG_X0 + 60, RIG_X0 + 110, RIG_X0 + 160)

fig, ax = fs.figure("double", ratio=0.6); fs.blank(ax)
d.line(ax, (-150, FLOOR), (1600, FLOOR), weight="hairline", style="dashed")
# rig cart
d.rect(ax, (RIG_X0, 0), RAIL_L - RIG_X0, RAIL_H, weight="heavy", fill="paper")
for cx in (RIG_X0 + 60, PAD_X):
    d.circle(ax, (cx, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (cx + 30, FLOOR), 24, 12, weight="medium", fill="ink")
for x in PED_X:
    d.rect(ax, (x - 20, RAIL_H), 40, 40, weight="heavy", fill="paper")
d.rect(ax, (PED_RAIL[0], RAIL_H + 40), PED_RAIL[1] - PED_RAIL[0], 80, weight="heavy", fill="paper")
member(ax, up0, up1, RAIL_H, cut0=((0, RAIL_H), H), cut1=((0, DECK_Z), H), weight="heavy", fill="paper")
member(ax, st0, st1, 40, cut0=((0, RAIL_H), H), cut1=rear_face, weight="heavy", fill="paper")
d.rect(ax, (DECK_X[0], DECK_Z), DECK_X[1] - DECK_X[0], RAIL_H, weight="heavy", fill="paper")
d.rect(ax, (PLATE[0], DECK_Z + RAIL_H), PLATE[1] - PLATE[0], PLATE[2], weight="medium", fill="paper")
bz = DECK_Z + RAIL_H + PLATE[2]
ghost(ax, [(BASE[0], bz), (BASE[1], bz), (BASE[1], bz + BASE[3]), (BASE[0], bz + BASE[3])])
hub = bz + BASE[3] / 2
ghost(ax, [(WHEEL_X, hub - WHEEL_D / 2), (WHEEL_X + 25, hub - WHEEL_D / 2),
           (WHEEL_X + 25, hub + WHEEL_D / 2), (WHEEL_X, hub + WHEEL_D / 2)])
# guide block on the rig rail's inner face, dock zone
d.rect(ax, (RIG_X0, RAIL_H), DOCK, 40, weight="hairline", style="dotted", fill=None)
# chair: legs (outboard plane, lighter), runners on the rail tops, seat rails, boards, back
for lx in LEG_X:
    d.rect(ax, (lx - 20, FLOOR), 40, RAIL_H - FLOOR, weight="medium", fill="shade")
    d.circle(ax, (lx, FLOOR + 6), 6, weight="hairline", fill="paper")
d.rect(ax, (RUN_X[0], RAIL_H), RUN_X[1] - RUN_X[0], 40, weight="heavy", fill="paper")     # runner 40x40
for i, px in enumerate(PIN_X):
    d.circle(ax, (px, RAIL_H + 20), 5, weight="hairline", fill="paper")
d.circle(ax, (PIN_X[1], RAIL_H + 20), 6, weight="medium", fill="red")                     # the pin, subject
SR_Z = RAIL_H + 40                                                                          # seat rails sit on the runners
d.rect(ax, (SEAT_REAR_X - 20, SR_Z), 40, 40, weight="heavy", fill="paper")                 # rear 40x40
d.rect(ax, (SEAT_FRONT_X - 20, SR_Z), 40, 80, weight="heavy", fill="paper")                # front 40x80
b0 = np.array([SEAT_REAR_X - 20, SR_Z + 40.0]); b1 = np.array([SEAT_FRONT_X + 70, SR_Z + 80.0])
bu = (b1 - b0) / np.linalg.norm(b1 - b0); bn = np.array([-bu[1], bu[0]])
def layer5(p0, p1, below, t, fill):
    q0 = p0 + bn * (below + t / 2); q1 = p1 + bn * (below + t / 2)
    return member(ax, q0, q1, t, weight="medium", fill=fill)
layer5(b0, b1, 0, BOARD_T, "shade"); layer5(b0 + bu * 10, b1 - bu * 10, BOARD_T, CHIP_T, "grey")
layer5(b0 + bu * 10, b1 - bu * 10, BOARD_T + CHIP_T, SOFT_T, "paper")
hh = np.array([SEAT_REAR_X, SR_Z + 40.0])
member(ax, hh, hh + pu * BACK_LEN, 40, weight="heavy", fill="paper")                      # fixed back post
bb0 = hh + pu * 60 + fx * 20; bb1 = hh + pu * (BACK_LEN - 10) + fx * 20
member(ax, bb0 + fx * BOARD_T / 2, bb1 + fx * BOARD_T / 2, BOARD_T, weight="medium", fill="shade")
member(ax, bb0 + fx * (BOARD_T + BACK_CHIP_T / 2) + pu * 10, bb1 + fx * (BOARD_T + BACK_CHIP_T / 2) - pu * 10, BACK_CHIP_T, weight="medium", fill="grey")
member(ax, bb0 + fx * (BOARD_T + BACK_CHIP_T + BACK_SOFT_T / 2) + pu * 10, bb1 + fx * (BOARD_T + BACK_CHIP_T + BACK_SOFT_T / 2) - pu * 10, BACK_SOFT_T, weight="medium", fill="paper")
# fixed stay from the runner's rear end up to the post: the chair is one rigid piece
stay0 = np.array([RUN_X[0] + 20, RAIL_H + 40.0]); stay1 = hh + pu * 300 - fx * 20
member(ax, stay0, stay1, 40, cut0=((0, RAIL_H + 40), H), weight="heavy", fill="paper")
# dims and labels
d.dim(ax, (RIG_X0, 0), (RAIL_L, 0), "rig cart %d" % (RAIL_L - RIG_X0), offset=-140, tick=14)
d.dim(ax, (RIG_X0, RAIL_H + 40), (RIG_X0 + DOCK, RAIL_H + 40), "dock %d" % DOCK, offset=160, tick=14)
d.dim(ax, (RUN_X[0], RAIL_H), (RUN_X[1], RAIL_H), "runners %d" % (RUN_X[1] - RUN_X[0]), offset=-60, tick=14)
d.dim(ax, (RUN_X[0] - 60, FLOOR), (RUN_X[0] - 60, SR_Z + 80 + BOARD_T), "%.0f" % (SR_Z + 80 + BOARD_T - FLOOR), offset=80, tick=14)
d.leader(ax, (PIN_X[1], RAIL_H + 26), (RIG_X0 - 20, 520), "pin through guide block and runner, one of three\nholes: takes the brake push and sets the seat-to-pedal\ndistance in 50 mm steps", ha="right")
d.label(ax, 1480, 40, "rig: 1000 mm cart on four leveling\ncasters, nothing folds; roll it away", ha="left", va="bottom")
d.label(ax, 40, 760, "chair: one rigid piece on 155 mm legs,\nsame seat height docked or alone;\nslides onto the rig like a drawer", ha="right", va="bottom")
d.fit(ax, pad=40)
fs.caption(ax, "Option B: detachable chair, stowable rig",
           "The seat becomes a rigid chair on short legs. Two 40×40 runners under it ride on the rig's side rails "
           "between guide blocks and pin in one of three positions. Only the 1000 mm rig cart stows.")
fs.save(fig, "sheet5_detachable", outdir=OUT, suffix_mode=False)

print("upright axis %.1f mm (cut %.0f), run %.1f; strut axis %.1f mm (cut %.0f) to (%.0f, %.0f); cantilever %.0f mm"
      % (UP_LEN, UP_CUT, UP_RUN, STRUT_LEN, ST_CUT, STRUT_TOP_X, STRUT_TOP_Z, CANTILEVER))
