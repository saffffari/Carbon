#!/usr/bin/env python3
"""Build the Workshop record of the 2P box light.

    python3 data/box-light/build_assembly.py            write the files
    python3 data/box-light/build_assembly.py --check    exit 1 if they are stale

Reads, in this folder:

    2p-box-light.carbon-part   the parametric model drawn in Carbon
                               (four plates and the diffuser)
    sourcing.json              supplier pages as read on the dates recorded there
    cad/                       vendor CAD, not tracked (CAD-SOURCES.md says
                               where each file comes from)

Writes:

    2p-box-light.carbon-assembly   components, poses, hole ports, mates, prices
    CAD-SOURCES.md                 every CAD file with its source and hash

The assembly is one tree (DESIGN.md "One tree"): SHELL and LIGHT ENGINE are
groups, and every bracket, screw, insert and foot sits under the part that
carries it. Poses are written local to that parent. The light engine is held
as a slider: it comes out through the front for service.

Hole positions are not typed here. They are read from the part with
`build/part_check --json`, so a change to the model moves the brackets,
screws, dowels, inserts and feet with it. What IS typed here is the frame of
each vendor CAD file (where its holes and seats are in its own coordinates),
measured from the STEP files, and the handful of design numbers the part does
not carry (the light-engine stack behind the diffuser).

Coordinates: millimetres, X width, Y depth (front at y = 0), Z up.
Nothing here contacts a supplier or the network.
"""
import argparse
import hashlib
import json
import math
import os
import subprocess
import sys
from urllib.parse import quote

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
PART = "2p-box-light.carbon-part"
ASSEMBLY = "2p-box-light.carbon-assembly"
SOURCES = "CAD-SOURCES.md"

X, Y, Z = (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)


def neg(a):
    return (-a[0], -a[1], -a[2])


