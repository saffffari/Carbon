# Derive the cut and drilled upright from McMaster's own CAD of rail 5969N14.
#
#   freecadcmd derive_upright.py
#
# The vendor STEP is the rail as sold (304.8 mm). The box light uses it cut
# square to 291.7 mm with three 3.2 mm cross holes for the M3 screws that hold
# the diffuser standoffs. This writes that part, in the vendor frame (rail
# along X, section centred on the axis, length centred on the origin):
#
#   cad/derived/5969N14-upright-291.7.step
#
# cad/ is not tracked (vendor CAD is fetched, not redistributed); this script
# is what makes the derived file reproducible. Lengths in millimetres.
import os
import re
import sys

import FreeCAD
import Part

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(HERE, "cad", "mcmaster", "5969N14_Miniature T-Slotted Framing.STEP")
TARGET = os.path.join(HERE, "cad", "derived", "5969N14-upright-291.7.step")

LENGTH = 291.7            # finished length
HOLE_DIAMETER = 3.2       # clearance for M3
HOLE_X = (-100.0, 0.0, 100.0)  # from the middle of the finished length

rail = Part.Shape()
rail.read(SOURCE)
box = rail.BoundBox
if abs(box.XLength - 304.8) > 0.01 or abs(box.YLength - 10.0) > 0.01:
    sys.exit("unexpected vendor rail: %.3f x %.3f x %.3f" % (box.XLength, box.YLength, box.ZLength))

keep = Part.makeBox(LENGTH, 20.0, 20.0, FreeCAD.Vector(-LENGTH / 2.0, -10.0, -10.0))
upright = rail.common(keep)
for x in HOLE_X:
    drill = Part.makeCylinder(HOLE_DIAMETER / 2.0, 20.0, FreeCAD.Vector(x, -10.0, 0.0),
                              FreeCAD.Vector(0.0, 1.0, 0.0))
    upright = upright.cut(drill)
upright = upright.removeSplitter()
if len(upright.Solids) != 1 or not upright.isValid():
    sys.exit("derived upright is not one valid solid")

os.makedirs(os.path.dirname(TARGET), exist_ok=True)
upright.exportStep(TARGET)
# The exporter stamps the wall-clock time into the header; pin it so the same
# vendor file always gives the same bytes (the assembly records a hash).
with open(TARGET, "r", encoding="ascii", errors="strict") as handle:
    text = handle.read()
text, stamped = re.subn(r"(FILE_NAME\('[^']*',')[^']*(')", r"\g<1>1970-01-01T00:00:00\g<2>", text, count=1)
if stamped != 1:
    sys.exit("STEP header not recognised; cannot pin the timestamp")
with open(TARGET, "w", encoding="ascii", newline="\n") as handle:
    handle.write(text)
out = upright.BoundBox
print("wrote %s  %.3f x %.3f x %.3f mm, volume %.1f mm3" %
      (os.path.relpath(TARGET, HERE), out.XLength, out.YLength, out.ZLength, upright.Volume))
