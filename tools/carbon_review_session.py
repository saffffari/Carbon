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


SCENARIOS = {"select": ("data/cube.stl", scenario_select), "rails": ("", scenario_rails),
             "gap": ("", scenario_gap), "cockpit": ("", scenario_cockpit)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", default="build/carbon")
    ap.add_argument("--scenario", choices=sorted(SCENARIOS), required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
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
