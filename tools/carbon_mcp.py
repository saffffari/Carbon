#!/usr/bin/env python3
"""Carbon's dependency-free local MCP stdio server. See docs/MCP.md.

stdout contains only newline-delimited MCP JSON-RPC; the app connection is a
different, length-prefixed local protocol. No network or synthetic app fallback.
"""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import socket
import stat
import struct
import sys
import time
import uuid

MAX_FRAME = 1024 * 1024
PROTOCOL_VERSIONS = ("2025-11-25", "2025-06-18", "2025-03-26")


class ProtocolError(ValueError):
    def __init__(self, code: int, message: str):
        super().__init__(message)
        self.code = code


class AppError(RuntimeError):
    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code


def object_schema(properties=None, required=(), *, extra=False):
    return {"type": "object", "properties": properties or {},
            "required": list(required), "additionalProperties": extra}


def number(description="", **limits):
    return {"type": "number", "description": description, **limits}


def string(description="", **options):
    return {"type": "string", "description": description, "maxLength": 4096, **options}


REVISION = {"type": "integer", "minimum": 0, "maximum": 9007199254740991,
            "description": "Current geometry revision from carbon_status; stale mutations fail."}
RECORD_REVISION = {**REVISION, "description": "Current Workshop record_revision from carbon_workshop document or workshop_record_revision from carbon_status."}
BOOL = {"type": "boolean"}
IDS = {"type": "array", "items": {"type": "integer", "minimum": 0,
        "maximum": 4294967294}, "maxItems": 10000}
POINT = {"type": "array", "items": number(), "minItems": 3, "maxItems": 3}
PAGING = {"offset": {"type": "integer", "minimum": 0},
          "limit": {"type": "integer", "minimum": 1, "maximum": 500}}


def tool(name, description, properties=None, required=(), *, readonly=False,
         idempotent=False, destructive=False):
    return {"name": name, "description": description,
            "inputSchema": object_schema(properties, required),
            "outputSchema": {"type": "object"},
            "annotations": {"readOnlyHint": readonly, "idempotentHint": idempotent,
                            "destructiveHint": destructive, "openWorldHint": False}}


