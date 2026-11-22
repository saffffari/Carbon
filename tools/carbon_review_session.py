#!/usr/bin/env python3
"""Hands-on review of the real Carbon UI with scripted mouse and keyboard.

Launches ./build/carbon with an isolated settings/recovery path and a private
agent socket, then plays one of the scenarios below through carbon_drive
(pointer moves, clicks, drags, key presses and typed numbers are injected
through the window callbacks), taking a screenshot after each step. Copies of
the screenshots land in --out as NN-step.png so a reviewer can read the
session like a storyboard.

    python3 tools/carbon_review_session.py --scenario select --out /tmp/review
    python3 tools/carbon_review_session.py --scenario rails  --out /tmp/review
    python3 tools/carbon_review_session.py --scenario sketch --out /tmp/review

Requires a display and a Vulkan GPU (the real app renders). Never run it
against your own settings: it always uses its own CARBON_SETTINGS_PATH.
"""
import argparse
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from carbon_drive import Carbon  # noqa: E402

W, H = 1600, 1000  # logical window size for every scenario


class Session:
    def __init__(self, binary, out, model=""):
        self.out = Path(out)
        self.out.mkdir(parents=True, exist_ok=True)
        self.tmp = Path(tempfile.mkdtemp(prefix="carbon-review-"))
        ipc = self.tmp / "ipc"
        ipc.mkdir(mode=0o700)
        self.sock = ipc / "control.sock"
        env = dict(os.environ)
        env.update({
            "CARBON_AGENT_SOCKET": str(self.sock),
            "CARBON_SETTINGS_PATH": str(self.tmp / "settings"),
            "CARBON_RECOVERY_PATH": str(self.tmp / "recovery.bin"),
            "CARBON_WINDOW_SIZE": f"{W}x{H}",
            "CARBON_NO_FOCUS": "1",
        })
        args = [str(binary)] + ([model] if model else [])
        self.log = open(self.out / "carbon.log", "w")
        self.proc = subprocess.Popen(args, env=env, stdout=self.log, stderr=subprocess.STDOUT,
                                     cwd=str(Path(binary).resolve().parent.parent))
        deadline = time.time() + 30
        while not self.sock.exists():
            if self.proc.poll() is not None:
                raise RuntimeError("carbon exited before the socket appeared; see carbon.log")
            if time.time() > deadline:
                raise RuntimeError("socket never appeared")
            time.sleep(0.05)
        self.c = Carbon(str(self.sock))
        time.sleep(0.6)  # first frames, HDRI load
        self.step_no = 0
        self.notes = []

    def shot(self, name, note="", settle=0.45):
        self.step_no += 1
        time.sleep(settle)  # camera easing and previews settle before capture
        path = self.c.screenshot()
        src = Path(path)
        if not src.is_absolute():
            src = Path(self.proc.args[0]).resolve().parent.parent / src
        dst = self.out / f"{self.step_no:02d}-{name}.png"
        shutil.copyfile(src, dst)
        st = self.c.status()
        line = f"{dst.name}: {note} | hint={st.get('hint', '')!r} sel={st.get('selection')} bodies={st.get('bodies')}"
        self.notes.append(line)
        print(line, flush=True)
        return dst

    def close(self):
        try:
            self.proc.send_signal(signal.SIGTERM)
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()
        self.log.close()
        shutil.rmtree(self.tmp, ignore_errors=True)
        (self.out / "notes.txt").write_text("\n".join(self.notes) + "\n")


def scenario_select(s):
    c = s.c
    s.shot("open", "cube.stl opened, nothing selected")
    c.click(850, 470)
    s.shot("click-object", "LMB on the cube body in OBJ mode")
    c.key("tab")
    s.shot("tab-point", "Tab -> POINT mode")
    c.key("tab")
    c.move(850, 470)
    s.shot("tab-edge-hover", "Tab -> EDGE mode, hovering the body")
    c.key("tab")
    c.move(850, 470)
    s.shot("tab-face-hover", "Tab -> FACE mode, hovering a face")
    c.click(850, 470)
    s.shot("face-selected", "LMB selects the face")
    c.key("escape"); c.key("tab")  # back to OBJ
    c.drag(1200, 700, 1000, 600, button=1, steps=16)
    s.shot("orbit", "RMB drag orbits")
    c.move(950, 500)
    for _ in range(3): c.scroll(-1.0)
    s.shot("dolly-out", "scroll dollies out: grid cascade hands minors to majors")
    for _ in range(5): c.scroll(1.0)
    s.shot("dolly-in", "scroll dollies in")
    c.drag(600, 300, 1200, 800, button=0, steps=10)
    s.shot("marquee", "empty-space LMB drag = marquee selection")
    c.key("escape")
    c.key("h")
    s.shot("sidebar-hidden", "H collapses the sidebar")
    c.key("h")
    c.key("f9")
    s.shot("drawer", "F9 opens Materials & lighting")
    c.key("f9")


def scenario_rails(s):
    c = s.c
    s.shot("empty", "empty document: a one-metre bench with the 10/100 mm grid")
    c.key("w")
    s.shot("w-pressed", "W starts RAIL")
    c.click(700, 560)
    s.shot("rail-start", "LMB picks the start point on the grid")
    c.move(1100, 560)
    s.shot("rail-drag", "drag along an axis: rubber preview + live length")
    c.type_text("400"); c.key("enter")
    s.shot("rail-400", "400 + Enter commits; RAIL stays armed for the next one")
    # Second rail from the end of the first (world-targeted click: the END
    # snap makes the new rail branch off the first one), dragged +Y.
    r1 = c.status()["frame"]["rail_records"][0]
    end = [r1["origin"][i] + r1["axis"][i] * r1["length_mm"] for i in range(3)]
    c.world_click(end)
    c.world_move([end[0], end[1] + 300.0, end[2]])
    s.shot("rail2-drag", "second rail from the end of the first, dragging +Y")
    c.type_text("300"); c.key("enter")
    s.shot("rail-300", "300 + Enter: two rails, one open joint, hint leads with ENTER SEATS BRACKET")
    c.key("enter")
    s.shot("enter-bracket", "bare Enter in the run seats the angle bracket; RAIL still armed")
    c.key("escape")
    s.shot("esc", "Escape ends the rail run")
    # Connector palette: CAP on both free ends, through the real sidebar button.
    c.click(208, 92)
    s.shot("cap-armed", "sidebar CAP: rail ends show as candidate markers")
    c.world_click(r1["origin"])
    r2 = c.status()["frame"]["rail_records"][1]
    end2 = [r2["origin"][i] + r2["axis"][i] * r2["length_mm"] for i in range(3)]
    c.world_click(end2)
    s.shot("caps", "two caps placed by clicking rail ends; CAP still armed")
    c.key("escape")
    # Select the first rail and tag it SLIDES from the details panel.
    c.call("carbon_select", kind="body", ids=[r1["body"]], expected_revision=c.status()["revision"])
    c.frames(3)
    s.shot("select-rail", "rail selected: one-line summary, FUNCTION segments, sourcing collapsed")
    c.click(1461, 172)
    s.shot("tag-slides", "SLIDES clicked: headline carries the tag")
    c.key("w")
    s.shot("relength-prompt", "W on a selected rail re-enters its length")
    c.type_text("600"); c.key("enter")
    s.shot("relength-600", "600 + Enter re-lengths the rail")
    c.key("escape")
    c.drag(1200, 700, 1050, 620, button=1, steps=14)
    s.shot("orbit", "orbit the frame")


