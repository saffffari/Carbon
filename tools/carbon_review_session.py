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
    st = c.status()
    # The first rail is framed now; its far end is wherever the camera put it.
    # Click the next start near the rail's end using the end snap, drag in +Y.
    c.click(1180, 560)
    c.move(1180, 300)
    s.shot("rail2-drag", "second rail from the end of the first, dragging +Y")
    c.type_text("300"); c.key("enter")
    s.shot("rail-300", "300 + Enter: two rails, one open joint")
    c.key("escape")
    s.shot("esc", "Escape ends the rail run")
    c.key("j")
    s.shot("j-pressed", "J: bracket on the open joint")
    c.key("enter")
    s.shot("bracket", "Enter seats the angle bracket set")
    # The camera framed the frame after the first rail; the first rail runs
    # through the middle of the view. Click there, or fall back to the API.
    c.click(W * 0.5, H * 0.55)
    if not c.status().get("selection"):
        c.call("carbon_select", kind="body", ids=[0], expected_revision=c.status()["revision"])
        c.frames(3)
    s.shot("select-rail", "rail selected: one-line summary, sourcing collapsed")
    c.key("w")
    s.shot("relength-prompt", "W on a selected rail re-enters its length")
    c.type_text("600"); c.key("enter")
    s.shot("relength-600", "600 + Enter re-lengths the rail")
    c.key("escape")
    c.drag(1200, 700, 1050, 620, button=1, steps=14)
    s.shot("orbit", "orbit the frame")


SCENARIOS = {"select": ("data/cube.stl", scenario_select), "rails": ("", scenario_rails)}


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