TOOLS = [
    tool("carbon_status", "Inspect the live app, document revision, selection and supported commands. "
         "Read this before editing; capabilities are those reported by the running build.", readonly=True, idempotent=True),
    tool("carbon_ui", "Open/close real UI panels and choose face/world/object gizmo axes; empty arguments inspect panel state. "
         "Manual equivalents: Home, environment drawer, F8 Workshop, F7 drawings, F5 NURBS, and axis controls.",
         {"visible": BOOL, "shortcuts": BOOL, "material_drawer": BOOL, "workshop": BOOL, "drawings": BOOL, "nurbs": BOOL,
          "gizmo_space": string(enum=["face", "world", "object"])}, idempotent=True),
    tool("carbon_entities", "List live entities with stable IDs and pagination; manual equivalent: selection/inspector.",
         {"kind": string(enum=["body", "face", "edge", "point"]), **PAGING}, readonly=True, idempotent=True),
    tool("carbon_select", "Select existing IDs, using the same selection model as the viewport.",
         {"kind": string(enum=["body", "face", "edge", "point"]), "ids": IDS, "expected_revision": REVISION},
         ("kind", "ids", "expected_revision"), idempotent=True),
    tool("carbon_view", "Set viewport camera/display options; manual equivalent: viewport controls and Frame.",
         {"preset": string(enum=["front", "back", "right", "left", "top", "bottom", "iso"]),
          "display": string(enum=["wireframe", "ghosted", "shaded", "rendered"]),
          "frame": string(enum=["all", "selection"]), "ortho": BOOL, "grid": BOOL, "snap": BOOL,
          "layout": {"type": "integer", "enum": [1, 2, 4]}}, idempotent=True),
    tool("carbon_environment", "Set named environment controls available in the live build; manual equivalent: environment drawer.",
         {"hdri": {"type": "integer", "minimum": 0}, "rotation": number(minimum=0, maximum=360),
          "strength": number(minimum=0, maximum=3), "saturation": number(minimum=0, maximum=2),
          "fill": number(minimum=0, maximum=0.35), "backdrop": number(minimum=0, maximum=2),
          "ground": BOOL, "floor_size": number(minimum=0.1, maximum=10),
          "dome_height": number(minimum=0.25, maximum=4), "floor_level": number(minimum=-10, maximum=10),
          "denoise": BOOL}, idempotent=True),
    tool("carbon_open", "Open an existing local document with revision protection; manual equivalent: Open. "
         "Save a copy first if the current work must be retained.",
         {"path": string("Absolute local source path", minLength=1), "expected_revision": REVISION},
         ("path", "expected_revision"), destructive=True),
    tool("carbon_save_copy", "Save a new local copy in a format supported by Carbon; inspect the returned artifact. "
         "Imported source files must not be overwritten by default.",
         {"path": string("Absolute output path", minLength=1), "expected_revision": REVISION},
         ("path", "expected_revision")),
    tool("carbon_primitive", "Create a supported typed primitive; manual equivalent: primitive command with numeric dimensions.",
         {"kind": string(enum=["box", "cylinder", "sphere", "cone", "plane"]),
          "dimensions": {"type": "array", "items": number(exclusiveMinimum=0), "minItems": 3, "maxItems": 3},
          "units": string("Explicit dimension units", enum=["mm", "in", "m"]), "expected_revision": REVISION},
         ("kind", "dimensions", "units", "expected_revision")),
    tool("carbon_geometry", "Preview or commit a typed Photon Geometry operation validated by the live app. "
         "Use the typed operation contract in docs/MCP.md; preview validates without changing the document. A commit is one undo step.",
         {"operation": {"type": "object", "description": "Typed operation accepted by the running build; no code strings."},
          "preview": BOOL, "expected_revision": REVISION}, ("operation", "expected_revision")),
    tool("carbon_command", "Begin a manual command by name; later calls can supply a numeric-entry string and enter=true. "
         "This uses the same sketch/frame command path as the UI; inspect returned hint and active state for the next input.",
         {"name": string(enum=["move", "copy", "rotate", "rotate3d", "scale", "scale1d", "pushpull", "hole", "pocket", "chamfer", "union", "subtract", "intersect", "split", "mirror", "linear_pattern", "circular_pattern", "sketch", "line", "rectangle", "circle", "slot", "arc", "offset", "trim", "extrude", "rail", "bracket", "mount", "gap", "angle", "cube", "cap", "foot", "profile"]),
          "number": string("Same numeric-entry text as the manual command, not program code", maxLength=128),
          "enter": BOOL, "expected_revision": REVISION}, ("expected_revision",)),
    tool("carbon_cancel", "Cancel the app's active disposable preview/manual command; manual equivalent: Escape. "
         "Does not interrupt a synchronous operation that has already committed.", idempotent=True),
    tool("carbon_undo", "Undo one committed edit via the same command as the manual UI.",
         {"expected_revision": REVISION}, ("expected_revision",)),
    tool("carbon_redo", "Redo one committed edit via the same command as the manual UI.",
         {"expected_revision": REVISION}, ("expected_revision",)),
    tool("carbon_input", "Inject one pointer or keyboard event through the same GLFW/ImGui callbacks the window "
         "system uses: move, button (down/up), key (down/up, by name), text (printable ASCII), scroll, or release "
         "(hand the pointer back). Coordinates are logical window pixels from the top-left. One event per call; the "
         "app services one call per frame. This exercises the real pick/marquee/command/numeric-entry paths.",
         {"action": string(enum=["move", "button", "key", "text", "scroll", "release"]),
          "x": number(), "y": number(),
          "world": {"type": "array", "items": number(), "minItems": 3, "maxItems": 3,
                    "description": "Scene-unit point projected through the live camera; overrides x/y"}, "button": {"type": "integer", "minimum": 0, "maximum": 7},
          "down": BOOL, "key": string("Key name: a single printable character or enter, escape, tab, backspace, delete, space, left, right, up, down, home, end, shift, ctrl, alt, f1..f12", maxLength=16),
          "mods": {"type": "integer", "minimum": 0, "maximum": 15, "description": "GLFW modifier bits: 1 shift, 2 ctrl, 4 alt, 8 super"},
          "text": string("Printable ASCII to type", minLength=1, maxLength=256),
          "dy": number()}, ("action",)),
    tool("carbon_screenshot", "Queue a real screenshot. The response is pending; query carbon_status.last_screenshot "
         "after a rendered frame to obtain the actual artifact path. No fabricated image or fixture.", readonly=True),
    tool("carbon_drawing", "Use the real technical drawing exporter: show panel, start a visible-mesh snapshot export, "
         "poll status, or cancel the background job. Start only acknowledges acceptance; verify succeeded and actual files. "
         "Identity/title/stamp fields are optional and blank by default. Manual equivalent: F7 export panel.",
         {"action": string(enum=["show", "start", "status", "cancel"]), "output_directory": string(),
          "title": string(), "client": string(), "studio": string(), "revision_label": string(),
          "stamp_path": string(), "notes": string(), "png": BOOL, "expected_revision": REVISION}),
    tool("carbon_nurbs", "Author the current native untrimmed rational NURBS patch. Actions new/open/set_pole/publish "
         "commit the native patch and derived open display mesh through the manual NURBS editor path. "
         "Save writes a new .carbon-surface file; status returns paginated poles. No trimmed B-rep editing or STEP export.",
         {"action": string(enum=["panel", "status", "new", "open", "save", "set_pole", "publish"]),
          "path": string(), "width": number(exclusiveMinimum=0), "height": number(exclusiveMinimum=0),
          "units": string(enum=["mm", "in", "m"]), "index": {"type": "integer", "minimum": 0},
          "position": POINT, "weight": number(exclusiveMinimum=0), "new_surface": BOOL,
          **PAGING, "expected_revision": REVISION}, ("action",)),
    tool("carbon_measure", "Measure explicit points or current selection in document units; manual equivalent: Measure.",
         {"points": {"type": "array", "items": POINT, "minItems": 2, "maxItems": 2},
          "units": string("Required with points; omit points to measure selected geometry", enum=["mm", "in", "m"])},
         readonly=True, idempotent=True),
    tool("carbon_workshop", "Inspect or atomically replace the structured Workshop document, load/save a copy, snapshot the frame, "
         "materialize in the viewport, or edit lights and undo/redo records. Mutations require both current geometry and record revisions. "
         "Document replacement validates structure with one record undo; audit findings are returned and old display geometry remains until explicit materialization.",
         {"action": string(enum=["show", "report", "document", "replace_document", "load", "snapshot", "save_copy", "show_in_viewport", "light", "undo_light", "redo_light", "undo_record", "redo_record"]), "path": string(),
          "instance": {"type": "integer", "minimum": 1, "maximum": 9007199254740991}, "enabled": BOOL,
          "source_solid": {"type": "integer", "minimum": 0, "maximum": 4294967294},
          "document": {"type": "object", "description": "Complete structured document obtained from action=document; edit its typed fields then replace with both revisions."},
          "expected_revision": REVISION, "expected_record_revision": RECORD_REVISION}, ("action",)),
    tool("carbon_catalog", "Search the local catalog browser; return definition IDs, part numbers, names and ready asset counts. "
         "This changes the browser filter and does not fetch or invent current online prices.",
         {"query": string(), **PAGING}, idempotent=True),
    tool("carbon_tree", "The component tree of the assembly shown in the viewport (one tree: a child is carried by its parent; "
         "each component is held rigid, revolute or slider inside its parent). status returns the rows, the active component, "
         "the selection and this frame's click targets in window pixels for carbon_input. activate makes a component the one "
         "being worked on (instance 0 is the assembly); hold declares how a component is held, where it is now, optionally "
         "moving it under another holder; value turns or slides it (refused outside its limits); reparent never moves anything.",
         {"action": string(enum=["status", "activate", "select", "open", "visible", "hold", "value", "limit", "reparent"]),
          "instance": {"type": "integer", "minimum": 0, "maximum": 9007199254740991},
          "holder": {"type": "integer", "minimum": 0, "maximum": 9007199254740991},
          "kind": string(enum=["rigid", "revolute", "slider"]),
          "origin": POINT, "axis": POINT, "value": number("Degrees or millimetres from where the link was declared"),
          "lower": number(), "upper": number(), "add": BOOL, "open": BOOL, "visible": BOOL,
          "stack": string("A stack row's key, to open or close it", maxLength=256),
          "expected_revision": REVISION}, ("action",)),
    tool("carbon_part", "Sketch features through the same functions as the SKETCH / FEATURES panel: status returns the open "
         "sketch (entities, relation rows, degrees of freedom), the feature list, and this frame's click targets (plane squares, "
         "chips, rows) in window pixels for carbon_input. sketch pins a work plane; relation adds one row in the panel's grammar; "
         "set retypes a committed feature's dimension, depth, mode or name and replays the list. A refused relation or a failed "
         "replay changes nothing. Arcs and tangency are not solved.",
         {"action": string(enum=["status", "sketch", "relation", "discard", "apply", "edit_sketch", "set", "remove", "save", "open"]),
          "plane": string(enum=["xy", "xz", "yz"]),
          "face": {"type": "integer", "minimum": 0, "maximum": 4294967294},
          "offset": number("Plane offset along its normal"), "units": string(enum=["mm", "in", "m"]),
          "row": string("One relation, e.g. 'distance L1 40' or 'equal L1 L3'", maxLength=256),
          "feature": {"type": "integer", "minimum": 1, "maximum": 4294967294},
          "relation": {"type": "integer", "minimum": 1, "maximum": 4294967294},
          "value": number(), "distance": number(), "through": BOOL,
          "mode": string(enum=["new", "add", "cut", "intersect"]), "name": string(maxLength=64),
          "path": string("Absolute .carbon-part path", minLength=1), "expected_revision": REVISION}, ("action",)),
    tool("carbon_material", "Apply a live material preset to selected IDs; manual equivalent: material inspector.",
         {"ids": IDS, "preset": {"type": "integer", "minimum": 0}, "expected_revision": REVISION},
         ("ids", "preset", "expected_revision")),
]
TOOL_BY_NAME = {entry["name"]: entry for entry in TOOLS}