def scenario_gap(s):
    c = s.c
    c.key("w"); c.world_click([0.0, 0.0, 0.0]); c.world_move([600.0, 0.0, 0.0]); c.type_text("600"); c.key("enter")
    c.key("escape")
    c.key("w"); c.world_click([0.0, 300.0, 0.0]); c.world_move([600.0, 300.0, 0.0]); c.type_text("600"); c.key("enter")
    c.key("escape")
    s.shot("two-rails", "two parallel rails 300 mm apart on centers")
    recs = c.status()["frame"]["rail_records"]
    c.call("carbon_select", kind="body", ids=[recs[0]["body"], recs[1]["body"]],
           expected_revision=c.status()["revision"])
    c.frames(3)
    c.key("d", mods=4)  # Alt+D
    s.shot("gap-prompt", "Alt+D reads the clear gap and asks for the new one")
    c.type_text("100"); c.key("enter")
    s.shot("gap-100", "100 + Enter moves the second rail so the clear gap is 100 mm")
    recs = c.status()["frame"]["rail_records"]
    print("rail origins after gap:", [r["origin"] for r in recs])
    c.key("z")
    s.shot("frame-all", "frame all")


def _rail_end(rec):
    return [rec["origin"][i] + rec["axis"][i] * rec["length_mm"] for i in range(3)]


def scenario_cockpit(s):
    """Deployed base for a Fanatec ClubSport DD + CSL Elite V2 sim rig: two
    40x80 side rails 520 mm apart, three 40x40 cross members, braced 40x80
    wheel-deck uprights with a top cross, a two-rail pedal deck tagged
    SLIDES, caps on the open ends. Static deployed state; the stow/fold
    mechanism is not representable yet (see docs)."""
    c = s.c

    def set_profile(key):
        for _ in range(8):
            if c.status()["frame"]["active_profile"] == key: return
            c.call("carbon_command", name="profile", expected_revision=c.status()["revision"])
        raise RuntimeError("profile not in catalog: " + key)

    def rail_from(start, toward, length):
        """W, click the start (world point; snaps when it lands on a rail), drag
        toward a point, type the length, Enter. Leaves RAIL armed."""
        c.world_click(start); c.world_move(toward); c.type_text(str(length)); c.key("enter")

    def seat_all_open():
        for _ in range(6):
            if c.status()["frame"]["open_joints"] == 0: break
            c.key("enter")

    s.shot("bench", "empty bench")
    set_profile("item-8-8040")
    c.key("w")
    rail_from([0.0, 0.0, 0.0], [1300.0, 0.0, 0.0], 1300)
    c.key("escape")
    c.key("w")
    rail_from([0.0, 600.0, 0.0], [1300.0, 600.0, 0.0], 1300)
    c.key("escape")
    s.shot("side-rails", "two 40x80 side rails, 1300 mm")
    recs = c.status()["frame"]["rail_records"]
    c.call("carbon_select", kind="body", ids=[recs[0]["body"], recs[1]["body"]],
           expected_revision=c.status()["revision"])
    c.frames(3)
    c.key("d", mods=4); c.type_text("520"); c.key("enter")
    s.shot("gap-520", "Alt+D 520: clear gap between the side rails is the cross-member length")
    recs = c.status()["frame"]["rail_records"]
    a, b = recs[0], recs[1]
    ya, yb = a["origin"][1], b["origin"][1]
    set_profile("item-8-4040")
    # Cross members: click ON side rail A (face snap sets the branch host, the
    # start seats on A's outer face), drag toward B, 520, Enter, then Enter
    # for each open joint. Front, seat-front, rear.
    c.key("w")
    for x in (120.0, 700.0, 1240.0):
        rail_from([x, ya, 0.0], [x, ya + 300.0, 0.0], 520)
        seat_all_open()
    c.key("escape")
    s.shot("cross-members", "three 40x40 cross members with brackets on every joint")
    # Wheel-deck uprights (40x80, 550) on both side rails at x = 240, braced.
    set_profile("item-8-8040")
    c.key("w")
    for y in (ya, yb):
        rail_from([240.0, y, 0.0], [240.0, y, 400.0], 550)
        seat_all_open()
    c.key("escape")
    ups = [r for r in c.status()["frame"]["rail_records"] if abs(r["axis"][2]) > 0.9]
    set_profile("item-8-4040")
    c.key("w")
    if len(ups) >= 1:
        top = _rail_end(ups[0])
        rail_from(top, [top[0], top[1] + 300.0, top[2]], 520)   # top cross: wheelbase plate goes here
        seat_all_open()
        mid = [ups[0]["origin"][0], ups[0]["origin"][1], ups[0]["origin"][2] + 275.0]
        rail_from(mid, [mid[0], mid[1] + 300.0, mid[2]], 520)   # mid brace for 12 Nm
        seat_all_open()
    c.key("escape")
    s.shot("wheel-deck", "braced 40x80 uprights with the top cross for the wheelbase plate")
    # Pedal deck: two 40x40 rails along X on the front cross member, SLIDES.
    c.key("w")
    for y in (ya + 160.0, ya + 400.0):
        rail_from([120.0, y, 0.0], [600.0, y, 0.0], 420)
    c.key("escape")
    pedal = [r for r in c.status()["frame"]["rail_records"] if abs(r["axis"][0]) > 0.9 and r["length_mm"] == 420]
    for r in pedal:
        c.call("carbon_select", kind="body", ids=[r["body"]], expected_revision=c.status()["revision"])
        c.frames(3)
        c.click(1461, 172)  # SLIDES segment in the details panel
    s.shot("pedal-deck", "two pedal-deck rails tagged SLIDES for seat-to-pedal adjustment")
    # Caps on the four side-rail ends through the sidebar palette.
    c.key("escape")
    c.click(208, 92)
    recs = c.status()["frame"]["rail_records"]
    for r in (recs[0], recs[1]):
        c.world_click(r["origin"]); c.world_click(_rail_end(r))
    c.key("escape")
    c.key("z")
    s.shot("deployed", "deployed base with caps; frame all")
    # Deliverables: the .aluframe and the BOM (sidebar EXPORT BOM button).
    path = str(s.out / "cockpit.aluframe")
    c.call("carbon_save_copy", path=path, expected_revision=c.status()["revision"])
    c.click(149, 176)
    c.frames(5)
    st = c.status()
    print("final frame:", {k: st["frame"][k] for k in ("rails", "connectors", "open_joints")}, "hint:", st["hint"])
    c.drag(1200, 700, 1000, 560, button=1, steps=14)
    s.shot("orbit", "another angle")


