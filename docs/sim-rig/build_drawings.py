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
RAIL_L = 1200          # side rails, 40x80 with the 80 vertical
HALF_W = 280           # side rail centre to centre is 560: 520 clear, 600 outside
RAIL_H, RAIL_W = 80, 40
SEAT_X = (250, 610)    # seat cross rails (40x80 across, on top of the side rails)
PED_X = (740, 1160)    # pedal cross members (40x40 between the side rails)
PED_RAIL = (700, 1200) # pedal deck rails 40x80 along X, on the cross members
PED_Y = 150            # pedal deck rails centre offset from the rig axis
UP_FOOT = 808          # raked upright: foot on the side rail top
RAKE_DEG = 60          # from horizontal, leaning forward
DECK_Z = 580           # underside of the wheel-deck rails
DECK_X = (1000, 1400)  # wheel-deck rails 40x80 along X (the cantilever)
TIE_X = 1010           # deck cross tie 40x40, behind the upright top
STRUT_FOOT = 700       # knee strut foot on the side rail top, 45 deg forward-up
PLATE = (1160, 1390, 10)      # wheelbase plate x0, x1, thickness
BASE = (1150, 1390, 95, 180)  # ClubSport DD body x0, x1, half width, height
WHEEL_X, WHEEL_D = 1080, 300  # CSL P1 wheel plane and diameter
FLOOR = -75
CASTER_X, CASTER_R = 60, 37.5
PAD_X = 1130

tan_r = np.tan(np.radians(RAKE_DEG))
UP_RUN = (DECK_Z - RAIL_H) / tan_r            # horizontal run of the upright axis
UP_TOP = UP_FOOT + UP_RUN                     # upright axis x at the deck underside
UP_LEN = (DECK_Z - RAIL_H) / np.sin(np.radians(RAKE_DEG))
# knee strut: 45 deg line from (STRUT_FOOT, RAIL_H) meets the upright axis
# knee strut: solve z-80 = x-700 against the upright axis x = UP_FOOT + (z-80)/tan
k = 1.0 / tan_r
STRUT_TOP_X = (UP_FOOT - STRUT_FOOT * k) / (1 - k)
STRUT_TOP_Z = RAIL_H + (STRUT_TOP_X - STRUT_FOOT)
STRUT_LEN = np.hypot(STRUT_TOP_X - STRUT_FOOT, STRUT_TOP_Z - RAIL_H)
CANTILEVER = DECK_X[1] - (UP_TOP + RAIL_H / 2 / np.sin(np.radians(RAKE_DEG)))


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
d.circle(ax, (CASTER_X, FLOOR + CASTER_R), CASTER_R, weight="medium", fill="paper")
d.rect(ax, (PAD_X - 30, FLOOR), 60, -FLOOR, weight="medium", fill="paper")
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
ghost(ax, [(800, pz), (1130, pz), (1130, pz + 28), (800, pz + 28)])
for px in (860, 960, 1060):
    ghost(ax, [(px, pz + 28), (px - 40, pz + 28 + 240), (px - 10, pz + 28 + 250), (px + 30, pz + 28)])
# raked upright 40x80 (80 in this plane), flat cuts on the rail top and the deck underside
up0 = np.array([UP_FOOT, RAIL_H]); up1 = np.array([UP_TOP, DECK_Z])
up_u = (up1 - up0) / np.linalg.norm(up1 - up0); up_n = np.array([-up_u[1], up_u[0]])
up_c = member(ax, up0, up1, RAIL_H, cut0=((0, RAIL_H), H), cut1=((0, DECK_Z), H), weight="heavy", fill="paper")
UP_CUT = long_point(up_c, up0, up1)
# knee strut 40x40 at 45 deg: flat on the rail top, cut against the upright's rear face
st0 = np.array([STRUT_FOOT, RAIL_H]); st1 = np.array([STRUT_TOP_X, STRUT_TOP_Z])
rear_face = (up0 + up_n * RAIL_H / 2, up_u)   # rear face line of the upright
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
ghost(ax, [(BASE[0], hub - 30), (WHEEL_X + 25, hub - 30), (WHEEL_X + 25, hub + 30), (BASE[0], hub + 30)])
ghost(ax, [(WHEEL_X, hub - WHEEL_D / 2), (WHEEL_X + 25, hub - WHEEL_D / 2),
           (WHEEL_X + 25, hub + WHEEL_D / 2), (WHEEL_X, hub + WHEEL_D / 2)])