def validate(value, schema, path="arguments", depth=0):
    """Validate the deliberately small JSON Schema subset used by our tool list."""
    if depth > 64:
        raise ProtocolError(-32602, f"{path}: nesting limit exceeded")
    kind = schema.get("type")
    matches = {"object": isinstance(value, dict), "array": isinstance(value, list),
               "string": isinstance(value, str), "boolean": isinstance(value, bool),
               "integer": isinstance(value, int) and not isinstance(value, bool),
               "number": isinstance(value, (int, float)) and not isinstance(value, bool)}
    if kind and not matches.get(kind, False):
        raise ProtocolError(-32602, f"{path}: expected {kind}")
    if "enum" in schema and value not in schema["enum"]:
        raise ProtocolError(-32602, f"{path}: unsupported value")
    if kind in ("integer", "number"):
        if (isinstance(value, float) and not math.isfinite(value)) or abs(value) > 1e100:
            raise ProtocolError(-32602, f"{path}: finite bounded number required")
        for bound, compare in (("minimum", lambda a, b: a < b), ("maximum", lambda a, b: a > b),
                               ("exclusiveMinimum", lambda a, b: a <= b)):
            if bound in schema and compare(value, schema[bound]):
                raise ProtocolError(-32602, f"{path}: outside allowed range")
    if kind == "string":
        if len(value) < schema.get("minLength", 0) or len(value) > schema.get("maxLength", MAX_FRAME):
            raise ProtocolError(-32602, f"{path}: invalid string length")
        if "\0" in value:
            raise ProtocolError(-32602, f"{path}: NUL characters are not allowed")
    if kind == "array":
        if len(value) < schema.get("minItems", 0) or len(value) > schema.get("maxItems", 65536):
            raise ProtocolError(-32602, f"{path}: invalid array length")
        for i, entry in enumerate(value):
            validate(entry, schema.get("items", {}), f"{path}[{i}]", depth + 1)
    if kind == "object":
        properties = schema.get("properties", {})
        for key in schema.get("required", ()):
            if key not in value:
                raise ProtocolError(-32602, f"{path}: missing {key}")
        if schema.get("additionalProperties") is False:
            unknown = value.keys() - properties.keys()
            if unknown:
                raise ProtocolError(-32602, f"{path}: unknown field {sorted(unknown)[0]}")
        for key, entry in value.items():
            if key in properties:
                validate(entry, properties[key], f"{path}.{key}", depth + 1)