def scenario_sketch(s):
    """Plane, sketch, constrain, extrude, repeat, then retype a committed
    feature. Every step is a real pointer or keyboard event; carbon_part status
    is only read to aim at entities and to check what happened. Raises on the
    first step that did not do what a person would have seen it do."""
    import json
    c = s.c

    def part():
        return c.call("carbon_part")

    def click_target(name):
        targets = part()["targets"]
        if name not in targets:
            raise RuntimeError(f"no click target {name!r}; this frame has {sorted(targets)}")
        c.click(*targets[name])

    def entities():
        return {e["name"]: e for e in part()["sketch"]["entities"]}

    def rest(name):
        """Bring the pointer to rest on a sketch entity."""
        c.world_move(entities()[name]["world"])
        c.frames(4)
        hot = part()["sketch"]["hot"]
        if hot != name:
            raise RuntimeError(f"pointer rests on {hot!r}, wanted {name!r}")

    def rows():
        return [r["text"] for r in part()["sketch"]["relations"]]

    def check(cond, what):
        line = ("ok   " if cond else "FAIL ") + what
        s.notes.append(line)
        print(line, flush=True)
        if not cond:
            raise RuntimeError(what)

    def type_into(target, text):
        """Click a panel field, replace its content, Enter."""
        click_target(target)  # value cells select their content on focus
        c.frames(3)
        c.type_text(text)
        c.key("enter")
        c.frames(6)

    time.sleep(1.5)  # the opening camera move must finish before aiming
    c.call("carbon_cancel")
    s.shot("bench", "empty bench")

    # --- 1. pick the plane -----------------------------------------------
    c.key("q")
    c.frames(6)
    c.move(*part()["targets"]["plane:xy"])
    s.shot("plane-picker", "Q: three origin planes at the origin; XY lights up under the pointer")
    click_target("plane:xy")
    c.frames(4)
    check(part()["sketch"].get("plane") == "XY", "Q then a click on XY pins the sketch to XY")

    # --- 2. draw, 3. constrain by pointing and typing ------------------------
    c.key("b")
    c.world_click([0.0, 0.0, 0.0])
    c.world_move([300.0, 200.0, 0.0])
    s.shot("rect-rubber", "B: first corner on the origin, rubber rectangle follows")
    c.world_click([300.0, 200.0, 0.0])
    c.frames(4)
    check(sorted(entities()) == ["L1", "L2", "L3", "L4"], "rectangle is four named lines")
    check("coincident P1 O" in rows() and "horizontal L1" in rows() and "vertical L2" in rows(),
          "born horizontal/vertical, corner pinned to the origin it was drawn on")
    rest("L1")
    s.shot("hover-card", "resting on L1 names it and lists what can be said, each with its key")
    c.type_text("304.8")
    s.shot("typing", "a typed number shows on the card before Enter")
    c.key("enter")
    check("distance L1 304.8" in rows(), "resting on L1, typing 304.8, Enter sets its length")
    rest("L2")
    c.key("d")
    c.type_text("200")
    c.key("enter")
    check("distance L2 200" in rows(), "D on L2 applies its length, the typed 200 retypes it")
    check(part()["sketch"]["dof"] == 0, "the sketch reads FULLY DEFINED")
    s.shot("fully-defined", "dimensions in the viewport, the same rows in the SKETCH panel")

    # --- 4. the same thing as text, and refusal ---------------------------------
    before = json.dumps(part()["sketch"]["points"])
    click_target("sketch:row")
    c.type_text("vertical L1")
    c.key("enter")
    c.frames(4)
    check("vertical L1" not in rows() and json.dumps(part()["sketch"]["points"]) == before,
          "a conflicting row typed into the panel is refused and nothing moves")
    s.shot("refused", "typed 'vertical L1' against a horizontal line of fixed length: refused")
    for _ in "vertical L1":  # the refused row stays for correction; clear it
        c.key("backspace")
    c.key("escape")
    c.world_click([520.0, 420.0, 0.0])  # a click in the open leaves the field

    # --- 5. extrude ----------------------------------------------------------------
    c.key("e")
    c.type_text("6.35")
    s.shot("extrude", "E: mode chips, the typed depth, the prism preview")
    c.key("enter")
    time.sleep(0.6)
    st = c.status()
    check(st["bodies"] == 1 and abs(st["bounds_max"][2] - 6.35) < 1e-4, "E, 6.35, Enter makes a 6.35 mm plate")
    f = part()["features"]
    check(len(f) == 1 and f[0]["mode"] == "NEW BODY" and f[0]["dof"] == 0, "F1 is a fully defined NEW BODY feature")
    s.shot("plate", "the plate, and F1 in the FEATURES list with its depth and dimensions")

    # --- 6. repeat on a face of the result --------------------------------------------
    c.key("q")
    c.frames(4)
    c.world_move([150.0, 100.0, 6.35])
    s.shot("face-hover", "Q again: the top face lights up")
    c.world_click([150.0, 100.0, 6.35])
    c.frames(4)
    picked = part()["sketch"].get("plane")
    check(picked == "F1 END", f"the sketch sits on F1's end cap, not on loose numbers (got {picked})")
    c.key("k")
    c.world_click([60.0, 50.0, 6.35])
    c.world_click([66.0, 50.0, 6.35])
    c.frames(4)
    click_target("sketch:row")
    c.type_text("dia C1 5")
    c.key("enter")
    c.frames(4)
    check("diameter C1 5" in rows(), "a row typed into the panel sets the diameter")
    c.key("escape")
    rest("C1")
    c.key("x")
    c.type_text("20")
    c.key("enter")
    rest("C1")
    c.key("y")
    c.type_text("15")
    c.key("enter")
    check("dx O C1 20" in rows() and "dy O C1 15" in rows(), "X 20 and Y 15 place the hole from the origin")
    check(part()["sketch"]["dof"] == 0, "the hole sketch is fully defined")
    s.shot("hole-sketch", "hole on the top face: diameter, X and Y as marks and as rows")
    # clicked chips do the same as the keys: select the circle, read its chips
    c.world_click(entities()["C1"]["world"])
    c.frames(4)
    s.shot("selected", "a click selects C1: orange, with its chips (nothing left to add here)")
    c.key("escape")

    c.key("e")
    c.frames(4)
    click_target("mode:cut")
    click_target("mode:through")
    s.shot("cut-through", "E: CUT and THROUGH picked on the chips")
    c.key("enter")
    time.sleep(0.6)
    f = part()["features"]
    check(len(f) == 2 and f[1]["mode"] == "CUT" and f[1]["through"], "F2 is a through cut")
    check(c.status()["bodies"] == 1 and c.status()["triangles"] > 12, "the plate has its hole")
    s.shot("hole", "the hole, and F2 under F1")

    # --- 7. retype later ---------------------------------------------------------------
    type_into("feature:1:depth", "12")
    f = part()["features"]
    check(abs(f[0]["distance_mm"] - 12.0) < 1e-9, "retyping F1's depth in its row makes the plate 12 thick")
    check(abs(f[1]["plane_origin"][2] - 12.0) < 1e-6 and abs(c.status()["bounds_max"][2] - 12.0) < 1e-4,
          "the hole's sketch plane followed the top face and the hole still goes through")
    s.shot("retyped-depth", "F1 retyped to 12: the list replayed, the hole followed")
    width = next(r["id"] for r in f[0]["relations"] if r["text"].startswith("distance L1"))
    type_into(f"feature:1:relation:{width}", "250")
    check(abs(c.status()["bounds_max"][0] - 250.0) < 1e-3, "retyping F1's width row makes the plate 250 wide")
    undo_depth = c.status()["undo_depth"]
    type_into("feature:2:relation:1", "2000")  # a hole that would swallow the whole plate
    check(c.status()["undo_depth"] == undo_depth and "NOT APPLIED" in c.status()["hint"] and
          c.status()["hint"].startswith("F2"),
          "a value that cannot be built changes nothing and names the feature")
    s.shot("refused-replay", "a 2 m hole in a 250 mm plate: F2 refuses, nothing changed")

    # undo / redo carry the list with the mesh
    c.key("z", mods=2)
    check(abs(c.status()["bounds_max"][0] - 304.8) < 1e-3 and
          abs(part()["features"][0]["relations"][5]["id"] - width) < 1, "Ctrl+Z restores width 304.8")
    c.key("z", mods=3)
    check(abs(c.status()["bounds_max"][0] - 250.0) < 1e-3, "Ctrl+Shift+Z brings 250 back")

    # a direct edit detaches the list; undoing it re-attaches
    rev = c.status()["revision"]
    c.call("carbon_geometry", expected_revision=rev, operation={
        "type": "transform", "units": "mm", "bodies": [0],
        "matrix": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 0, 0, 1]})
    c.frames(4)
    check(part()["detached"], "a direct edit (a move) detaches the feature list")
    s.shot("detached", "FEATURES says DETACHED; rows are disabled")
    c.key("z", mods=2)
    check(not part()["detached"], "undoing the direct edit re-attaches it")

    # --- 8. save, reopen ------------------------------------------------------------------
    path = str(s.out / "review-plate.carbon-part")
    if os.path.exists(path):
        os.remove(path)
    c.call("carbon_part", action="save", path=path, expected_revision=c.status()["revision"])
    check(os.path.getsize(path) > 200, "the feature list is written as .carbon-part")
    s.close()
    s2 = Session(s.proc.args[0], s.out, path)
    s2.step_no = s.step_no
    s2.notes = s.notes
    try:
        time.sleep(1.5)
        st = s2.c.status()
        f = s2.c.call("carbon_part")["features"]
        check(st["bodies"] == 1 and len(f) == 2 and abs(st["bounds_max"][0] - 250.0) < 1e-3 and
              abs(st["bounds_max"][2] - 12.0) < 1e-4, "reopening the .carbon-part replays the same plate")
        s2.shot("reopened", "the saved part reopened in a fresh window")
    finally:
        s2.close()