def add(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def mul(a, s):
    return (a[0] * s, a[1] * s, a[2] * s)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def tidy(v):
    v = round(v, 9)
    return 0.0 if v == 0 else v


def quat(ex, ey):
    """Orientation (w, x, y, z) taking local X, Y to the given world axes."""
    ez = cross(ex, ey)
    m = ((ex[0], ey[0], ez[0]), (ex[1], ey[1], ez[1]), (ex[2], ey[2], ez[2]))
    trace = m[0][0] + m[1][1] + m[2][2]
    if trace > 0:
        s = math.sqrt(trace + 1.0) * 2
        q = (0.25 * s, (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s)
    elif m[0][0] > m[1][1] and m[0][0] > m[2][2]:
        s = math.sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2
        q = ((m[2][1] - m[1][2]) / s, 0.25 * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s)
    elif m[1][1] > m[2][2]:
        s = math.sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2
        q = ((m[0][2] - m[2][0]) / s, (m[0][1] + m[1][0]) / s, 0.25 * s, (m[1][2] + m[2][1]) / s)
    else:
        s = math.sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2
        q = ((m[1][0] - m[0][1]) / s, (m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25 * s)
    if q[0] < 0:
        q = (-q[0], -q[1], -q[2], -q[3])
    return tuple(tidy(c) for c in q)


def along(z_axis):
    """Some right-handed frame whose local Z is `z_axis` (for round parts)."""
    helper = X if abs(dot(z_axis, X)) < 0.9 else Y
    ex = cross(helper, z_axis)
    n = math.sqrt(dot(ex, ex))
    ex = mul(ex, 1.0 / n)
    return ex, cross(z_axis, ex)


def pose(origin, ex=X, ey=Y):
    return {"origin": [tidy(c) for c in origin], "orientation_wxyz": list(quat(ex, ey))}


IDENTITY = pose((0.0, 0.0, 0.0))


def q_mul(a, b):
    return (a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
            a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
            a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
            a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0])


def q_rotate(q, v):
    w = q_mul(q_mul(q, (0.0, v[0], v[1], v[2])), (q[0], -q[1], -q[2], -q[3]))
    return (w[1], w[2], w[3])


def to_local(parent, child):
    """The pose of `child` (a world pose) as seen from `parent` (a world pose)."""
    back = (parent["orientation_wxyz"][0], -parent["orientation_wxyz"][1],
            -parent["orientation_wxyz"][2], -parent["orientation_wxyz"][3])
    offset = [child["origin"][i] - parent["origin"][i] for i in range(3)]
    q = q_mul(back, tuple(child["orientation_wxyz"]))
    n = math.sqrt(sum(c * c for c in q))
    q = tuple(c / n for c in q)
    if q[0] < 0:
        q = tuple(-c for c in q)
    return {"origin": [tidy(c) for c in q_rotate(back, offset)],
            "orientation_wxyz": [tidy(c) for c in q]}


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def attribute(key, label, text="", number=None, unit=""):
    return {"key": key, "label": label, "text": text,
            "number": 0.0 if number is None else float(number), "unit": unit,
            "has_number": number is not None}


# --- vendor CAD frames, measured from the STEP files -------------------------
# Screws: local Z is the axis, the head is at +Z. Socket heads are placed by
# the seat under the head; the bracket screw is a flat (countersunk) head and
# is placed with the top of its head flush with the bracket.
UNDER_HEAD = {"91292A115": 6.5, "92855A309": 3.0}
FLAT_HEAD_TOP = 2.5      # 5969N25: top of the head above the file's origin
FLAT_REACH = 5.12        # 5969N25: overall length, head included
INSERT_TOP = 2.584       # 94180A331: flush end above the origin, along +Z
BUMPER_HALF = 4.366      # 9540K702: mounting face at -Y, foot face at +Y
BUMPER_SEAT = -0.40      # where the screw head sits, in the bumper's Y
BUTTON_SEAT = 13.0       # 16 mm button: underside of the bezel, along +Z
BRACKET_HALF = 6.0       # 5969N42: both legs are the -X and -Y walls, 12 x 12
BRACKET_WALL = 2.0
NUT_DEPTH = 1.5          # 5969N21 sits this far under the rail face, in the slot
PANEL = (255.0, 13.5, 128.0)             # 2278: LED face at -Y, boss tops at Y = 0
PANEL_BOSS = (112.5, 49.0)               # M3 bosses used, from the panel centre
SURFACE_BRACKET = (40.0, 10.0, 2.0)      # 5969N36: holes at X = +/-5, +/-15
PORTAL_SOCKET = (57.15, 22.225, 12.21)   # 5778: HUB75 socket centre and top
HUB75_FROM_EDGE = 20.0   # assumed: the header is not in the panel's CAD
HUB75_SOCKET_DEPTH = 7.5 # assumed: socket top this far below the boss tops

# --- the light-engine stack the part does not carry --------------------------
GAP_DIFFUSER_TO_LED = 9.5
RAIL = 10.0
UPRIGHT_LENGTH = 291.7
STANDOFF = 25.0
WASHER = 0.5
SEAL_OFFSET_X = 33.0     # 2P seal centre, beside the button


def load_part_table(part_check):
    path = os.path.join(HERE, PART)
    out = subprocess.run([part_check, path, "--json"], check=True, capture_output=True, text=True)
    table = json.loads(out.stdout)
    return {f["name"]: f for f in table["features"]}, table


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--part-check", default=os.path.join(REPO, "build", "part_check"))
    parser.add_argument("--check", action="store_true",
                        help="compare with the files on disk instead of writing them")
    args = parser.parse_args()

    if not os.path.exists(args.part_check):
        sys.exit("build/part_check is missing: cmake --build build --target part_check")
    features, _ = load_part_table(args.part_check)
    with open(os.path.join(HERE, "sourcing.json"), encoding="utf-8") as handle:
        sourcing = {entry["part_number"]: entry for entry in json.load(handle)}

    def body(name):
        return features[name]["extent"]["min"], features[name]["extent"]["max"]

    def holes(name):
        return [tuple(h["center"]) for h in features[name]["holes"]]

    # --- envelope, read from the part -------------------------------------
    bottom_lo, bottom_hi = body("BOTTOM PLATE")
    top_lo, top_hi = body("TOP PLATE")
    left_lo, left_hi = body("LEFT PLATE")
    right_lo, right_hi = body("RIGHT PLATE")
    diffuser_lo, diffuser_hi = body("DIFFUSER")
    box = top_hi[2]
    plate = bottom_hi[2]
    centre = bottom_hi[0] / 2.0
    floor, ceiling = bottom_hi[2], top_lo[2]           # inner faces
    wall_left, wall_right = left_hi[0], right_lo[0]
    diffuser_back = diffuser_hi[1]

    led_face = diffuser_back + GAP_DIFFUSER_TO_LED
    boss_plane = led_face + PANEL[1]                   # back of the panel bosses
    upright_front = boss_plane + SURFACE_BRACKET[2]
    upright_y = upright_front + RAIL / 2.0
    upright_back = upright_front + RAIL
    if abs(diffuser_back + STANDOFF - upright_front) > 1e-6:
        sys.exit("the 25 mm standoff no longer spans diffuser to upright: %.3f" %
                 (upright_front - diffuser_back))

    part_sha = sha256(os.path.join(HERE, PART))
    cad_rows = []          # for CAD-SOURCES.md
    definitions = []
    instances = []
    mates = []
    collections = []
    next_id = [1]

    def new_id():
        next_id[0] += 1
        return next_id[0] - 1

    def collection(name, role, visible=True):
        item = {"id": new_id(), "parent": 0, "name": name, "semantic_role": role,
                "visible": visible, "locked": False}
        collections.append(item)
        return item["id"]

    shell = collection("SHELL", "enclosure")
    engine = collection("LIGHT ENGINE", "lighting")
    control = collection("CONTROL", "control")
    off_object = collection("OFF THE OBJECT", "power", visible=False)

    def supplier_block(sku, supplier):
        entry = sourcing[sku]
        return entry, {
            "supplier": supplier, "sku": sku, "manufacturer": "", "manufacturer_part_no": "",
            "product_url": entry["url"], "cad_url": entry.get("cad_url") or "",
            "catalog_revision": "",
            "provenance": "Product page read %s; nothing was ordered." % entry["price_observed_utc"],
            "last_verified_utc": entry["price_observed_utc"], "verified": bool(entry["verified"])}

    def price_block(entry, supplier, sku, unit_price=None, availability=None):
        pack = float(entry.get("pack_quantity") or 1)
        if unit_price is None:
            unit_price = entry["unit_price_usd"] / pack
        if availability is None:
            availability = ("%s at $%.2f" % (entry["price_basis"], entry["unit_price_usd"])
                            if pack > 1 else entry["price_basis"])
        return [{"supplier": supplier, "sku": sku, "unit_price": round(unit_price, 6),
                 "currency": "USD", "minimum_quantity": pack, "availability": availability,
                 "captured_at_utc": entry["price_observed_utc"], "source_url": entry["url"]}]

    def geometry_file(relative, exact, source, part_number, supplier):
        path = os.path.join(HERE, relative)
        if not os.path.exists(path):
            sys.exit("missing CAD file %s (see %s)" % (relative, SOURCES))
        digest = sha256(path)
        cad_rows.append((supplier, part_number, relative, digest, source))
        return {"uri": relative, "format": "step", "sha256": digest, "exact_cad": exact}

    def define(key, name, kind, material, *, category, supplier_part=None, geometry=None,
               attributes=(), ports=(), prices=(), purchasable=True, overrides=(), tags=()):
        definitions.append({
            "key": key, "name": name, "kind": kind, "category_path": list(category),
            "tags": list(tags),
            "supplier_part": supplier_part or {
                "supplier": "", "sku": "", "manufacturer": "", "manufacturer_part_no": "",
                "product_url": "", "cad_url": "", "catalog_revision": "", "provenance": "",
                "last_verified_utc": "", "verified": False},
            "geometry": geometry or {"uri": "", "format": "", "sha256": "", "exact_cad": False},
            "attributes": list(attributes), "ports": list(ports), "pins": [],
            "materials": {"default_preset": material,
                          "solid_overrides": [{"source_solid": s, "preset": p} for s, p in overrides]},
            "purchase_unit": "each", "mass_kg": 0.0, "purchasable": purchasable,
            "prices": list(prices)})
        return key

    def port(key, label, kind, origin, axis=Z, *, thread="", diameter=0.0, gender="neutral",
             interface=""):
        ex, ey = along(axis)
        return {"key": key, "label": label, "kind": kind, "local_pose": pose(origin, ex, ey),
                "interface_key": interface, "gender": gender, "thread": thread,
                "diameter_mm": diameter}

    # Every pose below is written in world coordinates, where the design is
    # easy to read; `carry` records what carries what, and the poses are made
    # local to their parent when the document is assembled.
    world_of = {}
    carried_by = {}

    def place(definition, name, where, group, *, in_bom=True, cut=0.0, configuration=()):
        item = {"id": new_id(), "definition_key": definition, "parent_instance": 0,
                "collection": group, "pose": where, "name": name,
                "configuration": list(configuration), "quantity": 1.0, "cut_length_mm": cut,
                "enabled": True, "include_in_bom": in_bom}
        instances.append(item)
        world_of[item["id"]] = where
        return item["id"]

    def carry(parent, *children):
        for child in children:
            carried_by[child] = parent
        return children[0]

    def mate(name, kind, a, a_port, b, b_port):
        mates.append({"id": new_id(), "name": name, "kind": kind,
                      "a": {"instance": a, "port": a_port}, "b": {"instance": b, "port": b_port},
                      "offset_mm": 0.0, "angle_deg": 0.0, "flip": False, "seated": True})

    # --- custom parts: geometry and hole ports come from the part ----------
    M3_BLIND = ("M3 x 0.5 blind from the inner face: tap drill 2.5 x 5.0 deep, thread 4.0 deep "
                "minimum (the brackets' own screws reach 3.1 mm).")
    PLATE_RULES = (
        "Stock: 6061-T651 aluminium plate, 1/4 in (6.35 mm), mill finish, bought oversize "
        "and trimmed. Cut square, no mitres: the box is four butt joints. Mill all four "
        "edges to finished size, +/-0.1 mm, square within 0.1 mm over 300 mm. Break every "
        "edge 0.3 mm x 45 deg (a chamfer, not a radius). Keep both faces as rolled: no "
        "brushing, blasting or anodising; leave the protective film on until assembly. "
        "All holes are made from the inner face and none breaks through, so the outside "
        "shows no fastener. Hole position +/-0.1 mm. Measure the stock thickness before "
        "cutting: it may be up to 0.38 mm off nominal and the side plates' height sets "
        "the 304.8 mm overall height. ")
    stock_entry, stock_supplier = supplier_block("89015K324", "mcmaster")
    stock_supplier["cad_url"] = ""   # per-order size: the vendor CAD is not the part
    stock_area = 13.0 * 13.0
    stock_price = price_block(
        stock_entry, "mcmaster", "89015K324", unit_price=stock_area * stock_entry["unit_price_usd"],
        availability="made to order; smallest piece 13 x 13 in at $%.2f per sq in, computed "
                     "(the page shows no piece total)" % stock_entry["unit_price_usd"])

    def hole_ports(feature_names):
        out = []
        for feature_name in feature_names:
            feature = features[feature_name]
            # Out of the material: against the cut.
            outward = tuple(feature["normal"])
            if not feature["through"] and feature["distance"] > 0:
                outward = neg(outward)
            for hole in feature["holes"]:
                diameter = hole["diameter"]
                tapped = "TAP DRILL" in feature_name
                kind = "threaded_hole" if tapped else ("axis" if "DOWEL" in feature_name else "generic")
                out.append(port("F%d-%s" % (feature["id"], hole["label"]),
                                "%s %s" % (feature_name, hole["label"]), kind,
                                tuple(hole["center"]), outward,
                                thread="M3x0.5" if tapped else "", diameter=diameter,
                                gender="female"))
        return out

    def port_at(definition_key, point, tolerance=0.02):
        for item in definitions:
            if item["key"] != definition_key:
                continue
            for candidate in item["ports"]:
                origin = candidate["local_pose"]["origin"]
                if all(abs(origin[i] - point[i]) <= tolerance for i in range(3)):
                    return candidate["key"]
        sys.exit("no hole port of %s at (%.3f, %.3f, %.3f)" % ((definition_key,) + tuple(point)))

    def plate_definition(key, name, feature, hole_features, strategy, extra=()):
        lo, hi = body(feature)
        size = sorted((hi[i] - lo[i] for i in range(3)), reverse=True)
        return define(
            "2p/box-light/" + key, name, "custom", "ALUMINUM",
            category=("2P box light", "shell"), supplier_part=dict(stock_supplier),
            geometry={"uri": "%s#F%d" % (PART, features[feature]["id"]), "format": "carbon-part",
                      "sha256": part_sha, "exact_cad": False},
            attributes=[
                attribute("material", "Material", "6061-T651 aluminium plate, mill finish"),
                attribute("thickness", "Thickness", number=size[2], unit="mm"),
                attribute("finished_size", "Finished size",
                          "%.2f x %.2f x %.2f mm" % (size[0], size[1], size[2])),
                attribute("manufacturing_strategy", "Manufacturing", PLATE_RULES + strategy),
                attribute("cad_source_url", "Model source",
                          "%s, feature F%d and the features cut into it (native Carbon part, "
                          "this folder)" % (PART, features[feature]["id"])),
                attribute("stock_note", "Stock",
                          "McMaster 89015K324 is the only 1/4 in 6061-T651 sheet found there "
                          "that is guaranteed larger than 12.000 in; the 12 x 12 in stock "
                          "piece 89155K242 ($51.36) may arrive as small as 303.2 mm."),
            ] + list(extra),
            ports=hole_ports(hole_features), prices=stock_price, tags=("made-to-drawing",))

    button_hole = holes("BUTTON HOLE")[0]
    seal = (button_hole[0] + SEAL_OFFSET_X, button_hole[1])
    bottom_def = plate_definition(
        "bottom-plate", "BOTTOM PLATE", "BOTTOM PLATE",
        ("BOTTOM M3 TAP DRILL", "BOTTOM DOWEL SLIP HOLES", "FOOT M3 TAP DRILL"),
        M3_BLIND + " 8 on the inner face for the corner brackets, 4 on the underside for the "
        "feet (thread these 4.5 deep). 4 dowel slip holes dia 2.05 x 4.0 deep on the inner face.")
    left_def = plate_definition(
        "left-plate", "LEFT PLATE", "LEFT PLATE",
        ("LEFT M3 TAP DRILL", "LEFT TOP EDGE DOWEL", "LEFT BOTTOM EDGE DOWEL"),
        M3_BLIND + " 6 on the inner face. 2 dowel press holes dia 2.00 x 4.5 deep in the top "
        "edge and 2 in the bottom edge, on the mid-thickness line.")
    right_def = plate_definition(
        "right-plate", "RIGHT PLATE", "RIGHT PLATE",
        ("RIGHT M3 TAP DRILL", "RIGHT TOP EDGE DOWEL", "RIGHT BOTTOM EDGE DOWEL"),
        M3_BLIND + " 6 on the inner face. 2 dowel press holes dia 2.00 x 4.5 deep in the top "
        "edge and 2 in the bottom edge, on the mid-thickness line. Mirror image of the left plate.")
    top_def = plate_definition(
        "top-plate", "TOP PLATE", "TOP PLATE",
        ("TOP M3 TAP DRILL", "TOP DOWEL SLIP HOLES", "BUTTON HOLE", "BUTTON RECESS"),
        M3_BLIND + " 8 on the inner face. 4 dowel slip holes dia 2.05 x 4.0 deep on the inner "
        "face. One through hole dia 16.2 for the push button, with a dia 22 x 3.35 deep "
        "counterbore from the inner face so 3.0 mm of plate is left for the button's nut. "
        "This is the only hole that shows outside.",
        extra=[attribute(
            "marking", "Marking",
            "2P seal on the outer face, centre x %.1f y %.1f (beside the button, on its "
            "centre line), matte, not red. Artwork, size and process are not decided: "
            "assumed 12 mm high, tone-on-tone print or laser mark." % seal)])

    insert_holes = holes("DIFFUSER INSERT HOLES")
    diffuser_size = [diffuser_hi[i] - diffuser_lo[i] for i in range(3)]
    diffuser_def = define(
        "2p/box-light/diffuser", "DIFFUSER", "custom", "WIRE WHITE",
        category=("2P box light", "light engine"),
        geometry={"uri": "%s#F%d" % (PART, features["DIFFUSER"]["id"]), "format": "carbon-part",
                  "sha256": part_sha, "exact_cad": False},
        attributes=[
            attribute("material", "Material",
                      "White light-diffusing cast acrylic (opal / milky white), 1/4 in (6.35 mm)"),
            attribute("finished_size", "Finished size", "%.2f x %.2f x %.2f mm" %
                      (diffuser_size[0], diffuser_size[2], diffuser_size[1])),
            attribute("manufacturing_strategy", "Manufacturing",
                      "Cut square to size +/-0.2 mm (3.0 mm reveal to the shell all round). "
                      "Both faces matte (sanded or bead-blasted evenly, or bought satin both "
                      "sides); all four edges polished. Six holes in the back face for M3 "
                      "brass heat-set inserts 94180A331: dia 5.0 x 4.6 deep, top half tapered "
                      "8 deg as the insert's page asks; press the inserts in hot, flush. "
                      "Nothing breaks through to the front face."),
            attribute("cad_source_url", "Model source",
                      "%s, features F%d and F%d (native Carbon part, this folder)" %
                      (PART, features["DIFFUSER"]["id"], features["DIFFUSER INSERT HOLES"]["id"])),
            attribute("sourcing_note", "Sourcing",
                      "No supplier yet. McMaster lists no translucent white or light-diffusing "
                      "acrylic sheet (its white cast acrylic 8505K754 is opaque). Needs a "
                      "plastics supplier's quote; light transmission to be chosen on a sample "
                      "in front of the lit panels."),
        ],
        ports=hole_ports(("DIFFUSER INSERT HOLES",)), purchasable=False,
        tags=("made-to-drawing", "quote-required"))

    group_def = define("2p/box-light/group", "GROUP", "assembly", "DEFAULT",
                       category=("2P box light",), purchasable=False)
    shell_group = place(group_def, "SHELL", IDENTITY, shell, in_bom=False)
    engine_group = place(group_def, "LIGHT ENGINE", IDENTITY, engine, in_bom=False)
    bottom = carry(shell_group, place(bottom_def, "BOTTOM PLATE", IDENTITY, shell))
    left = carry(shell_group, place(left_def, "LEFT PLATE", IDENTITY, shell))
    right = carry(shell_group, place(right_def, "RIGHT PLATE", IDENTITY, shell))
    top = carry(shell_group, place(top_def, "TOP PLATE", IDENTITY, shell))
    diffuser = carry(engine_group, place(diffuser_def, "DIFFUSER", IDENTITY, engine))

    # --- purchased parts ------------------------------------------------------
    def mcmaster(sku, name, kind, material, cad_prefix, *, category, attributes=(), ports=(),
                 key=None, overrides=()):
        entry, block = supplier_block(sku, "mcmaster")
        folder = os.path.join(HERE, "cad", "mcmaster")
        matches = sorted(f for f in os.listdir(folder) if f.startswith(cad_prefix))
        if len(matches) != 1:
            sys.exit("expected one CAD file starting with %s, found %d" % (cad_prefix, len(matches)))
        return define(
            key or "mcmaster/" + sku, name, kind, material, category=category, supplier_part=block,
            geometry=geometry_file("cad/mcmaster/" + matches[0], True, entry["cad_url"], sku,
                                   "McMaster-Carr"),
            attributes=list(attributes), ports=list(ports),
            prices=price_block(entry, "mcmaster", sku), overrides=overrides)

    def screw_ports(sku):
        return [port("thread", "Seat under the head", "fastener", (0.0, 0.0, UNDER_HEAD[sku]),
                     neg(Z), thread="M3x0.5", diameter=3.0, gender="male")]

    COUNTERSINK_NOTE = attribute(
        "countersink_note", "Screw seats",
        "The supplied screws are flat (countersunk) head and are drawn flush with the "
        "bracket. McMaster's CAD shows plain dia 3.5 holes without the countersink: look "
        "at a bracket in hand before relying on flush heads.")

    hardware = ("2P box light", "hardware")
    corner_def = mcmaster(
        "5969N42", "CORNER BRACKET 12 x 12 x 10, M3", "connector", "STEEL 304", "5969N42",
        category=hardware,
        attributes=[attribute("material", "Material", "Zinc alloy, silver"),
                    attribute("includes", "Supplied with",
                              "2 slot nuts and 2 M3 x 5 flat head screws each. Here both "
                              "screws go into tapped holes; the nuts are spare except on "
                              "the four upright brackets."),
                    COUNTERSINK_NOTE],
        ports=[port("leg-x", "Hole in the -X leg", "generic", (-BRACKET_HALF + 1.0, 0.0, 0.0), neg(X),
                    diameter=3.5),
               port("leg-y", "Hole in the -Y leg", "generic", (0.0, -BRACKET_HALF + 1.0, 0.0), neg(Y),
                    diameter=3.5)])
    surface_def = mcmaster(
        "5969N36", "EXTENDED SURFACE BRACKET 40 x 10 x 2, M3", "connector", "STEEL 304", "5969N36",
        category=hardware,
        attributes=[attribute("material", "Material", "Zinc alloy, silver"),
                    attribute("includes", "Supplied with",
                              "4 slot nuts and 4 M3 x 5 flat head screws each; two of each "
                              "are used per bracket."),
                    COUNTERSINK_NOTE],
        ports=[port("hole%+d" % x, "Hole at X %+d" % x, "generic", (float(x), 0.0, 0.0), Z,
                    diameter=3.5) for x in (-15, -5, 5, 15)])
    flat_screw_def = mcmaster(
        "5969N25", "BRACKET SCREW M3 x 5, FLAT HEAD (WITH BRACKET)", "fastener", "STEEL 304",
        "5969N25", category=hardware,
        ports=[port("thread", "Under the head", "fastener", (0.0, 0.0, 0.8), neg(Z),
                    thread="M3x0.5", diameter=3.0, gender="male")],
        attributes=[attribute("material", "Material", "Zinc-plated steel, hex drive"),
                    attribute("reach", "Reach",
                              "5.1 mm overall: through the 2 mm bracket it reaches 3.1 mm "
                              "into a tapped hole or a slot nut.")])
    slot_nut_def = mcmaster(
        "5969N21", "SLOT NUT M3, SELF-ALIGNING (WITH BRACKET)", "fastener", "STEEL 304", "5969N21",
        category=hardware,
        attributes=[attribute("material", "Material", "17-4 PH stainless steel; end feed only: "
                              "slide it into the rail before the rail ends are closed")],
        ports=[port("thread", "Thread", "threaded_hole", (0.0, 0.0, 0.0), Y, thread="M3x0.5",
                    diameter=3.0, gender="female")])
    m3x16_def = mcmaster(
        "91292A115", "SOCKET HEAD SCREW M3 x 16, 18-8", "fastener", "STEEL 304", "91292A115",
        category=hardware, ports=screw_ports("91292A115"),
        attributes=[attribute("material", "Material", "18-8 stainless steel, 2.5 mm hex key")])
    washer_def = mcmaster(
        "93475A210", "WASHER M3, 18-8", "fastener", "STEEL 304", "93475A210", category=hardware,
        ports=[port("bore", "Bore", "axis", (0.0, 0.0, 0.0), Z, diameter=3.2)])
    set_screw_def = mcmaster(
        "92015A105", "SET SCREW M3 x 8, CUP POINT, 18-8", "fastener", "STEEL 304", "92015A105",
        category=hardware,
        ports=[port("thread", "Thread", "fastener", (0.0, 0.0, 0.0), Z, thread="M3x0.5",
                    diameter=3.0, gender="male")])
    standoff_def = mcmaster(
        "95947A018", "HEX STANDOFF M3 x 25, FEMALE-FEMALE, ALUMINIUM", "connector", "ALUMINUM",
        "95947A018", category=hardware,
        attributes=[attribute("hex", "Hex across flats", number=4.5, unit="mm")],
        ports=[port("end-a", "End towards -X", "threaded_hole", (-STANDOFF / 2.0, 0.0, 0.0), neg(X),
                    thread="M3x0.5", diameter=3.0, gender="female"),
               port("end-b", "End towards +X", "threaded_hole", (STANDOFF / 2.0, 0.0, 0.0), X,
                    thread="M3x0.5", diameter=3.0, gender="female")])
    insert_def = mcmaster(
        "94180A331", "HEAT-SET INSERT M3, BRASS, TAPERED", "fastener", "BRASS", "94180A331",
        category=hardware,
        attributes=[attribute("install", "Installation",
                              "Hole dia 5.0 (page: up to 0.199 in), top half tapered 8 deg; "
                              "minimum material 4.57 mm. The page says 'for plastic' and does "
                              "not name acrylic: try one on an offcut first.")],
        ports=[port("thread", "Thread", "threaded_hole", (0.0, 0.0, INSERT_TOP), Z,
                    thread="M3x0.5", diameter=3.0, gender="female"),
               port("body", "Flush end", "generic", (0.0, 0.0, INSERT_TOP), Z, diameter=5.0)])
    dowel_def = mcmaster(
        "91585A214", "DOWEL PIN 2 x 8, 18-8", "fastener", "STEEL 304", "91585A214",
        category=hardware,
        ports=[port("pin", "Axis", "axis", (0.0, 0.0, 0.0), X, diameter=2.0, gender="male")])
    bumper_def = mcmaster(
        "9540K702", "RUBBER BUMPER 1/2 in x 11/32 in, RECESSED", "purchased", "WIRE BLACK",
        "9540K702", category=hardware,
        attributes=[attribute("material", "Material",
                              "Black SBR, 70A, embedded steel washer. Not non-marking; the "
                              "non-marking version is 9540K51.")],
        ports=[port("mount", "Mounting face", "generic", (0.0, -BUMPER_HALF, 0.0), neg(Y)),
               port("seat", "Screw seat", "generic", (0.0, BUMPER_SEAT, 0.0), Y, diameter=3.2)],
        overrides=[(0, "STEEL 304")])
    foot_screw_def = mcmaster(
        "92855A309", "LOW-PROFILE SOCKET SCREW M3 x 8, 18-8", "fastener", "STEEL 304", "92855A309",
        category=hardware, ports=screw_ports("92855A309"),
        attributes=[attribute("material", "Material", "18-8 stainless steel, 2 mm hex key")])

    rail_entry, rail_supplier = supplier_block("5969N14", "mcmaster")
    derived = "cad/derived/5969N14-upright-291.7.step"
    if not os.path.exists(os.path.join(HERE, derived)):
        sys.exit("missing %s: run freecadcmd derive_upright.py in this folder" % derived)
    upright_def = define(
        "mcmaster/5969N14/upright-291.7", "UPRIGHT: 10 mm RAIL CUT TO 291.7, 3 CROSS HOLES",
        "profile", "ALUMINUM", category=("2P box light", "light engine"),
        supplier_part=rail_supplier,
        geometry=geometry_file(derived, True, "derive_upright.py from the 5969N14 vendor STEP",
                               "5969N14 (cut)", "derived"),
        attributes=[
            attribute("material", "Material", "6063-T5 aluminium, clear anodised, four slots"),
            attribute("manufacturing_strategy", "Manufacturing",
                      "Bought 304.8 mm long. Cut both ends square to 291.7 mm, +0 / -0.3. "
                      "Drill 3 x dia 3.2 through, front slot to back slot on the slot centre "
                      "line, at 45.85, 145.85 and 245.85 mm from one end. Deburr; the cut "
                      "ends stay bare. Feed the slot nuts in before the ends are closed off."),
            attribute("derived_geometry", "Geometry",
                      "%s is written by derive_upright.py from McMaster's STEP of the rail "
                      "as sold; the cut and the holes are the only changes." % derived),
        ],
        ports=[port("cross%+d" % x, "Cross hole at X %+d" % x, "axis", (float(x), 0.0, 0.0), Y,
                    diameter=3.2) for x in (-100, 0, 100)],
        prices=price_block(rail_entry, "mcmaster", "5969N14"), tags=("cut-to-length",))
    cad_rows.append(("McMaster-Carr", "5969N14", "cad/mcmaster/5969N14_Miniature T-Slotted Framing.STEP",
                     sha256(os.path.join(HERE, "cad", "mcmaster",
                                         "5969N14_Miniature T-Slotted Framing.STEP")),
                     rail_entry["cad_url"]))

    def adafruit(sku, name, kind, material, cad_path, *, attributes=(), ports=(), overrides=(),
                 category=("2P box light", "electronics")):
        entry, block = supplier_block(sku, "adafruit")
        geometry = None
        if cad_path:
            url = ("https://raw.githubusercontent.com/adafruit/Adafruit_CAD_Parts/main/" +
                   quote(cad_path))
            block["cad_url"] = url
            geometry = geometry_file("cad/adafruit/" + os.path.basename(cad_path), True, url, sku,
                                     "Adafruit (Adafruit_CAD_Parts, MIT)")
        return define("adafruit/" + sku, name, kind, material, category=category,
                      supplier_part=block, geometry=geometry, attributes=list(attributes),
                      ports=list(ports), prices=price_block(entry, "adafruit", sku),
                      overrides=overrides)

    boss_ports = [port("boss%+d%+d" % (sx, sz), "M3 boss, X %+.1f Z %+.1f" % (sx * PANEL_BOSS[0], sz * PANEL_BOSS[1]),
                       "threaded_hole", (sx * PANEL_BOSS[0], 0.0, sz * PANEL_BOSS[1]), Y,
                       thread="M3x0.5", diameter=3.0, gender="female")
                  for sx in (-1, 1) for sz in (-1, 1)]
    panel_def = adafruit(
        "2278", "RGB LED MATRIX 64 x 32, 4 mm PITCH", "electrical", "ANODIZED",
        "2278 RGB Matrix 4mm/2278 RGB Matrix 4mm.step",
        attributes=[
            attribute("size_note", "Size",
                      "Adafruit's CAD is 255 x 128 x 13.5 mm; the product page says "
                      "255 x 127 x 15 mm and warns that batches vary. Measure the panels "
                      "in hand before drilling anything to them."),
            attribute("power_note", "Power",
                      "5 V, up to about 4 A per panel at full white (page). Two panels on "
                      "one 3 A supply need a firmware brightness cap: NOT verified."),
            attribute("stock_note", "Stock", "Out of stock at Adafruit when the page was read."),
        ], ports=boss_ports)
    portal_def = adafruit(
        "5778", "MATRIX PORTAL S3 CONTROLLER", "electrical", "ANODIZED",
        "5778 Matrix Portal S3/5778 Matrix Portal S3.step",
        attributes=[attribute(
            "pose_note", "Position",
            "Plugs onto the lower panel's HUB75 input. That header is not in the panel's "
            "CAD, so the position shown is an assumption (%.0f mm from the panel edge, at "
            "mid height) until a panel is measured." % HUB75_FROM_EDGE)],
        ports=[port("hub75", "HUB75 socket", "generic", PORTAL_SOCKET, Z)])
    button_def = adafruit(
        "1439", "PUSH BUTTON 16 mm, RED, MOMENTARY, ILLUMINATED", "electrical", "WIRE BLACK",
        "1145 16mm button/1445 16mm button.step",
        attributes=[attribute(
            "fit_note", "Fit",
            "The only red thing on the object. Adafruit's CAD is its generic 16 mm button; "
            "the page gives neither the panel cut-out nor the maximum panel thickness, so "
            "the dia 16.2 hole and the 3.0 mm left by the counterbore are NOT verified.")],
        ports=[port("panel", "Seat under the bezel", "generic", (0.0, 0.0, BUTTON_SEAT), neg(Z),
                    diameter=16.0)],
        overrides=[(1, "WIRE RED"), (2, "WIRE RED")], category=("2P box light", "control"))
    supply_def = adafruit(
        "4298", "USB-C POWER SUPPLY 5.1 V 3 A", "electrical", "WIRE BLACK", None,
        attributes=[attribute(
            "role", "Role",
            "Mains stays off the object: this wall supply feeds the controller's USB-C "
            "port. 15.3 W is less than two panels can draw; see the panel's power note.")],
        category=("2P box light", "power"))

    # --- the shell: brackets, screws, dowels, feet ----------------------------
    seam_xs = (wall_left + BRACKET_HALF, wall_right - BRACKET_HALF)

    SUPPLIED = [attribute("supplied_with", "Supplied with", "its bracket; not a separate purchase")]

    def flat_screw(name, flush_point, head_dir, group):
        """A bracket's own screw, head flush at `flush_point`, pointing against head_dir."""
        ex, ey = along(head_dir)
        return place(flat_screw_def, name,
                     pose(add(flush_point, mul(head_dir, -FLAT_HEAD_TOP)), ex, ey), group,
                     in_bom=False, configuration=SUPPLIED)

    def bracket_screw(name, flush_point, head_dir, group, hole_instance, hole_definition,
                      hole_point, what):
        screw = flat_screw(name, flush_point, head_dir, group)
        mate("%s: %s" % (name, what), "fastened", screw, "thread", hole_instance,
             port_at(hole_definition, hole_point))
        return screw

    def socket_screw(definition, sku, name, seat, head_dir, group, hole_instance, hole_definition,
                     hole_point, what):
        ex, ey = along(head_dir)
        screw = place(definition, name, pose(add(seat, mul(head_dir, -UNDER_HEAD[sku])), ex, ey),
                      group)
        mate("%s: %s" % (name, what), "fastened", screw, "thread", hole_instance,
             port_at(hole_definition, hole_point))
        return screw

    plates_by_side = {-1: (left, left_def, wall_left), 1: (right, right_def, wall_right)}
    plates_by_level = {-1: (bottom, bottom_def, floor), 1: (top, top_def, ceiling)}
    count = 0
    for level in (-1, 1):
        level_instance, level_def, level_face = plates_by_level[level]
        level_name = "BOTTOM" if level < 0 else "TOP"
        for hx, hy, _ in holes("%s M3 TAP DRILL" % level_name):
            if min(abs(hx - x) for x in seam_xs) > 0.02:
                continue   # the two upright holes, placed with the uprights below
            side = -1 if hx < centre else 1
            side_instance, side_def, side_face = plates_by_side[side]
            side_name = "LEFT" if side < 0 else "RIGHT"
            count += 1
            z = level_face - level * BRACKET_HALF
            # Local -X leg on the side plate, local -Y leg on the top / bottom plate.
            ex = mul(X, -float(side))
            ey = mul(Z, -float(level))
            tag = "%s-%s y%.0f" % (level_name, side_name, hy)
            bracket = carry(shell_group,
                            place(corner_def, "SEAM BRACKET " + tag, pose((hx, hy, z), ex, ey), shell))
            carry(bracket,
                  bracket_screw("SCREW %s %s" % (tag, "down" if level < 0 else "up"),
                                (hx, hy, level_face - level * BRACKET_WALL), mul(Z, -float(level)), shell,
                                level_instance, level_def, (hx, hy, level_face),
                                "through the bracket into the %s plate" % level_name.lower()),
                  bracket_screw("SCREW " + tag + " side",
                                (side_face - side * BRACKET_WALL, hy, z), mul(X, -float(side)), shell,
                                side_instance, side_def, (side_face, hy, z),
                                "through the bracket into the %s plate" % side_name.lower()))
    if count != 12:
        sys.exit("expected 12 seam brackets from the part, found %d" % count)

    dowel_count = 0
    for side_name, (side_instance, side_def) in (("LEFT", (left, left_def)), ("RIGHT", (right, right_def))):
        for edge, level in (("BOTTOM", -1), ("TOP", 1)):
            for px, py, pz in holes("%s %s EDGE DOWEL" % (side_name, edge)):
                press = abs(features["%s %s EDGE DOWEL" % (side_name, edge)]["distance"])
                # 8 mm pin: `press` deep in the side plate's edge, the rest in the slip hole.
                middle = pz - level * (press - 4.0)
                dowel = carry(side_instance,
                              place(dowel_def, "DOWEL %s %s y%.1f" % (side_name, edge, py),
                                    pose((px, py, middle), Z, Y), shell))
                mate("DOWEL %s %s y%.1f: pressed into the side plate's edge" % (side_name, edge, py),
                     "insert", dowel, "pin", side_instance, port_at(side_def, (px, py, pz)))
                level_instance, level_def, _ = plates_by_level[level]
                mate("DOWEL %s %s y%.1f: slip fit in the %s plate" % (side_name, edge, py, edge.lower()),
                     "insert", dowel, "pin", level_instance, port_at(level_def, (px, py, pz)))
                dowel_count += 1
    if dowel_count != 8:
        sys.exit("expected 8 dowels from the part, found %d" % dowel_count)

    for index, (fx, fy, fz) in enumerate(holes("FOOT M3 TAP DRILL"), 1):
        # Bumper: local +Y is the foot face, so it points down.
        foot = carry(bottom, place(bumper_def, "FOOT %d" % index,
                                   pose((fx, fy, fz - BUMPER_HALF), X, neg(Z)), shell))
        carry(foot, socket_screw(foot_screw_def, "92855A309", "FOOT SCREW %d" % index,
                                 (fx, fy, fz - BUMPER_HALF - BUMPER_SEAT), neg(Z), shell, bottom,
                                 bottom_def, (fx, fy, fz), "through the bumper into the bottom plate"))

    # --- the light engine --------------------------------------------------------
    upright_xs = sorted({h[0] for h in insert_holes})
    if len(upright_xs) != 2:
        sys.exit("the diffuser insert holes no longer sit on two uprights")
    uprights = {}
    for ux in upright_xs:
        side_name = "LEFT" if ux < centre else "RIGHT"
        # Rail along Z; its cross holes (local Y) run front to back.
        uprights[ux] = carry(engine_group,
                             place(upright_def, "UPRIGHT " + side_name,
                                   pose((ux, upright_y, (floor + ceiling) / 2.0), Z, Y), engine,
                                   cut=UPRIGHT_LENGTH))

    def slot_pair(name, flush_point, head_dir, nut_centre, group):
        screw = flat_screw("SLOT SCREW " + name, flush_point, head_dir, group)
        # Nut: long axis (local X) along the slot (Z), thread (local Y) front to back.
        nut = place(slot_nut_def, "SLOT NUT " + name, pose(nut_centre, Z, Y), group,
                    in_bom=False, configuration=SUPPLIED)
        mate("SLOT SCREW %s: through the bracket into the nut in the upright's slot" % name,
             "fastened", screw, "thread", nut, "thread")
        return screw, nut

    for level in (-1, 1):
        level_instance, level_def, level_face = plates_by_level[level]
        level_name = "BOTTOM" if level < 0 else "TOP"
        for hx, hy, _ in holes("%s M3 TAP DRILL" % level_name):
            if min(abs(hx - x) for x in upright_xs) > 0.02:
                continue
            if abs(hy - (upright_back + BRACKET_HALF)) > 0.02:
                sys.exit("upright bracket hole at y %.3f does not meet the upright's back face" % hy)
            side_name = "LEFT" if hx < centre else "RIGHT"
            z = level_face - level * BRACKET_HALF
            tag = "%s %s" % (side_name, level_name)
            # Local -X leg on the upright's back face, local -Y leg on the plate.
            upright = uprights[min(upright_xs, key=lambda x: abs(x - hx))]
            bracket = carry(upright, place(corner_def, "UPRIGHT BRACKET " + tag,
                                           pose((hx, hy, z), Y, mul(Z, -float(level))), engine))
            carry(bracket,
                  bracket_screw("SCREW UPRIGHT " + tag,
                                (hx, hy, level_face - level * BRACKET_WALL), mul(Z, -float(level)), engine,
                                level_instance, level_def, (hx, hy, level_face),
                                "through the bracket into the %s plate" % level_name.lower()),
                  *slot_pair("UPRIGHT " + tag, (hx, upright_back + BRACKET_WALL, z), Y,
                             (hx, upright_back - NUT_DEPTH, z), engine))

    panel_centres = ((floor + ceiling) / 2.0 - PANEL[2] / 2.0, (floor + ceiling) / 2.0 + PANEL[2] / 2.0)
    panels = []
    for index, pz in enumerate(panel_centres):
        panel_name = "LOWER" if index == 0 else "UPPER"
        panel = carry(engine_group, place(panel_def, "LED PANEL " + panel_name,
                                          pose((centre, boss_plane, pz)), engine))
        panels.append(panel)
        for sx in (-1, 1):
            ux = upright_xs[0] if sx < 0 else upright_xs[1]
            for sz in (-1, 1):
                bx, bz = centre + sx * PANEL_BOSS[0], pz + sz * PANEL_BOSS[1]
                if abs(abs(ux - bx) - 20.0) > 0.02:
                    sys.exit("upright and panel boss are no longer two bracket pitches apart")
                tag = "%s %s %s" % (panel_name, "LEFT" if sx < 0 else "RIGHT", "LOW" if sz < 0 else "HIGH")
                # Flat on the boss tops, long axis along X, holes at boss and upright.
                bracket = carry(panel, place(
                    surface_def, "PANEL BRACKET " + tag,
                    pose((bx + sx * 5.0, boss_plane + SURFACE_BRACKET[2] / 2.0, bz), X, neg(Z)), engine))
                screw = carry(bracket, flat_screw("SCREW PANEL " + tag, (bx, upright_front, bz), Y, engine))
                mate("SCREW PANEL %s: through the bracket into the panel's boss" % tag, "fastened",
                     screw, "thread", panel, "boss%+d%+d" % (sx, sz))
                carry(bracket, *slot_pair("PANEL " + tag, (ux, boss_plane, bz), neg(Y),
                                          (ux, upright_front + NUT_DEPTH, bz), engine))

    for hx, hy, hz in insert_holes:
        side_name = "LEFT" if hx < centre else "RIGHT"
        tag = "%s z%.1f" % (side_name, hz)
        upright = uprights[hx]
        cross = "cross%+d" % round(hz - (floor + ceiling) / 2.0)
        ex, ey = along(Y)
        insert = carry(diffuser, place(insert_def, "INSERT " + tag,
                                       pose((hx, hy - INSERT_TOP, hz), ex, ey), engine))
        mate("INSERT %s: heat-set flush in the diffuser's back face" % tag, "insert", insert,
             "body", diffuser, port_at(diffuser_def, (hx, hy, hz)))
        set_screw = carry(insert, place(set_screw_def, "SET SCREW " + tag,
                                        pose((hx, hy, hz), ex, ey), engine))
        mate("SET SCREW %s: half in the insert" % tag, "fastened", set_screw, "thread", insert,
             "thread")
        # Standoff: local X runs front to back.
        standoff = carry(upright, place(standoff_def, "STANDOFF " + tag,
                                        pose((hx, hy + STANDOFF / 2.0, hz), Y, neg(X)), engine))
        mate("SET SCREW %s: half in the standoff" % tag, "fastened", set_screw, "thread", standoff,
             "end-a")
        washer = carry(upright, place(washer_def, "WASHER " + tag,
                                      pose((hx, upright_back + WASHER / 2.0, hz), ex, ey), engine))
        mate("WASHER %s: on the upright's back face" % tag, "concentric", washer, "bore", upright, cross)
        screw = carry(upright, place(
            m3x16_def, "M3x16 " + tag,
            pose((hx, upright_back + WASHER - UNDER_HEAD["91292A115"], hz), ex, ey), engine))
        mate("M3x16 %s: through the upright into the standoff" % tag, "fastened", screw, "thread",
             standoff, "end-b")

    # --- control ----------------------------------------------------------------
    # Controller: socket (local +Z) towards the panel, long side along X.
    socket_top = boss_plane - HUB75_SOCKET_DEPTH
    socket_x = centre + PANEL[0] / 2.0 - HUB75_FROM_EDGE
    carry(panels[0], place(portal_def, "CONTROLLER",
                           pose((socket_x - PORTAL_SOCKET[0], socket_top + PORTAL_SOCKET[2],
                                 panel_centres[0] - PORTAL_SOCKET[1]), X, Z), control))
    carry(top, place(button_def, "PUSH BUTTON",
                     pose((button_hole[0], button_hole[1], box - BUTTON_SEAT)), control))
    place(supply_def, "WALL SUPPLY", IDENTITY, off_object)

    # --- the tree: poses local to what carries each part --------------------------
    by_id = {item["id"]: item for item in instances}
    for child, parent in carried_by.items():
        by_id[child]["parent_instance"] = parent
        by_id[child]["pose"] = to_local(world_of[parent], world_of[child])
    # The light engine comes out through the front for service: a slider along
    # -Y from the diffuser's front face, up to 160 mm.
    by_id[engine_group]["hold"] = {
        "kind": "slider", "origin": [tidy(centre), tidy(diffuser_lo[1]), tidy(centre)],
        "axis": [0.0, -1.0, 0.0], "position": 0.0, "limited": True, "lower": 0.0,
        "upper": 160.0}

    document = {
        "schema": "2photon.rechner/v1", "units": "mm", "next_id": next_id[0],
        "name": "2P BOX LIGHT", "source_uri": "", "catalog_revision": "",
        "definitions": definitions, "collections": collections, "instances": instances,
        "mates": mates, "nets": [], "routes": [], "wires": [], "power_sources": [], "lights": [],
        "joints": [], "tension_cables": [], "procurement": []}
    assembly_text = json.dumps(document, indent=1, ensure_ascii=False) + "\n"

    rows = sorted(set(cad_rows), key=lambda r: (r[0], r[2]))
    lines = [
        "# CAD sources for the 2P box light", "",
        "Written by `build_assembly.py`. The files live in `cad/`, which is not tracked:",
        "McMaster-Carr's CAD is fetched from the product page (the CAD drop-down, 3-D STEP),",
        "Adafruit's from its `Adafruit_CAD_Parts` repository (MIT), and `cad/derived/` is",
        "written by `freecadcmd derive_upright.py`. The assembly records the same hashes and",
        "refuses a file that differs.", "",
        "| From | Part | File | SHA-256 | Source |", "|---|---|---|---|---|"]
    for supplier, part_number, relative, digest, source in rows:
        shown = "<%s>" % source.replace(" ", "%20") if source.startswith("http") else source
        lines.append("| %s | %s | `%s` | `%s` | %s |" % (supplier, part_number, relative, digest, shown))
    sources_text = "\n".join(lines) + "\n"

    stale = False
    for name, text in ((ASSEMBLY, assembly_text), (SOURCES, sources_text)):
        path = os.path.join(HERE, name)
        if args.check:
            current = open(path, encoding="utf-8").read() if os.path.exists(path) else None
            if current != text:
                print("stale: %s" % name)
                stale = True
        else:
            with open(path, "w", encoding="utf-8", newline="\n") as handle:
                handle.write(text)
    if args.check:
        sys.exit(1 if stale else 0)
    print("%s: %d definitions, %d instances, %d mates" %
          (ASSEMBLY, len(definitions), len(instances), len(mates)))


if __name__ == "__main__":
    main()
