#!/usr/bin/env python3
"""Exercise the real desktop app through the real MCP stdio process.

Creates only isolated test artifacts; requires a display/Vulkan GPU and a build
with CARBON_SETTINGS_PATH/CARBON_RECOVERY_PATH isolation hooks. Never use this
to operate an existing user app. A passed run does not replace visual review.
"""
import argparse
import copy
import json
import math
import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import tempfile
import time


class Client:
    def __init__(self, process):
        self.process = process
        self.counter = 0

    def rpc(self, method, params=None, *, notification=False):
        self.counter += 1
        request = {"jsonrpc": "2.0", "method": method, "params": params or {}}
        if not notification:
            request["id"] = self.counter
        self.process.stdin.write(json.dumps(request, separators=(",", ":")).encode() + b"\n")
        self.process.stdin.flush()
        if notification:
            return None
        if not select.select([self.process.stdout], [], [], 45)[0]:
            raise RuntimeError(f"MCP response timeout: {method}")
        raw = self.process.stdout.readline()
        if not raw:
            raise RuntimeError(f"MCP process closed: {method}")
        response = json.loads(raw)
        if "error" in response:
            raise RuntimeError(f"JSON-RPC failure: {response['error']}")
        if response.get("id") != self.counter:
            raise RuntimeError("MCP response ID mismatch")
        return response["result"]

    def tool(self, name, arguments=None, *, expect_error=False):
        result = self.rpc("tools/call", {"name": name, "arguments": arguments or {}})
        actual = result["structuredContent"]
        if bool(result.get("isError")) != expect_error:
            raise RuntimeError(f"Unexpected {name} result: {actual}")
        return actual