# dimensions
d.dim(ax, (0, 0), (RAIL_L, 0), "1200", offset=-140, tick=14)
d.dim(ax, (0, FLOOR), (0, DECK_Z + RAIL_H), "735", offset=260, tick=14)
d.dim(ax, (DECK_X[0], DECK_Z + RAIL_H), (DECK_X[1], DECK_Z + RAIL_H), "400", offset=330, tick=14)
d.dim(ax, (UP_TOP + 46, DECK_Z), (DECK_X[1], DECK_Z), "%.0f floating" % CANTILEVER, offset=-60, tick=14)
d.dim(ax, (PED_RAIL[0], RAIL_H + 120), (PED_RAIL[1], RAIL_H + 120), "500", offset=40, tick=14)
d.leader(ax, up_c[3] * 0.5 + up_c[2] * 0.5, (1240, 430), "upright 40×80, cut %.0f, 60° both ends" % (5 * round(UP_CUT / 5)))
d.leader(ax, (st0 + st1) / 2 + np.array([-14, 14]), (640, 470), "knee strut 40×40, cut %.0f, 45°" % (5 * round(ST_CUT / 5)), ha="right")
# labels
d.label(ax, 1425, 700, "ClubSport DD on a 10 mm plate,\nnothing below it for 250 mm", ha="left", va="bottom")
d.label(ax, 640, 300, "the strut triangulates the lower third;\nthe top two thirds and the deck float", ha="right", va="bottom")
d.label(ax, 1225, 230, "CSL Elite V2 on two 40×80 deck rails\nacross two cross members; uprights\nstand outboard of the pedal deck", ha="left", va="bottom")
d.label(ax, -70, 620, "two plywood boards,\ncushions strapped on", ha="right", va="bottom")
d.label(ax, CASTER_X + 60, FLOOR + 20, "leveling casters, rear", ha="left")
d.label(ax, PAD_X + 50, FLOOR + 20, "pads, front", ha="left")
d.fit(ax, pad=40)
fs.caption(ax, "Side elevation, deployed",
           "Forward-raked 40×80 uprights carry a 400 mm deck that cantilevers 250 mm past them; a 45° "
           "knee strut triangulates the lower third so the wheelbase floats. The pedal deck spans two cross members.")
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
d.rect(ax, (800, -150), 330, 300, weight="medium", fill="red")
# uprights and struts sit inline on the side rails (40 wide in Y)
for s in (1, -1):
    y0 = s * yi if s > 0 else -yo
    d.rect(ax, (UP_FOOT - 46, y0), UP_RUN + 92, RAIL_W, weight="medium", fill="shade")
    d.rect(ax, (STRUT_FOOT - 28, y0), STRUT_TOP_X - STRUT_FOOT + 56, RAIL_W, weight="medium", fill="shade")
    d.rect(ax, (DECK_X[0], y0), DECK_X[1] - DECK_X[0], RAIL_W, weight="heavy", fill="paper")
d.rect(ax, (TIE_X, -yi), 40, 2 * yi, weight="heavy", fill="paper")
# plate and wheelbase ghost
d.rect(ax, (PLATE[0], -120), PLATE[1] - PLATE[0], 240, weight="medium", fill="paper")
ghost(ax, [(BASE[0], -BASE[2]), (BASE[1], -BASE[2]), (BASE[1], BASE[2]), (BASE[0], BASE[2])])
for s in (1, -1):
    d.circle(ax, (CASTER_X, s * HALF_W), CASTER_R, weight="medium", fill="paper")
    d.rect(ax, (PAD_X - 30, s * HALF_W - 30), 60, 60, weight="medium", fill="paper")
d.dim(ax, (0, -yo), (0, yo), "600", offset=-110, tick=14)
d.dim(ax, (PED_X[0], -yi), (PED_X[0], yi), "520 clear", offset=-30, tick=14)
d.dim(ax, (PED_RAIL[1], -PED_Y), (PED_RAIL[1], PED_Y), "300", offset=60, tick=14)
d.dim(ax, (0, yo), (RAIL_L, yo), "1200", offset=190, tick=14)
d.dim(ax, (DECK_X[0], -yo), (DECK_X[1], -yo), "400", offset=-110, tick=14)
d.dim(ax, (PLATE[0], 120), (PLATE[1], 120), "230", offset=160, tick=14)
d.label(ax, 965, 335, "pedal deck rails bolt to both cross members:\nbrake load goes along the rails", ha="center", va="bottom")
d.label(ax, UP_FOOT + 50, -yo - 150, "raked upright and knee strut, inline over the side rail", ha="left", va="top")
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
    d.rect(ax, (s * HALF_W - 25, FLOOR), 50, -FLOOR, weight="medium", fill="paper") # pads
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

print("upright axis %.1f mm (cut %.0f), run %.1f; strut axis %.1f mm (cut %.0f) to (%.0f, %.0f); cantilever %.0f mm"
      % (UP_LEN, UP_CUT, UP_RUN, STRUT_LEN, ST_CUT, STRUT_TOP_X, STRUT_TOP_Z, CANTILEVER))