# --- the 2P box light: custom parts as one multi-body sketch-feature part ------
# Millimetres. X width, Y depth (front y = 0), Z up. Plates are 1/4 in 6061;
# every hole is a blind tap drill, a dowel hole or the button hole; nothing
# shows on the outside faces. docs/box-light/README.md is the design record.
BOX = 304.8          # outer cube (12 in)
PLATE = 6.35         # plate thickness (1/4 in)
INNER = BOX - 2 * PLATE
TAP = 2.5            # M3 x 0.5 tap drill
SEAM_Y = (170.0, 225.0, 280.0)       # corner-bracket stations along the depth
DOWEL_Y = (25.4, 76.2)               # locating pins in the front part of each seam
UPRIGHT_X = (19.9, 284.9)            # 10 mm rail uprights, centre lines
UPRIGHT_BRACKET_Y = 148.95
DIFFUSER_Y = 101.6                   # diffuser front face (one third of the depth)
DIFFUSER = 286.1                     # 3.0 mm reveal all round
INSERT_Z = (52.4, 152.4, 252.4)      # diffuser standoff rows


def scenario_boxlight(s):
    """Build the box light's custom parts on screen: plane, sketch, rows,
    extrude, repeat, 19 features. Planes that a pointer cannot reach (faces
    inside the shell) are named by face through carbon_part, which is the same
    sketch_begin the click uses; relation rows go through the panel's own
    parser. Writes <out>/2p-box-light.carbon-part."""
    c = s.c
    ALUMINUM, WHITE = 3, 12

    def part():
        return c.call("carbon_part")

    def rev():
        return c.status()["revision"]

    def check(cond, what):
        line = ("ok   " if cond else "FAIL ") + what
        s.notes.append(line)
        print(line, flush=True)
        if not cond:
            raise RuntimeError(what + " | hint: " + c.status()["hint"])

    def click_target(name):
        targets = part()["targets"]
        if name not in targets:
            raise RuntimeError(f"no click target {name!r}; this frame has {sorted(targets)}")
        c.click(*targets[name])

    def to_world(sk, u, v):
        o, x, n = sk["origin"], sk["x_axis"], sk["normal"]
        y = [n[1] * x[2] - n[2] * x[1], n[2] * x[0] - n[0] * x[2], n[0] * x[1] - n[1] * x[0]]
        return [o[i] + u * x[i] + v * y[i] for i in range(3)]

    def row(text):
        c.call("carbon_part", action="relation", row=text, expected_revision=rev())

    def wclick(xyz):
        """A click on a scene point, as a person would make it: if a panel is
        in the way, dolly out until the point is in the open, then click."""
        for _ in range(10):
            c.world_move(xyz)
            c.frames(1, 0.45)
            at = c.world_move(xyz)
            x, y = at["cursor"]
            if not at["ui_wants_mouse"] and 4 < x < W - 4 and 4 < y < H - 4:
                break
            c.scroll(-1.0)
        else:
            raise RuntimeError(f"scene point {xyz} stays out of view or under a panel")
        x, y = c.world_move(xyz)["cursor"]
        c.frames(2)
        c.button(0, True, x, y)
        c.frames(1, 0.03)
        c.button(0, False, x, y)
        c.frames(2)

    def sketch_origin(axis, offset=0.0):
        """Q, a typed offset, a click on the origin plane's name."""
        c.key("q")
        c.frames(6)
        if offset:
            c.type_text(f"{offset:g}")
        click_target("plane:" + axis)
        c.frames(4)
        sk = part()["sketch"]
        check(sk.get("active") and abs(sk["offset_mm"] - offset) < 1e-9,
              f"sketch pinned on {axis.upper()} {offset:+g}")
        return sk

    def sketch_face(body, normal, at):
        """The planar face of `body` with this outward normal through `at`."""
        faces = c.call("carbon_entities", kind="face", offset=0, limit=500)["entities"]
        pick = None
        for f in faces:
            if f["body"] != body or not f["planar"]:
                continue
            if sum(f["normal"][i] * normal[i] for i in range(3)) < 0.999:
                continue
            if abs(sum((f["center"][i] - at[i]) * normal[i] for i in range(3))) > 1e-3:
                continue
            pick = f["id"]
        if pick is None:
            raise RuntimeError(f"no face of body {body} with normal {normal} at {at}")
        c.call("carbon_part", action="sketch", face=pick, expected_revision=rev())
        c.frames(4)
        return part()["sketch"]

    def rectangle(sk, lo, size, pin_origin=False):
        """B, two corners, then rows: where its corner sits, width, height."""
        c.key("b")
        wclick(to_world(sk, lo[0] + 30.0, lo[1] + 30.0))
        wclick(to_world(sk, lo[0] + 30.0 + size[0] * 0.8, lo[1] + 30.0 + size[1] * 0.7))
        c.frames(4)
        if pin_origin:  # place the corner first: sizing then leaves it alone
            row("coincident P1 O")
        else:
            row(f"dx O P1 {lo[0]:g}")
            row(f"dy O P1 {lo[1]:g}")
        row(f"distance L1 {size[0]:g}")
        row(f"distance L2 {size[1]:g}")
        check(part()["sketch"]["dof"] == 0, "rectangle fully defined")

    def circles(sk, centres, diameter):
        """K for each hole, drawn apart on its own side of the origin, then
        rows: one driving diameter, the rest equal, X and Y from the origin."""
        for i, (u, v) in enumerate(centres):
            su, sv = (1 if u >= 0 else -1), (1 if v >= 0 else -1)
            cu, cv = su * (40.0 + 45.0 * (i % 5)), sv * (40.0 + 45.0 * (i // 5))
            c.frames(2)
            c.key("k")
            wclick(to_world(sk, cu, cv))
            wclick(to_world(sk, cu + 9.0, cv))
            c.frames(3)
        names = [e["name"] for e in part()["sketch"]["entities"]]
        check(len(names) == len(centres), f"{len(centres)} circles drawn (have {len(names)})")
        row(f"diameter {names[0]} {diameter:g}")
        for name in names[1:]:
            row(f"equal {names[0]} {name}")
        for name, (u, v) in zip(names, centres):
            row(f"dx O {name} {u:g}")  # signed coordinates from the plane origin
            row(f"dy O {name} {v:g}")
        got = part()["sketch"]
        check(got["dof"] == 0, f"{len(centres)} holes fully defined")
        for p, (u, v) in zip(got["points"][1:], centres):
            if abs(p["plane"][0] - u) > 1e-6 or abs(p["plane"][1] - v) > 1e-6:
                raise RuntimeError(f"hole landed at {p['plane']}, wanted {(u, v)}")

    def extrude(mode, depth=None, name="", material=None, through=False):
        before = len(part()["features"])
        c.key("e")
        c.frames(4)
        click_target("mode:" + mode)
        if through:
            click_target("mode:through")
        else:
            c.type_text(f"{depth:g}")
        c.key("enter")
        time.sleep(0.5)
        feats = part()["features"]
        check(len(feats) == before + 1, f"F{before + 1} {name}: {c.status()['hint']}")
        fid = feats[-1]["id"]
        c.call("carbon_part", action="set", feature=fid, name=name, expected_revision=rev())
        if material is not None:
            c.call("carbon_material", ids=feats[-1]["bodies"], preset=material, expected_revision=rev())
        return feats[-1]

    def view(preset):
        c.call("carbon_view", preset=preset, frame="all")
        time.sleep(0.7)

    time.sleep(1.5)
    c.call("carbon_cancel")
    # Snapping off (VIEW > SNAP): every corner and hole here is placed by its
    # rows, not by what the pointer happened to be near when it was drawn.
    c.call("carbon_view", snap=False)
    seam = [(x, y) for x in (PLATE + 6.0, BOX - PLATE - 6.0) for y in SEAM_Y]
    posts = [(x, UPRIGHT_BRACKET_Y) for x in UPRIGHT_X]
    pins = [(x, y) for x in (PLATE / 2, BOX - PLATE / 2) for y in DOWEL_Y]

    # --- bottom plate and everything drilled in it ------------------------------
    sk = sketch_origin("xy")
    rectangle(sk, (0.0, 0.0), (BOX, BOX), pin_origin=True)
    s.shot("bottom-sketch", "bottom plate: 304.8 square on XY, corner on the origin")
    extrude("new", PLATE, "BOTTOM PLATE", ALUMINUM)
    sk = sketch_face(0, [0, 0, 1], [0, 0, PLATE])
    circles(sk, seam + posts, TAP)
    s.shot("bottom-taps", "eight M3 tap drills on the inner face: X and Y rows from the origin")
    extrude("cut", -5.0, "BOTTOM M3 TAP DRILL")
    sk = sketch_face(0, [0, 0, 1], [0, 0, PLATE])
    circles(sk, pins, 2.05)
    extrude("cut", -4.0, "BOTTOM DOWEL SLIP HOLES")
    view("bottom")
    sk = sketch_face(0, [0, 0, -1], [0, 0, 0])
    circles(sk, [(x, -y) for x in (25.4, BOX - 25.4) for y in (25.4, BOX - 25.4)], TAP)
    s.shot("feet", "seen from below: four M3 tap drills for the feet")
    extrude("cut", -5.0, "FOOT M3 TAP DRILL")
    view("iso")

    # --- side plates: body, bracket holes, dowel holes in both edges -----------------
    body = 1
    for label, offset in (("LEFT", 0.0), ("RIGHT", BOX - PLATE)):
        sk = sketch_origin("yz", offset)
        rectangle(sk, (0.0, PLATE), (BOX, INNER))
        plate = extrude("new", PLATE, label + " PLATE", ALUMINUM)
        check(plate["bodies"] == [body], f"{label} plate is body {body}")
        view("iso")
        inner = [1, 0, 0] if label == "LEFT" else [-1, 0, 0]
        x_inner = PLATE if label == "LEFT" else BOX - PLATE
        sk = sketch_face(body, inner, [x_inner, 0, 0])
        sign = 1 if label == "LEFT" else -1  # the flipped cap mirrors Z
        circles(sk, [(y, sign * z) for z in (PLATE + 6.0, BOX - PLATE - 6.0) for y in SEAM_Y], TAP)
        extrude("cut", -5.0, label + " M3 TAP DRILL")
        if label == "LEFT":
            s.shot("left-plate", "left plate with its six bracket holes")
        # top edge: a side face of the plate's own sketch (origin at the back end)
        sk = sketch_face(body, [0, 0, 1], [0, 0, BOX - PLATE])
        check(part()["sketch"]["plane"].startswith(f"F{plate['id']} SIDE"),
              f"{label} top edge is named as a side of F{plate['id']}")
        circles(sk, [(BOX - y, PLATE / 2) for y in DOWEL_Y], 2.0)
        extrude("cut", -4.5, label + " TOP EDGE DOWEL")
        sk = sketch_face(body, [0, 0, -1], [0, 0, PLATE])
        circles(sk, [(y, PLATE / 2) for y in DOWEL_Y], 2.0)
        extrude("cut", -4.5, label + " BOTTOM EDGE DOWEL")
        body += 1

    # --- top plate, the button -------------------------------------------------------
    sk = sketch_origin("xy", BOX - PLATE)
    rectangle(sk, (0.0, 0.0), (BOX, BOX), pin_origin=True)
    top = extrude("new", PLATE, "TOP PLATE", ALUMINUM)
    view("iso")
    sk = sketch_face(3, [0, 0, -1], [0, 0, BOX - PLATE])
    circles(sk, [(x, -y) for (x, y) in seam + posts], TAP)
    extrude("cut", -5.0, "TOP M3 TAP DRILL")
    sk = sketch_face(3, [0, 0, -1], [0, 0, BOX - PLATE])
    circles(sk, [(x, -y) for (x, y) in pins], 2.05)
    extrude("cut", -4.0, "TOP DOWEL SLIP HOLES")
    c.key("q")
    c.frames(4)
    wclick([150.0, 80.0, BOX])  # the top face is in plain view: pick it by pointing
    c.frames(4)
    sk = part()["sketch"]
    check(sk.get("plane") == f"F{top['id']} END", "top face picked by pointing")
    circles(sk, [(228.6, 254.0)], 16.2)
    s.shot("button-sketch", "button hole on the top face, 228.6 / 254.0 from the corner")
    extrude("cut", name="BUTTON HOLE", through=True)
    sk = sketch_face(3, [0, 0, -1], [0, 0, BOX - PLATE])
    circles(sk, [(228.6, -254.0)], 22.0)
    extrude("cut", -3.35, "BUTTON RECESS")

    # --- diffuser -----------------------------------------------------------------------
    sk = sketch_origin("xz", -DIFFUSER_Y)
    edge = (BOX - DIFFUSER) / 2
    rectangle(sk, (edge, edge), (DIFFUSER, DIFFUSER))
    extrude("new", -PLATE, "DIFFUSER", WHITE)
    sk = sketch_face(4, [0, 1, 0], [0, DIFFUSER_Y + PLATE, 0])
    circles(sk, [(x, -z) for x in UPRIGHT_X for z in INSERT_Z], 5.0)
    extrude("cut", -4.6, "DIFFUSER INSERT HOLES")

    feats = part()["features"]
    st = c.status()
    check(len(feats) == 19 and st["bodies"] == 5, "19 features, five bodies")
    check(all(abs(st["bounds_min"][i]) < 1e-3 and abs(st["bounds_max"][i] - BOX) < 1e-3 for i in range(3)),
          "the shell is a 304.8 mm cube")
    check(all(f["dof"] == 0 for f in feats), "every sketch is fully defined")
    view("iso")
    s.shot("shell", "four plates and the diffuser; nothing shows on the outside faces")
    view("back")
    s.shot("back", "from the open back: the inner-face holes and the diffuser's insert holes")
    view("front")
    s.shot("front", "from the front: the tunnel and the diffuser with its 3 mm reveal")
    path = str(s.out / "2p-box-light.carbon-part")
    if os.path.exists(path):
        os.remove(path)
    c.call("carbon_part", action="save", path=path, expected_revision=rev())
    check(os.path.getsize(path) > 2000, "written as 2p-box-light.carbon-part")


def scenario_components(s):
    """The component tree on the 2P box light (DESIGN.md "One tree"): read the
    tree, go into a component and back out, slide the light engine by typing,
    be refused past its limit, undo, hold the diffuser as a slider with the J
    tool, limit it, hide and show, save and read the records back.

    The assembly is loaded through the Workshop API; everything after that is a
    real pointer or keyboard event, and carbon_tree status is only read to aim
    at rows and to check what happened. Needs the vendor CAD in
    data/box-light/cad (see data/box-light/CAD-SOURCES.md)."""
    import json
    c = s.c
    repo = Path(__file__).resolve().parent.parent
    assembly = repo / "data" / "box-light" / "2p-box-light.carbon-assembly"
    if not (repo / "data" / "box-light" / "cad" / "mcmaster").is_dir():
        raise RuntimeError("data/box-light/cad is missing: fetch the files listed in CAD-SOURCES.md")

    def check(cond, what):
        line = ("ok   " if cond else "FAIL ") + what
        s.notes.append(line)
        print(line, flush=True)
        if not cond:
            raise RuntimeError(what)

    def tree():
        return c.call("carbon_tree")["tree"]

    def row(label):
        for r in tree()["rows"]:
            if r["label"] == label:
                return r
        raise RuntimeError(f"no row {label!r}; rows are {[r['label'] for r in tree()['rows']]}")

    def click_target(name, twice=False):
        targets = tree()["targets"]
        if name not in targets:
            raise RuntimeError(f"no click target {name!r}; this frame has {sorted(targets)}")
        c.click(*targets[name])
        if twice:
            # The second press follows at once, as a hand does it; c.click's
            # own pauses add up to more than a double click allows.
            c.button(0, True, *targets[name])
            c.button(0, False, *targets[name])
        c.frames(8)

    def pixel(xyz):
        c.world_move(xyz)
        c.frames(1, 0.45)  # the camera may still be easing
        return c.world_move(xyz)["cursor"]

    def hint():
        return c.status()["hint"]

    def selection_min_y():
        return c.call("carbon_measure")["bounds_min_mm"][1]

    c.call("carbon_cancel")
    st = c.status()
    w = c.call("carbon_workshop", action="report")
    r = c.call("carbon_workshop", action="load", path=str(assembly),
               expected_revision=st["revision"], expected_record_revision=w["record_revision"])
    c.call("carbon_workshop", action="show_in_viewport", expected_revision=st["revision"],
           expected_record_revision=r["record_revision"])
    for _ in range(240):
        time.sleep(0.5)
        w = c.call("carbon_workshop", action="report")
        if not w["viewport_pending"]:
            break
    check(w["viewport_bound"], "the assembly is shown and bound to its records")
    c.call("carbon_view", preset="iso", snap=False)
    c.move(1500, 940)
    time.sleep(1.5)

    # --- 1. the tree ----------------------------------------------------------------
    t = tree()
    check([(x["label"], x["hold"]) for x in t["rows"]] ==
          [("SHELL", "rigid"), ("LIGHT ENGINE", "slider"), ("WALL SUPPLY", "rigid")],
          "the tree opens on three rows: the shell, the light engine (a slider), the wall supply")
    check(t["active"] == 0 and not t["focus"], "the assembly itself is active: nothing is ghosted")
    shell, engine = row("SHELL")["instance"], row("LIGHT ENGINE")["instance"]
    s.shot("tree", "COMPONENTS replaces the flat object list: one row per thing, nesting means carried by")

    click_target(f"tree:open:{shell}")
    labels = [x["label"] for x in tree()["rows"]]
    check(labels[:6] == ["SHELL", "BOTTOM PLATE", "LEFT PLATE", "RIGHT PLATE", "TOP PLATE", "SEAM BRACKET x 12"],
          "opening SHELL lists the four plates and one stack of twelve seam brackets")
    stack = row("SEAM BRACKET x 12")
    check(stack["stack"] and len(stack["members"]) == 12, "the stack row stands for all twelve brackets")
    s.shot("shell-open", "the arrow opens a row; alike siblings collapse into a stack with a count")
    click_target(f"tree:open:{stack['instance']}:stack")
    check(sum(1 for x in tree()["rows"] if x["label"].startswith("SEAM BRACKET ")) == 13,
          "opening the stack lists the twelve brackets under it")
    click_target(f"tree:open:{stack['instance']}:stack")
    click_target(f"tree:open:{shell}")

    # --- 2. click selects at the active level; double click goes in; Esc comes out ------
    top_plate = pixel([100.0, 60.0, 304.8])
    c.click(*top_plate)
    c.frames(8)
    check(tree()["selected"] == [shell] and "RIGID IN 2P BOX LIGHT" in hint(),
          "a click on the top plate selects SHELL: the active component's own child")
    s.shot("shell-selected", "one click: the whole shell, and the status line says how it is held")
    c.move(1500, 940)
    time.sleep(0.6)
    c.click(*top_plate)
    c.button(0, True, *top_plate)
    c.button(0, False, *top_plate)
    c.frames(10)
    t = tree()
    check(t["active"] == shell and t["path"] == ["SHELL"] and t["focus"],
          "a double click goes into SHELL: it is active and the rest is ghosted context")
    s.shot("shell-active", "inside SHELL: the light engine is a ghost and cannot be picked; the path reads 2P BOX LIGHT > SHELL")
    c.move(1500, 940)
    time.sleep(0.6)
    c.click(*top_plate)
    c.frames(8)
    t = tree()
    check(t["selected"] == [row("TOP PLATE")["instance"]], "the same click now selects TOP PLATE, one level down")
    c.key("escape")
    c.frames(6)
    check(tree()["selected"] == [] and tree()["active"] == shell, "Esc lets go of the selection first")
    c.key("escape")
    c.frames(10)
    t = tree()
    check(t["active"] == 0 and t["selected"] == [shell] and not t["focus"],
          "Esc again comes back out, with SHELL left selected")
    c.key("escape")
    c.frames(6)

    # --- 3. a slider is moved by pointing and typing ----------------------------------
    click_target(f"tree:{engine}")
    check(tree()["selected"] == [engine] and "SLIDER IN 2P BOX LIGHT AT 0 MM" in hint(),
          "clicking the LIGHT ENGINE row selects it and says it is a slider at 0 mm")
    rest_y = selection_min_y()
    c.type_text("40")
    c.frames(6)
    s.shot("typing", "a typed number shows in the strip before Enter")
    c.key("enter")
    c.frames(20)
    check(abs(row("LIGHT ENGINE")["position"] - 40.0) < 1e-9 and abs(selection_min_y() - (rest_y - 40.0)) < 1e-3,
          "40, Enter: the light engine and everything it carries slide 40 mm out through the front")
    check(tree()["bound"], "the view is still the assembly: records and parts moved together")
    s.shot("engine-out", "the engine 40 mm out of the tube; the row reads SLIDE 40")
    c.type_text("200")
    c.key("enter")
    c.frames(12)
    check("LIMITS 0 TO 160" in hint() and abs(row("LIGHT ENGINE")["position"] - 40.0) < 1e-9,
          "200 is past its limit: refused, and it stays at 40")
    c.key("z", mods=2)
    c.frames(25)
    t = tree()
    check(t["bound"] and abs(row("LIGHT ENGINE")["position"]) < 1e-9, "Ctrl+Z puts it back and the tree stays")

    # --- 4. hold a part: the diffuser slides inside the engine --------------------------
    click_target(f"tree:{engine}", twice=True)
    t = tree()
    check(t["active"] == engine and t["path"] == ["LIGHT ENGINE"], "a double click on the row goes into LIGHT ENGINE")
    diffuser = row("DIFFUSER")["instance"]
    c.key("j")
    c.frames(6)
    check(tree()["tool"] == "hold_part" and "FLAT FACE" in hint(), "J asks for a flat face on the part that moves")
    face = pixel([152.4, 101.6, 152.4])
    c.click(*face)
    c.frames(8)
    t = tree()
    check(t["tool"] == "hold_holder" and t["selected"] == [diffuser],
          "a click on the diffuser's front face takes the diffuser; the shell in front of it is not in the way")
    s.shot("hold-axis", "the face centre and normal are drawn as the link's origin and axis")
    c.click(1480, 930)
    c.frames(8)
    check(tree()["tool"] == "hold_kind", "a click on empty space means: held by the active component")
    click_target("hold:slider")
    s.shot("hold-words", "three words: RIGID, REVOLUTE, SLIDER")
    c.key("enter")
    c.frames(20)
    d = row("DIFFUSER")
    check(d["hold"] == "slider" and d["position"] == 0.0 and tree()["tool"] == "none",
          "SLIDER, Enter: the diffuser is a slider in LIGHT ENGINE and has not moved")
    rest_y = selection_min_y()
    c.type_text("5")
    c.key("enter")
    c.frames(20)
    check(abs(row("DIFFUSER")["position"] - 5.0) < 1e-9 and abs(selection_min_y() - (rest_y - 5.0)) < 1e-3,
          "5, Enter: the diffuser moves 5 mm along its own face normal, away from the LEDs")
    s.shot("diffuser-5", "the gap between diffuser and LEDs is now a number that can be typed")

    click_target("link:lower")
    c.type_text("-5")
    click_target("link:upper")
    c.type_text("10")
    c.key("enter")
    c.frames(12)
    d = row("DIFFUSER")
    check(d["limited"] and d["lower"] == -5.0 and d["upper"] == 10.0, "FROM -5 TO 10: limits are two typed numbers")
    c.click(1480, 930)  # leave the text cell; the diffuser stays selected only via its row
    click_target(f"tree:{diffuser}")
    c.type_text("20")
    c.key("enter")
    c.frames(12)
    check("LIMITS -5 TO 10" in hint() and abs(row("DIFFUSER")["position"] - 5.0) < 1e-9,
          "20 is outside those limits: refused")

    # --- 5. hide, show, and the records --------------------------------------------------
    c.key("escape")
    c.key("escape")
    c.frames(10)
    check(tree()["active"] == 0, "Esc comes back out to the assembly")
    click_target(f"tree:eye:{shell}")
    t = tree()
    check(not row("SHELL")["visible"] and t["bound"],
          f"the eye hides the shell and the assembly stays bound (visible {row('SHELL')['visible']}, bound {t['bound']}, hint {hint()!r})")
    s.shot("shell-hidden", "the shell hidden: the light engine with the diffuser 5 mm forward")
    click_target(f"tree:eye:{shell}")
    if not row("SHELL")["visible"]:
        # Seen twice in eight runs on a loaded machine and never in isolation:
        # an injected click on this small button that did not register. Say
        # so in the notes and click once more, rather than hide it.
        line = "note an eye click did not register on the first try; clicked again"
        s.notes.append(line)
        print(line, flush=True)
        click_target(f"tree:eye:{shell}")
    check(row("SHELL")["visible"], "the eye shows it again")

    # --- 6. a made part shows how it was made ------------------------------------------
    if not row("SHELL")["open"]:
        click_target(f"tree:open:{shell}")
    top = row("TOP PLATE")["instance"]
    click_target(f"tree:{top}", twice=True)
    t = tree()
    check(t["active"] == top and t["path"] == ["SHELL", "TOP PLATE"], "a double click on TOP PLATE goes in two levels")
    made = t.get("made", {})
    check(made.get("part") == "2p-box-light.carbon-part" and
          [f["name"] for f in made.get("features", [])] ==
          ["TOP PLATE", "TOP M3 TAP DRILL", "TOP DOWEL SLIP HOLES", "BUTTON HOLE", "BUTTON RECESS"],
          "the active plate lists the five sketch features it was made with")
    s.shot("made-part", "TOP PLATE active: its features from the .carbon-part under it, the push button it carries, the rest ghosted")
    c.key("escape")
    c.key("escape")
    c.key("escape")
    c.frames(10)
    check(tree()["active"] == 0, "Esc comes back out")

    saved = s.out / "box-light-tree.carbon-assembly"
    st = c.status()
    w = c.call("carbon_workshop", action="report")
    c.call("carbon_workshop", action="save_copy", path=str(saved), expected_revision=st["revision"],
           expected_record_revision=w["record_revision"])
    records = json.loads(saved.read_text())
    holds = {i["name"]: i["hold"] for i in records["instances"] if "hold" in i}
    check(set(holds) == {"LIGHT ENGINE", "DIFFUSER"} and holds["DIFFUSER"]["kind"] == "slider" and
          holds["DIFFUSER"]["position"] == 5.0 and holds["DIFFUSER"]["lower"] == -5.0 and
          holds["DIFFUSER"]["upper"] == 10.0 and holds["DIFFUSER"]["axis"] == [0.0, -1.0, 0.0],
          "the saved copy holds both links: kind, axis, position and limits")
    parents = {i["id"]: i["parent_instance"] for i in records["instances"]}
    check(parents[diffuser] == engine, "the diffuser is still carried by LIGHT ENGINE in the records")


SCENARIOS = {"select": ("data/cube.stl", scenario_select), "rails": ("", scenario_rails),
             "gap": ("", scenario_gap), "cockpit": ("", scenario_cockpit),
             "sketch": ("", scenario_sketch), "boxlight": ("", scenario_boxlight),
             "components": ("", scenario_components)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", default="build/carbon")
    ap.add_argument("--scenario", choices=sorted(SCENARIOS), required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", default="",
                    help="logical window size WxH; only scenarios that aim by scene points and "
                         "named targets (sketch, boxlight) may use anything but 1600x1000")
    a = ap.parse_args()
    if a.size:
        global W, H
        W, H = (int(v) for v in a.size.lower().split("x"))
    binary = Path(a.binary).resolve(strict=True)
    model, fn = SCENARIOS[a.scenario]
    if model:
        model = str((binary.parent.parent / model).resolve(strict=True))
    s = Session(binary, a.out, model)
    try:
        fn(s)
    finally:
        s.close()


if __name__ == "__main__":
    main()