def geometry_signature(status):
    return tuple(status[key] if not isinstance(status[key], list) else tuple(status[key])
                 for key in ("revision", "bodies", "faces", "edges", "triangles", "bounds_min", "bounds_max", "undo_depth"))


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", default="build/carbon")
    parser.add_argument("--fixture", default="")
    parser.add_argument("--output-dir", default="")
    args = parser.parse_args()
    binary = Path(args.binary).resolve(strict=True)
    fixture = Path(args.fixture).resolve(strict=True) if args.fixture else None
    if args.output_dir:
        output = Path(args.output_dir).resolve()
        output.mkdir(mode=0o700, parents=True, exist_ok=False)
    else:
        output = Path(tempfile.mkdtemp(prefix="carbon-live-mcp-"))
    ipc = output / "ipc"
    ipc.mkdir(mode=0o700)
    env = os.environ.copy()
    env.update({"CARBON_AGENT_SOCKET": str(ipc / "control.sock"),
                "CARBON_SETTINGS_PATH": str(output / "settings"),
                "CARBON_RECOVERY_PATH": str(output / "recovery.6pr"),
                "XDG_CONFIG_HOME": str(output / "config"), "XDG_DATA_HOME": str(output / "data"),
                "XDG_CACHE_HOME": str(output / "cache")})
    server_script = Path(__file__).with_name("carbon_mcp.py").resolve()
    records = {"binary": str(binary), "output": str(output), "fixture": str(fixture or ""), "checks": []}
    app = server = None
    print(f"Live MCP artifacts: {output}", flush=True)
    try:
        with (output / "app.log").open("wb") as app_log, (output / "mcp.log").open("wb") as mcp_log:
            started = time.monotonic()
            app = subprocess.Popen([str(binary)], cwd=output, env=env, stdout=app_log, stderr=subprocess.STDOUT)
            server = subprocess.Popen([sys.executable, str(server_script)], cwd=output, env=env,
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=mcp_log)
            client = Client(server)
            client.rpc("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                       "clientInfo": {"name": "carbon-live-smoke", "version": "1"}})
            client.rpc("notifications/initialized", notification=True)
            tools = client.rpc("tools/list")["tools"]
            require(len(tools) >= 21, "Incomplete tool listing")
            deadline = time.monotonic() + 40
            while True:
                require(app.poll() is None, "Carbon exited before becoming ready; inspect app.log")
                response = client.rpc("tools/call", {"name": "carbon_status", "arguments": {}})
                if not response.get("isError"):
                    baseline = response["structuredContent"]
                    break
                require(time.monotonic() < deadline, "Carbon did not expose a ready socket")
                time.sleep(0.1)
            records["seconds_to_agent_ready"] = time.monotonic() - started
            records["initial_status"] = baseline
            require(baseline["bodies"] >= 1, "No initial reference cube")
            records["checks"].append("stdio initialize/list/status from live app")

            measured = client.tool("carbon_measure", {"points": [[0, 0, 0], [1, 2, 2]], "units": "mm"})
            require(math.isclose(measured["distance_mm"], 3), "Point measurement wrong")
            client.tool("carbon_catalog", {"query": "40", "offset": 0, "limit": 3})
            client.tool("carbon_environment", {"ground": True, "denoise": True, "rotation": 25})
            client.tool("carbon_view", {"preset": "iso", "display": "rendered", "frame": "all", "grid": True, "layout": 1})
            records["checks"].append("measurement/catalog/environment/rendered view")

            created = client.tool("carbon_primitive", {"kind": "box", "dimensions": [20, 10, 5],
                                   "units": "mm", "expected_revision": baseline["revision"]})
            status = client.tool("carbon_status")
            require(status["bodies"] == baseline["bodies"] + 1, "Primitive did not add one body")
            client.tool("carbon_primitive", {"kind": "box", "dimensions": [1, 1, 1], "units": "mm",
                        "expected_revision": baseline["revision"]}, expect_error=True)
            require(geometry_signature(client.tool("carbon_status")) == geometry_signature(status), "Stale edit mutated geometry")
            records["checks"].append("primitive and stale revision rejection")

            bodies = client.tool("carbon_entities", {"kind": "body", "limit": 500})["entities"]
            body = next(entry for entry in bodies if entry["id"] == 0)
            lo, hi = body["bounds_min"], body["bounds_max"]
            hole = {"type": "hole", "units": "mm", "targets": [0], "diameter": 2,
                    "origin": [(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, hi[2]],
                    "normal": [0, 0, 1], "through": True}
            client.tool("carbon_geometry", {"operation": hole, "preview": True, "expected_revision": status["revision"]})
            require(geometry_signature(client.tool("carbon_status")) == geometry_signature(status), "Preview mutated geometry")
            invalid = dict(hole, diameter=-1)
            client.tool("carbon_geometry", {"operation": invalid, "preview": True,
                        "expected_revision": status["revision"]}, expect_error=True)
            require(geometry_signature(client.tool("carbon_status")) == geometry_signature(status), "Invalid preview mutated geometry")
            committed = client.tool("carbon_geometry", {"operation": hole, "expected_revision": status["revision"]})
            after_cut = client.tool("carbon_status")
            require(after_cut["undo_depth"] == status["undo_depth"] + 1, "Commit did not create one undo entry")
            require(after_cut["triangles"] != status["triangles"], "Hole did not change geometry")
            undone = client.tool("carbon_undo", {"expected_revision": committed["revision"]})
            require(client.tool("carbon_status")["triangles"] == status["triangles"], "Undo did not restore geometry")
            client.tool("carbon_redo", {"expected_revision": undone["revision"]})
            status = client.tool("carbon_status")
            require(status["triangles"] == after_cut["triangles"], "Redo did not restore cut")
            records["checks"].append("valid/invalid preview, one-step commit, undo/redo")

            client.tool("carbon_select", {"kind": "body", "ids": [0], "expected_revision": status["revision"]})
            selected_measure = client.tool("carbon_measure")
            require(selected_measure["basis"] == "mesh vertex coordinates", "Measure hid representation boundary")
            client.tool("carbon_material", {"ids": [0], "preset": 3, "expected_revision": status["revision"]})
            status = client.tool("carbon_status")
            client.tool("carbon_command", {"name": "line", "expected_revision": status["revision"]})
            client.tool("carbon_command", {"number": "12", "enter": False, "expected_revision": status["revision"]})
            client.tool("carbon_cancel")
            require(not client.tool("carbon_status")["busy"], "Manual command did not cancel")
            records["checks"].append("selection/material/manual begin-input-cancel")

            status = client.tool("carbon_status")
            for extension in ("stl", "ply", "obj", "off", "glb", "3mf"):
                target = output / f"edited.{extension}"
                client.tool("carbon_save_copy", {"path": str(target), "expected_revision": status["revision"]})
                require(target.is_file() and target.stat().st_size > 16, f"Export missing: {extension}")
                current = client.tool("carbon_status")
                require(current["file"] == status["file"] and current["dirty"] == status["dirty"], "Save Copy changed source binding/dirty state")
            client.tool("carbon_save_copy", {"path": str(output / "edited.stl"),
                        "expected_revision": status["revision"]}, expect_error=True)
            records["checks"].append("six real mesh exports and overwrite refusal; source/dirty preserved")

            def capture(name):
                prior = client.tool("carbon_status")["last_screenshot"]
                client.tool("carbon_screenshot")
                limit = time.monotonic() + 12
                while time.monotonic() < limit:
                    actual = client.tool("carbon_status")["last_screenshot"]
                    if actual and actual != prior:
                        path = Path(actual)
                        if not path.is_absolute():
                            path = output / path
                        with path.open("rb") as image:
                            header = image.read(24)
                        require(header[:8] == b"\x89PNG\r\n\x1a\n", "Screenshot is not PNG")
                        width, height = struct.unpack("!II", header[16:24])
                        require(width > 100 and height > 100, "Screenshot dimensions too small")
                        records[name] = {"path": str(path), "width": width, "height": height}
                        return
                    time.sleep(0.1)
                raise RuntimeError("Screenshot did not complete")

            capture("edited_screenshot")
            records["checks"].append("real rendered screenshot artifact")

            client.tool("carbon_ui", {"shortcuts": True, "material_drawer": False, "nurbs": False})
            capture("shortcuts_screenshot")
            client.tool("carbon_ui", {"shortcuts": False, "material_drawer": True, "gizmo_space": "world"})
            capture("environment_screenshot")
            client.tool("carbon_ui", {"material_drawer": False, "drawings": True})
            capture("drawing_panel_screenshot")
            status = client.tool("carbon_status")
            exported = client.tool("carbon_drawing", {"action": "start", "output_directory": str(output / "drawings"),
                                   "title": "MCP verification part", "png": True, "expected_revision": status["revision"]})
            require(exported["accepted"], "Drawing job was not accepted")
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline:
                exported = client.tool("carbon_drawing", {"action": "status"})
                if not exported["busy"]:
                    break
                time.sleep(0.1)
            require(exported["succeeded"] and not exported["busy"], f"Drawing export failed: {exported}")
            for name in ("drawings.pdf", "sheet-01.svg", "technical-studio-5k.svg", "technical-studio-5k.png", "verification.json"):
                require((output / "drawings" / name).is_file(), f"Missing actual drawing artifact: {name}")
            manifest = json.loads((output / "drawings" / "verification.json").read_text())
            require(len(manifest.get("technical_views", [])) == 4, "Expected four native technical views")
            for name in manifest["technical_views"]:
                source = output / "drawings" / name
                require(source.is_file(), f"Missing vector view {name}")
                with source.with_suffix(".png").open("rb") as image:
                    header = image.read(24)
                require(header[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack("!II", header[16:24]) == (5120, 2880), "Technical view is not native 5K")
            records["drawing_export"] = exported
            cancel_job = client.tool("carbon_drawing", {"action": "start", "output_directory": str(output / "cancelled-drawings"),
                                     "png": True, "expected_revision": status["revision"]})
            require(cancel_job["accepted"], "Cancellation test job not accepted")
            client.tool("carbon_drawing", {"action": "cancel"})
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                cancelled = client.tool("carbon_drawing", {"action": "status"})
                if not cancelled["busy"]:
                    break
                time.sleep(0.1)
            require(not cancelled["busy"], "Drawing cancellation did not finish")
            records["drawing_cancel"] = cancelled
            records["checks"].append("shortcuts/environment/drawing UI captures; real SVG/PDF/5K export and cancellation request")
            client.tool("carbon_ui", {"drawings": False})

            status = client.tool("carbon_status")
            native = client.tool("carbon_nurbs", {"action": "new", "width": 40, "height": 30, "units": "mm",
                                 "expected_revision": status["revision"]})
            require(native["count_u"] == 4 and native["count_v"] == 4 and native["display_linked"], "Native patch not published")
            original_poles = native["poles"]
            original_state = client.tool("carbon_status")
            point = original_poles[5]["position"][:]
            point[2] = 12
            changed = client.tool("carbon_nurbs", {"action": "set_pole", "index": 5, "position": point, "weight": 1.5,
                                  "units": "mm", "expected_revision": native["revision"]})
            require(changed["poles"][5]["position"][2] == 12 and changed["poles"][5]["weight"] == 1.5, "Pole edit missing")
            changed_state = client.tool("carbon_status")
            client.tool("carbon_undo", {"expected_revision": changed["revision"]})
            restored = client.tool("carbon_nurbs", {"action": "status"})
            require(restored["poles"] == original_poles, "Global undo did not restore native poles")
            restored_state = client.tool("carbon_status")
            require(restored_state["bounds_max"] == original_state["bounds_max"] and
                    restored_state["triangles"] == original_state["triangles"], "Native undo did not restore display geometry")
            client.tool("carbon_redo", {"expected_revision": restored["revision"]})
            redone = client.tool("carbon_nurbs", {"action": "status"})
            require(redone["poles"] == changed["poles"], "Global redo did not restore native poles")
            redone_state = client.tool("carbon_status")
            require(redone_state["bounds_max"] == changed_state["bounds_max"] and
                    redone_state["triangles"] == changed_state["triangles"], "Native redo did not restore display geometry")
            client.tool("carbon_nurbs", {"action": "set_pole", "index": 999, "position": [0, 0, 0], "units": "mm",
                        "expected_revision": redone["revision"]}, expect_error=True)
            require(client.tool("carbon_nurbs", {"action": "status"})["poles"] == changed["poles"], "Invalid pole edit changed native data")
            require(geometry_signature(client.tool("carbon_status")) == geometry_signature(redone_state), "Invalid pole edit changed geometry")
            native_path = output / "authored.carbon-surface"
            client.tool("carbon_nurbs", {"action": "save", "path": str(native_path), "expected_revision": redone["revision"]})
            require(native_path.is_file(), "Native source file missing")
            opened = client.tool("carbon_nurbs", {"action": "open", "path": str(native_path), "expected_revision": redone["revision"]})
            require(opened["poles"] == changed["poles"], "Native saved/reopened pole data differs")
            client.tool("carbon_ui", {"visible": False})
            translated = client.tool("carbon_geometry", {"operation": {"type": "transform", "units": "mm",
                                     "bodies": [opened["display_body"]], "matrix": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 20, 0, 0, 1]},
                                     "expected_revision": opened["revision"]})
            require(not client.tool("carbon_nurbs", {"action": "status"})["display_linked"], "Hidden UI preserved a stale native binding")
            client.tool("carbon_undo", {"expected_revision": translated["revision"]})
            native_undo = client.tool("carbon_nurbs", {"action": "status"})
            require(native_undo["display_linked"] and native_undo["poles"] == opened["poles"], "Hidden UI transform undo failed to restore native binding")
            client.tool("carbon_redo", {"expected_revision": native_undo["revision"]})
            native_redo = client.tool("carbon_nurbs", {"action": "status"})
            require(not native_redo["display_linked"] and native_redo["poles"] == opened["poles"], "Hidden UI transform redo restored a stale native binding")
            client.tool("carbon_ui", {"visible": True})
            before_publish = client.tool("carbon_status")
            opened = client.tool("carbon_nurbs", {"action": "publish", "expected_revision": native_redo["revision"]})
            require(client.tool("carbon_status")["bodies"] == before_publish["bodies"] + 1, "Native republish overwrote independently transformed mesh")
            client.tool("carbon_view", {"frame": "selection", "display": "shaded"})
            client.tool("carbon_ui", {"nurbs": True, "gizmo_space": "face"})
            capture("nurbs_screenshot")
            client.tool("carbon_ui", {"nurbs": False, "gizmo_space": "object"})
            client.tool("carbon_view", {"layout": 4, "frame": "all"})
            capture("four_views_screenshot")
            client.tool("carbon_view", {"layout": 1})
            records["native_nurbs"] = opened
            records["checks"].append("native patch/pole commit/global undo-redo/invalid edit/save-reopen; hidden UI transform binding undo-redo; append after detached edit; NURBS/four-view captures")

            if fixture:
                status = client.tool("carbon_status")
                loaded = client.tool("carbon_workshop", {"action": "load", "path": str(fixture),
                                     "expected_revision": status["revision"], "expected_record_revision": status["workshop_record_revision"]})
                require(loaded.get("report"), "Workshop report missing")
                document = client.tool("carbon_workshop", {"action": "document"})
                amended = copy.deepcopy(document["document"])
                amended["name"] += " — agent metadata verification"
                common = {"expected_revision": status["revision"], "expected_record_revision": document["record_revision"]}
                replaced = client.tool("carbon_workshop", {"action": "replace_document", "document": amended, **common})
                require(replaced["record_revision"] == document["record_revision"] + 1, "Structured edit did not create exactly one record revision")
                require(geometry_signature(client.tool("carbon_status")) == geometry_signature(status), "Structured metadata edit changed geometry")
                client.tool("carbon_workshop", {"action": "replace_document", "document": document["document"], **common}, expect_error=True)
                malformed = copy.deepcopy(amended)
                malformed["units"] = "ambiguous"
                common["expected_record_revision"] = replaced["record_revision"]
                client.tool("carbon_workshop", {"action": "replace_document", "document": malformed, **common}, expect_error=True)
                unchanged = client.tool("carbon_workshop", {"action": "document"})
                require(unchanged["record_revision"] == replaced["record_revision"] and unchanged["document"] == amended, "Invalid/stale metadata edit changed records")
                undone = client.tool("carbon_workshop", {"action": "undo_record", **common})
                require(client.tool("carbon_workshop", {"action": "document"})["document"] == document["document"], "Record undo did not restore document")
                common["expected_record_revision"] = undone["record_revision"]
                redone_record = client.tool("carbon_workshop", {"action": "redo_record", **common})
                require(client.tool("carbon_workshop", {"action": "document"})["document"] == amended, "Record redo did not restore document")
                common["expected_record_revision"] = redone_record["record_revision"]
                noop = client.tool("carbon_workshop", {"action": "replace_document", "document": amended, **common})
                require(noop["record_revision"] == redone_record["record_revision"], "Identical document made a spurious record undo")
                client.tool("carbon_workshop", {"action": "show_in_viewport", **common})
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline:
                    next_status = client.tool("carbon_status")
                    if next_status["revision"] != status["revision"]:
                        status = next_status
                        break
                    time.sleep(0.1)
                else:
                    raise RuntimeError("Workshop viewport materialization did not publish")
                records["workshop_status"] = status
                (output / "workshop-report.md").write_text(loaded["report"])
                client.tool("carbon_view", {"frame": "all", "display": "rendered"})
                capture("workshop_screenshot")
                records["checks"].append("real Workshop structured get/replace, stale/invalid atomic rejection, record undo-redo/noop and explicit viewport materialization")
                lights = json.loads(fixture.read_text()).get("lights", [])
                if lights:
                    status = client.tool("carbon_status")
                    off = client.tool("carbon_workshop", {"action": "light", "instance": lights[0]["instance"],
                                      "enabled": False, "expected_revision": status["revision"], "expected_record_revision": status["workshop_record_revision"]})
                    require(off["report"] != loaded["report"], "Light toggle did not change recorded validation report")
                    capture("light_off_screenshot")
                    status = client.tool("carbon_status")
                    client.tool("carbon_workshop", {"action": "undo_light", "expected_revision": status["revision"], "expected_record_revision": status["workshop_record_revision"]})
                    capture("light_restored_screenshot")
                    records["checks"].append("recorded electrical emitter off/undo and actual screenshots")

            records["final_status"] = client.tool("carbon_status")
            records["passed"] = True
            (output / "result.json").write_text(json.dumps(records, indent=2))
            print(json.dumps({"passed": True, "checks": records["checks"], "output": str(output)}, indent=2), flush=True)
    except Exception as error:
        records["passed"] = False
        records["error"] = str(error)
        (output / "result.json").write_text(json.dumps(records, indent=2))
        print(f"Live MCP smoke FAILED: {error}. Artifacts: {output}", file=sys.stderr, flush=True)
        return 1
    finally:
        for process in (server, app):
            if process and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