def strict_loads(data):
    def pairs(entries):
        result = {}
        for key, value in entries:
            if key in result:
                raise ValueError("Duplicate JSON object key")
            result[key] = value
        return result

    def constant(_):
        raise ValueError("Non-finite JSON number")

    value = json.loads(data, object_pairs_hook=pairs, parse_constant=constant)
    nodes = 0

    def check(entry, depth=0):
        nonlocal nodes
        nodes += 1
        if depth > 64 or nodes > 65536:
            raise ValueError("JSON complexity limit exceeded")
        if isinstance(entry, str):
            entry.encode("utf-8", errors="strict")
        elif isinstance(entry, float) and not math.isfinite(entry):
            raise ValueError("Non-finite JSON number")
        elif isinstance(entry, dict):
            for key, child in entry.items():
                key.encode("utf-8", errors="strict")
                check(child, depth + 1)
        elif isinstance(entry, list):
            for child in entry:
                check(child, depth + 1)
    check(value)
    return value


def json_bytes(value):
    return json.dumps(value, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode("utf-8")


class AppConnection:
    def __init__(self, path: str | None = None, timeout=30.0):
        self.path = path if path is not None else os.environ.get("CARBON_AGENT_SOCKET", "")
        self.timeout = timeout

    def _check_endpoint(self):
        if not self.path:
            raise AppError("app_unavailable", "No CARBON_AGENT_SOCKET configured. Launch Carbon with a private local socket.")
        target = Path(self.path)
        if (not target.is_absolute() or str(target) != self.path or os.path.normpath(self.path) != self.path or
                len(os.fsencode(self.path)) >= 108):
            raise AppError("invalid_socket", "Expected a normalized absolute Unix socket path shorter than 108 bytes.")
        try:
            parent, endpoint = target.parent.lstat(), target.lstat()
        except OSError as error:
            raise AppError("app_unavailable", f"No usable Carbon socket: {error.strerror}.") from error
        if (not stat.S_ISDIR(parent.st_mode) or parent.st_uid != os.getuid() or
                stat.S_IMODE(parent.st_mode) != 0o700 or not stat.S_ISSOCK(endpoint.st_mode) or
                endpoint.st_uid != os.getuid() or stat.S_IMODE(endpoint.st_mode) != 0o600):
            raise AppError("insecure_socket", "Carbon requires an owned 0700 parent and owned 0600 socket, without final symlinks.")

    def call(self, method, params):
        self._check_endpoint()
        request_id = uuid.uuid4().hex
        payload = json_bytes({"id": request_id, "method": method, "params": params})
        if not 0 < len(payload) <= MAX_FRAME:
            raise AppError("request_too_large", "App request exceeds 1 MiB.")
        deadline = time.monotonic() + self.timeout
        sent = False
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as connection:
                connection.settimeout(max(0.001, deadline - time.monotonic()))
                connection.connect(self.path)
                _, uid, _ = struct.unpack("3i", connection.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))
                if uid != os.getuid():
                    raise AppError("wrong_peer", "The socket peer is not the current user.")
                # A partial send can already deliver a complete request; never auto-retry.
                sent = True
                connection.sendall(struct.pack("!I", len(payload)) + payload)

                def read_exact(count):
                    chunks = bytearray()
                    while len(chunks) < count:
                        remaining = deadline - time.monotonic()
                        if remaining <= 0:
                            raise TimeoutError("App deadline expired")
                        connection.settimeout(remaining)
                        part = connection.recv(count - len(chunks))
                        if not part:
                            raise AppError("truncated_response", "Carbon closed an incomplete response. Query status before retrying a mutation.")
                        chunks.extend(part)
                    return bytes(chunks)

                length, = struct.unpack("!I", read_exact(4))
                if not 0 < length <= MAX_FRAME:
                    raise AppError("invalid_response", "Carbon returned an invalid frame size. Query status before retrying a mutation.")
                response = strict_loads(read_exact(length).decode("utf-8", errors="strict"))
        except AppError:
            raise
        except (OSError, ValueError, RecursionError) as error:
            suffix = " Outcome may be unknown; query carbon_status before retrying a mutation." if sent else ""
            raise AppError("app_timeout" if isinstance(error, TimeoutError) else "app_transport_error",
                           f"Carbon app connection failed: {error}.{suffix}") from error
        if not isinstance(response, dict):
            raise AppError("invalid_response", "Carbon returned a non-object response.")
        if "error" in response:
            error = response["error"]
            if not isinstance(error, dict):
                raise AppError("invalid_response", "Carbon returned a malformed error.")
            raise AppError(str(error.get("code", "app_error")), str(error.get("message", "Application transport error")))
        if response.get("id") != request_id or "result" not in response:
            raise AppError("invalid_response", "Carbon response ID/result did not match. Query status before retrying a mutation.")
        result = response["result"]
        if not isinstance(result, dict):
            raise AppError("invalid_result", "Carbon tool result must be a JSON object.")
        return result


