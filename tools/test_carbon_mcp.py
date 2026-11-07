#!/usr/bin/env python3
"""Protocol/transport unit tests. Fake app fixtures are explicitly not UI tests."""
import io
import json
import os
from pathlib import Path
import socket
import struct
import tempfile
import threading
import time
import unittest

import carbon_mcp as mcp


def request(method, params=None, request_id=1):
    return {"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}}


def initialize(server, version="2025-11-25"):
    result = server.dispatch(request("initialize", {"protocolVersion": version, "capabilities": {},
                             "clientInfo": {"name": "unit-test", "version": "1"}}))
    server.dispatch({"jsonrpc": "2.0", "method": "notifications/initialized"})
    return result


class FakeApp:
    def __init__(self, result=None):
        self.result = result if result is not None else {"ok": True, "revision": 7}
        self.calls = []

    def call(self, method, params):
        self.calls.append((method, params))
        return self.result


class ProtocolTests(unittest.TestCase):
    def setUp(self):
        self.app = FakeApp()
        self.server = mcp.Server(self.app)

    def test_initialization_and_negotiation(self):
        result = initialize(self.server, "future-version")["result"]
        self.assertEqual(result["protocolVersion"], mcp.PROTOCOL_VERSIONS[0])
        self.assertEqual(result["capabilities"], {"tools": {"listChanged": False}})
        self.assertEqual(self.server.dispatch(request("ping"))["result"], {})
        self.assertIn("error", initialize(self.server))

    def test_ping_before_initialize(self):
        self.assertEqual(self.server.dispatch(request("ping"))["result"], {})

    def test_tools_require_initialized_notification(self):
        self.assertIn("error", self.server.dispatch(request("tools/list")))
        self.server.dispatch(request("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                                                  "clientInfo": {"name": "test", "version": "1"}}))
        self.assertIn("error", self.server.dispatch(request("tools/list")))

    def test_tools_list_and_invalid_cursor(self):
        initialize(self.server)
        tools = self.server.dispatch(request("tools/list"))["result"]["tools"]
        self.assertEqual(len(tools), 22)
        self.assertEqual(len({t["name"] for t in tools}), len(tools))
        for tool in tools:
            self.assertEqual(tool["inputSchema"]["type"], "object")
            self.assertFalse(tool["inputSchema"]["additionalProperties"])
        self.assertIn("error", self.server.dispatch(request("tools/list", {"cursor": "invented"})))

    def test_real_result_propagated(self):
        initialize(self.server)
        response = self.server.dispatch(request("tools/call", {"name": "carbon_status"}))["result"]
        self.assertEqual(self.app.calls, [("carbon_status", {})])
        self.assertEqual(response["structuredContent"], self.app.result)
        self.assertEqual(json.loads(response["content"][0]["text"]), self.app.result)
        self.assertFalse(response["isError"])

    def test_app_failure_is_tool_error(self):
        initialize(self.server)
        self.app.result = {"ok": False, "code": "stale_revision", "revision": 8}
        result = self.server.dispatch(request("tools/call", {"name": "carbon_status"}))["result"]
        self.assertTrue(result["isError"])
        self.assertEqual(result["structuredContent"]["revision"], 8)

    def test_failed_geometry_preview_is_error(self):
        initialize(self.server)
        self.app.result = {"ok": True, "validated": False}
        self.assertTrue(self.server.dispatch(request("tools/call", {"name": "carbon_status"}))["result"]["isError"])

    def test_no_app_error_is_explicit(self):
        self.server = mcp.Server(mcp.AppConnection(""))
        initialize(self.server)
        result = self.server.dispatch(request("tools/call", {"name": "carbon_status"}))["result"]
        self.assertTrue(result["isError"])
        self.assertEqual(result["structuredContent"]["error"]["code"], "app_unavailable")

    def test_unknown_tool_and_fields_rejected_before_app(self):
        initialize(self.server)
        for params in [{"name": "invented"}, {"name": "carbon_status", "arguments": {"unknown": 1}},
                       {"name": "carbon_select", "arguments": {"kind": "body", "ids": [0]}},
                       {"name": "carbon_environment", "arguments": {"rotation": 361}},
                       {"name": "carbon_view", "arguments": {"layout": 3}}]:
            self.assertIn("error", self.server.dispatch(request("tools/call", params)))
        self.assertEqual(self.app.calls, [])

    def test_correct_manual_numeric_string(self):
        initialize(self.server)
        args = {"number": "10.25", "enter": True, "expected_revision": 7}
        result = self.server.dispatch(request("tools/call", {"name": "carbon_command", "arguments": args}))
        self.assertIn("result", result)
        self.assertEqual(self.app.calls[-1], ("carbon_command", args))

    def test_nurbs_action_arguments(self):
        initialize(self.server)
        for arguments in ({"action": "new", "width": 10, "height": 10, "units": "mm"},
                          {"action": "status", "width": 10},
                          {"action": "set_pole", "index": 0, "expected_revision": 7}):
            response = self.server.dispatch(request("tools/call", {"name": "carbon_nurbs", "arguments": arguments}))
            self.assertIn("error", response)
        arguments = {"action": "new", "width": 10, "height": 10, "units": "mm", "expected_revision": 7}
        self.assertIn("result", self.server.dispatch(request("tools/call", {"name": "carbon_nurbs", "arguments": arguments})))
        self.assertEqual(self.app.calls, [("carbon_nurbs", arguments)])

    def test_invalid_shapes_and_boolean_ids(self):
        initialize(self.server)
        for args in [{"kind": "body", "ids": [True], "expected_revision": 7},
                     {"kind": "body", "ids": [1], "expected_revision": True},
                     {"kind": "body", "ids": [-1], "expected_revision": 7}]:
            self.assertIn("error", self.server.dispatch(request("tools/call", {"name": "carbon_select", "arguments": args})))
        for entry in [[], {}, {"jsonrpc": "1.0", "method": "ping", "id": 1},
                      {"jsonrpc": "2.0", "method": "ping", "id": True}]:
            self.assertIn("error", self.server.dispatch(entry))

    def test_workshop_action_revisions_and_document(self):
        initialize(self.server)
        for arguments in ({"action": "replace_document", "document": {}, "expected_revision": 7},
                          {"action": "replace_document", "expected_revision": 7, "expected_record_revision": 2},
                          {"action": "document", "enabled": True},
                          {"action": "light", "instance": 1, "expected_revision": 7, "expected_record_revision": 2},
                          {"action": "undo_record", "expected_revision": 7, "expected_record_revision": True}):
            self.assertIn("error", self.server.dispatch(request("tools/call", {"name": "carbon_workshop", "arguments": arguments})))
        self.assertEqual(self.app.calls, [])
        for arguments in ({"action": "document"},
                          {"action": "replace_document", "document": {"units": "mm", "definitions": []}, "expected_revision": 7, "expected_record_revision": 2},
                          {"action": "undo_record", "expected_revision": 7, "expected_record_revision": 3}):
            self.assertIn("result", self.server.dispatch(request("tools/call", {"name": "carbon_workshop", "arguments": arguments})))
            self.assertEqual(self.app.calls[-1], ("carbon_workshop", arguments))

    def test_ui_visibility_and_space(self):
        initialize(self.server)
        arguments = {"visible": False, "nurbs": False, "gizmo_space": "world"}
        self.assertIn("result", self.server.dispatch(request("tools/call", {"name": "carbon_ui", "arguments": arguments})))
        self.assertEqual(self.app.calls[-1], ("carbon_ui", arguments))
        self.assertIn("error", self.server.dispatch(request("tools/call", {"name": "carbon_ui", "arguments": {"visible": 0}})))

    def test_notifications_never_respond(self):
        for method in ["notifications/initialized", "notifications/cancelled", "unknown"]:
            self.assertIsNone(self.server.dispatch({"jsonrpc": "2.0", "method": method}))

    def test_unknown_method(self):
        initialize(self.server)
        self.assertEqual(self.server.dispatch(request("not-a-method"))["error"]["code"], -32601)

    def test_strict_json(self):
        for text in ['{"x":1,"x":2}', '{"x":NaN}', '{"x":1e1000}', '"\\ud800"', '[' * 66 + '0' + ']' * 66]:
            with self.assertRaises((ValueError, UnicodeError)):
                mcp.strict_loads(text)

    def test_stdio_only_json_and_eof(self):
        source = io.BytesIO(b'not json\n' + mcp.json_bytes(request("ping")) + b'\n')
        output = io.BytesIO()
        self.server.serve(source, output)
        messages = [json.loads(line) for line in output.getvalue().splitlines()]
        self.assertEqual(messages[0]["error"]["code"], -32700)
        self.assertEqual(messages[1]["result"], {})

    def test_stdio_oversize_and_truncation(self):
        for raw in [b'x' * (mcp.MAX_FRAME + 2), b'{"jsonrpc":"2.0"}']:
            output = io.BytesIO()
            self.server.serve(io.BytesIO(raw), output)
            self.assertEqual(len(output.getvalue().splitlines()), 1)
            self.assertIn("error", json.loads(output.getvalue()))


class SocketFixture:
    """One explicitly fake server response to exercise Python's real transport."""
    def __init__(self, reply=None, *, raw=None, delay=0):
        self.directory = tempfile.TemporaryDirectory(prefix="carbon-mcp-test-")
        self.path = str(Path(self.directory.name) / "test.sock")
        self.server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.server.bind(self.path)
        os.chmod(self.path, 0o600)
        self.server.listen(1)
        self.reply, self.raw, self.delay = reply, raw, delay
        self.seen = None
        self.failure = None
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        try:
            with self.server.accept()[0] as connection:
                def read(n):
                    output = b""
                    while len(output) < n:
                        output += connection.recv(n - len(output))
                    return output
                size, = struct.unpack("!I", read(4))
                self.seen = json.loads(read(size))
                if self.delay:
                    time.sleep(self.delay)
                    return
                if self.raw is not None:
                    wire = self.raw
                else:
                    body = mcp.json_bytes(self.reply(self.seen) if self.reply else
                                          {"id": self.seen["id"], "result": {"ok": True, "revision": 19}})
                    wire = struct.pack("!I", len(body)) + body
                # Deliberately fragment both header and payload.
                for offset in range(0, len(wire), 3):
                    connection.sendall(wire[offset:offset + 3])
        except Exception as error:
            self.failure = error

    def close(self):
        self.thread.join(1)
        self.server.close()
        self.directory.cleanup()
        if self.failure:
            raise self.failure


class TransportTests(unittest.TestCase):
    def test_fragmented_transport_result_and_actual_request(self):
        fixture = SocketFixture()
        try:
            result = mcp.AppConnection(fixture.path).call("carbon_status", {})
            self.assertEqual(result, {"ok": True, "revision": 19})
            self.assertEqual(fixture.seen["method"], "carbon_status")
        finally:
            fixture.close()

    def test_mismatched_response_id(self):
        fixture = SocketFixture(lambda _: {"id": "wrong", "result": {"ok": True}})
        try:
            with self.assertRaisesRegex(mcp.AppError, "ID/result"):
                mcp.AppConnection(fixture.path).call("carbon_status", {})
        finally:
            fixture.close()

    def test_truncated_and_oversized_response(self):
        for wire in [b'\0\0', struct.pack("!I", mcp.MAX_FRAME + 1), struct.pack("!I", 20) + b'{}']:
            fixture = SocketFixture(raw=wire)
            try:
                with self.assertRaises(mcp.AppError):
                    mcp.AppConnection(fixture.path).call("carbon_status", {})
            finally:
                fixture.close()

    def test_transport_error_propagated(self):
        fixture = SocketFixture(lambda seen: {"id": seen["id"], "error": {"code": "invalid_request", "message": "bad fields"}})
        try:
            with self.assertRaisesRegex(mcp.AppError, "bad fields"):
                mcp.AppConnection(fixture.path).call("carbon_status", {})
        finally:
            fixture.close()

    def test_total_timeout_no_retry(self):
        fixture = SocketFixture(delay=0.2)
        try:
            with self.assertRaisesRegex(mcp.AppError, "Outcome may be unknown"):
                mcp.AppConnection(fixture.path, timeout=0.05).call("carbon_status", {})
        finally:
            fixture.close()

    def test_missing_and_insecure_endpoint(self):
        for path in ("relative.sock", "/tmp/private/../socket", "/tmp//socket"):
            with self.assertRaisesRegex(mcp.AppError, "normalized absolute"):
                mcp.AppConnection(path)._check_endpoint()
        with tempfile.TemporaryDirectory(prefix="carbon-mcp-mode-test-") as directory:
            path = str(Path(directory) / "socket")
            with self.assertRaises(mcp.AppError):
                mcp.AppConnection(path)._check_endpoint()
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as endpoint:
                endpoint.bind(path)
                os.chmod(path, 0o666)
                with self.assertRaisesRegex(mcp.AppError, "0700 parent"):
                    mcp.AppConnection(path)._check_endpoint()
                os.chmod(path, 0o600)
                os.chmod(directory, 0o755)
                with self.assertRaisesRegex(mcp.AppError, "0700 parent"):
                    mcp.AppConnection(path)._check_endpoint()


if __name__ == "__main__":
    unittest.main()
