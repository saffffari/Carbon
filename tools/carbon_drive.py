#!/usr/bin/env python3
"""Drive the running Carbon app with scripted mouse and keyboard input.

Talks the agent socket protocol directly (uint32 big-endian length + JSON,
one request per connection; see docs/MCP.md) and uses the `carbon_input`
method, which feeds the SAME GLFW/ImGui callbacks the window system does.
That makes it a usability harness: a script can click, drag, type a number,
press Enter and screenshot exactly what a person would see.

Launch Carbon yourself with a private socket, e.g.

    install -d -m 700 /tmp/carbon-drive
    CARBON_AGENT_SOCKET=/tmp/carbon-drive/control.sock \\
    CARBON_WINDOW_SIZE=1600x1000 ./build/carbon data/cube.stl &
    python3 tools/carbon_drive.py --socket /tmp/carbon-drive/control.sock status

Coordinates are logical window pixels, origin top-left. Use isolated
CARBON_SETTINGS_PATH / CARBON_RECOVERY_PATH when you do not want the run to
touch your own settings. Screenshots land where Carbon puts them (progress/).
"""
import argparse
import json
import os
import socket
import struct
import sys
import time
import uuid


class Carbon:
    def __init__(self, sock_path, timeout=30.0):
        self.sock_path = sock_path
        self.timeout = timeout

    def call(self, method, **params):
        request = {"id": uuid.uuid4().hex, "method": method, "params": params}
        body = json.dumps(request, separators=(",", ":")).encode()
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
            s.settimeout(self.timeout)
            s.connect(self.sock_path)
            s.sendall(struct.pack(">I", len(body)) + body)
            header = self._read(s, 4)
            (length,) = struct.unpack(">I", header)
            payload = json.loads(self._read(s, length))
        if "error" in payload:
            raise RuntimeError(f"{method}: transport error {payload['error']}")
        result = payload["result"]
        if not result.get("ok", True):
            raise RuntimeError(f"{method}: {result.get('code')}: {result.get('message')}")
        return result

    @staticmethod
    def _read(s, n):
        out = b""
        while len(out) < n:
            chunk = s.recv(n - len(out))
            if not chunk:
                raise RuntimeError("socket closed")
            out += chunk
        return out

    # --- convenience -----------------------------------------------------
    def status(self):
        return self.call("carbon_status")

    def frames(self, n=1, dt=0.02):
        """Let the UI thread run a few frames between input steps."""
        time.sleep(dt * n)

    def move(self, x, y):
        return self.call("carbon_input", action="move", x=float(x), y=float(y))

    def button(self, button, down, x=None, y=None, mods=0):
        params = {"action": "button", "button": int(button), "down": bool(down), "mods": int(mods)}
        if x is not None and y is not None:
            params.update(x=float(x), y=float(y))
        return self.call("carbon_input", **params)

    def click(self, x, y, button=0, mods=0, hold=0.03):
        self.move(x, y)
        self.frames(2)
        self.button(button, True, x, y, mods)
        self.frames(1, hold)
        r = self.button(button, False, x, y, mods)
        self.frames(2)
        return r

    def world_move(self, xyz):
        """Move the pointer to where a scene point projects on screen."""
        return self.call("carbon_input", action="move", world=[float(v) for v in xyz])

    def world_click(self, xyz, button=0, mods=0, hold=0.03, settle=0.45):
        # The camera eases after a refit; project, let it settle, project again
        # so the press lands where the point is NOW, as a person's eye would.
        self.world_move(xyz)
        self.frames(1, settle)
        r = self.world_move(xyz)
        x, y = r["cursor"]
        self.frames(2)
        self.button(button, True, x, y, mods)
        self.frames(1, hold)
        r = self.button(button, False, x, y, mods)
        self.frames(2)
        return r

    def drag(self, x0, y0, x1, y1, button=0, steps=12, mods=0):
        self.move(x0, y0)
        self.frames(2)
        self.button(button, True, x0, y0, mods)
        for i in range(1, steps + 1):
            t = i / steps
            self.move(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t)
            self.frames(1)
        r = self.button(button, False, x1, y1, mods)
        self.frames(2)
        return r

    def key(self, name, mods=0, text=None):
        """Press and release one key. For printable keys also emits the
        character so numeric entry works exactly like typing."""
        self.call("carbon_input", action="key", key=name, down=True, mods=mods)
        if text is None and len(name) == 1 and name.isprintable():
            text = name
        if text:
            self.call("carbon_input", action="text", text=text)
        r = self.call("carbon_input", action="key", key=name, down=False, mods=mods)
        self.frames(1)
        return r

    def type_text(self, text):
        for ch in text:
            self.key(ch)

    def scroll(self, dy):
        return self.call("carbon_input", action="scroll", dy=float(dy))

    def screenshot(self, timeout=5.0):
        before = self.status().get("last_screenshot", "")
        self.call("carbon_screenshot")
        deadline = time.time() + timeout
        while time.time() < deadline:
            time.sleep(0.05)
            after = self.status().get("last_screenshot", "")
            if after and after != before:
                return after
        raise RuntimeError("screenshot did not land")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--socket", default=os.environ.get("CARBON_AGENT_SOCKET", ""))
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status")
    p = sub.add_parser("move"); p.add_argument("x", type=float); p.add_argument("y", type=float)
    p = sub.add_parser("click"); p.add_argument("x", type=float); p.add_argument("y", type=float)
    p.add_argument("--button", type=int, default=0); p.add_argument("--mods", type=int, default=0)
    p = sub.add_parser("drag"); [p.add_argument(n, type=float) for n in ("x0", "y0", "x1", "y1")]
    p.add_argument("--button", type=int, default=0); p.add_argument("--steps", type=int, default=12)
    p = sub.add_parser("key"); p.add_argument("name"); p.add_argument("--mods", type=int, default=0)
    p = sub.add_parser("type"); p.add_argument("text")
    p = sub.add_parser("scroll"); p.add_argument("dy", type=float)
    sub.add_parser("shot")
    p = sub.add_parser("call"); p.add_argument("method"); p.add_argument("json", nargs="?", default="{}")
    a = ap.parse_args()
    if not a.socket:
        ap.error("--socket or CARBON_AGENT_SOCKET required")
    c = Carbon(a.socket)
    if a.cmd == "status": out = c.status()
    elif a.cmd == "move": out = c.move(a.x, a.y)
    elif a.cmd == "click": out = c.click(a.x, a.y, a.button, a.mods)
    elif a.cmd == "drag": out = c.drag(a.x0, a.y0, a.x1, a.y1, a.button, a.steps)
    elif a.cmd == "key": out = c.key(a.name, a.mods)
    elif a.cmd == "type": c.type_text(a.text); out = c.status()
    elif a.cmd == "scroll": out = c.scroll(a.dy)
    elif a.cmd == "shot": out = {"screenshot": c.screenshot()}
    elif a.cmd == "call": out = c.call(a.method, **json.loads(a.json))
    json.dump(out, sys.stdout, indent=1)
    print()


if __name__ == "__main__":
    main()