def rpc_error(request_id, code, message):
    return {"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": message}}


class Server:
    def __init__(self, app=None):
        self.app = app if app is not None else AppConnection()
        self.initialized = False
        self.ready = False

    def dispatch(self, request):
        request_id = request.get("id") if isinstance(request, dict) else None
        try:
            if (not isinstance(request, dict) or request.get("jsonrpc") != "2.0" or
                    not isinstance(request.get("method"), str)):
                raise ProtocolError(-32600, "Expected one JSON-RPC 2.0 request or notification")
            if "id" in request and not (isinstance(request_id, str) or
                    isinstance(request_id, int) and not isinstance(request_id, bool) and
                    abs(request_id) <= 9007199254740991):
                request_id = None
                raise ProtocolError(-32600, "Request ID must be a string or safe integer")
            method, params = request["method"], request.get("params", {})
            if not isinstance(params, dict):
                raise ProtocolError(-32602, "params must be an object")
            if "id" not in request:
                if method == "notifications/initialized" and self.initialized:
                    self.ready = True
                # Notifications, including cancellation of already synchronous
                # work, never get responses. No in-flight cancellation guarantee.
                return None
            if method == "initialize":
                if self.initialized:
                    raise ProtocolError(-32600, "Server is already initialized")
                if (not isinstance(params.get("protocolVersion"), str) or
                        not isinstance(params.get("capabilities"), dict) or
                        not isinstance(params.get("clientInfo"), dict) or
                        not isinstance(params["clientInfo"].get("name"), str) or
                        not isinstance(params["clientInfo"].get("version"), str)):
                    raise ProtocolError(-32602, "initialize needs protocolVersion, capabilities, and clientInfo name/version")
                version = params["protocolVersion"]
                if version not in PROTOCOL_VERSIONS:
                    version = PROTOCOL_VERSIONS[0]
                self.initialized = True
                result = {"protocolVersion": version, "capabilities": {"tools": {"listChanged": False}},
                          "serverInfo": {"name": "carbon-local", "version": "1.0.0"},
                          "instructions": "Inspect carbon_status first. Use current expected_revision on mutations. "
                          "Tools operate the actual local app. No automatic retries after uncertain mutations."}
            elif method == "ping":
                result = {}
            elif not self.ready:
                raise ProtocolError(-32000, "Complete initialize and notifications/initialized before using tools")
            elif method == "tools/list":
                if params.get("cursor") not in (None, ""):
                    raise ProtocolError(-32602, "Unknown tools cursor; this server returns the complete bounded tool list")
                result = {"tools": TOOLS}
            elif method == "tools/call":
                name, arguments = params.get("name"), params.get("arguments", {})
                if not isinstance(name, str) or name not in TOOL_BY_NAME:
                    raise ProtocolError(-32602, "Unknown Carbon tool")
                validate(arguments, TOOL_BY_NAME[name]["inputSchema"])
                if name == "carbon_drawing":
                    action = arguments.get("action", "status")
                    if action != "start" and set(arguments) - {"action"}:
                        raise ProtocolError(-32602, "Only drawing start accepts export options")
                    if action == "start" and (not arguments.get("output_directory") or "expected_revision" not in arguments):
                        raise ProtocolError(-32602, "Drawing start requires output_directory and expected_revision")
                if name == "carbon_nurbs":
                    action = arguments["action"]
                    fields = {"panel": set(), "status": {"offset", "limit"},
                              "new": {"width", "height", "units", "expected_revision"},
                              "open": {"path", "expected_revision"}, "save": {"path", "expected_revision"},
                              "set_pole": {"index", "position", "weight", "units", "expected_revision"},
                              "publish": {"new_surface", "expected_revision"}}
                    if set(arguments) - fields[action] - {"action"}:
                        raise ProtocolError(-32602, "Unsupported parameter for this NURBS action")
                    required = {"new": {"width", "height", "units"}, "open": {"path"}, "save": {"path"},
                                "set_pole": {"index", "position", "units"}}.get(action, set())
                    if action not in ("panel", "status"):
                        required = required | {"expected_revision"}
                    if required - set(arguments):
                        raise ProtocolError(-32602, "Missing NURBS action parameter: " + sorted(required - set(arguments))[0])
                if name == "carbon_workshop":
                    action = arguments["action"]
                    allowed = {"action"}
                    required = set()
                    if action not in ("show", "report", "document"):
                        required |= {"expected_revision", "expected_record_revision"}
                    if action in ("load", "save_copy"):
                        required.add("path")
                    if action == "replace_document":
                        required.add("document")
                    if action == "light":
                        required |= {"instance", "enabled"}
                        allowed.add("source_solid")
                    if required - set(arguments):
                        raise ProtocolError(-32602, "Missing Workshop action parameter: " + sorted(required - set(arguments))[0])
                    if set(arguments) - allowed - required:
                        raise ProtocolError(-32602, "Unsupported parameter for this Workshop action")
                if name == "carbon_measure" and "points" in arguments and "units" not in arguments:
                    raise ProtocolError(-32602, "Explicit units required when measuring points")
                try:
                    actual = self.app.call(name, arguments)
                except AppError as error:
                    actual = {"ok": False, "error": {"code": error.code, "message": str(error)}}
                is_error = (actual.get("ok") is False or actual.get("success") is False or
                            actual.get("validated") is False or "error" in actual)
                result = {"content": [{"type": "text", "text": json_bytes(actual).decode("utf-8")}],
                          "structuredContent": actual, "isError": is_error}
            else:
                raise ProtocolError(-32601, "Method not found")
            return {"jsonrpc": "2.0", "id": request_id, "result": result}
        except ProtocolError as error:
            if isinstance(request, dict) and "id" not in request and isinstance(request.get("method"), str):
                return None
            return rpc_error(request_id, error.code, str(error))

    def serve(self, input_stream, output_stream):
        while True:
            raw = input_stream.readline(MAX_FRAME + 2)
            if not raw:
                return
            if len(raw) > MAX_FRAME + 1:
                output_stream.write(json_bytes(rpc_error(None, -32600, "MCP line exceeds 1 MiB; closing connection")) + b"\n")
                output_stream.flush()
                return
            try:
                if not raw.endswith(b"\n"):
                    raise ValueError("Incomplete newline-delimited MCP message")
                request = strict_loads(raw.decode("utf-8", errors="strict"))
                response = self.dispatch(request)
            except (ValueError, RecursionError) as error:
                response = rpc_error(None, -32700, f"Invalid JSON: {error}")
            if response is not None:
                payload = json_bytes(response)
                # MCP wraps the app object both as text and structuredContent.
                # Keep this bounded separately from the 1 MiB app frame.
                if len(payload) > 3 * MAX_FRAME:
                    payload = json_bytes(rpc_error(response.get("id"), -32603,
                        "Response exceeds MCP size limit; query status before retrying a mutation"))
                output_stream.write(payload + b"\n")
                output_stream.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--socket", default=None, help="Override CARBON_AGENT_SOCKET (local Unix path only)")
    parser.add_argument("--timeout", type=float, default=30, help="Total app-call timeout in seconds (0.1..120)")
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or not 0.1 <= args.timeout <= 120:
        parser.error("--timeout must be between 0.1 and 120 seconds")
    try:
        Server(AppConnection(args.socket, args.timeout)).serve(sys.stdin.buffer, sys.stdout.buffer)
    except BrokenPipeError:
        return 0
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
