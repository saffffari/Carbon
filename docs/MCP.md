# Carbon local MCP

**CURRENT:** `tools/carbon_mcp.py` exposes the running Carbon application through MCP over stdio. It uses a private same-user Unix socket, is disabled unless explicitly configured, and does not start a model or contact a network service. Tool results come from `App::agent_request`; there is no synthetic document fallback when Carbon is absent.

This is a bounded automation interface to the current product. Solid editing remains the mesh-backed Photon Geometry implementation described in [GEOMETRY.md](../GEOMETRY.md). Native NURBS authoring covers one active untrimmed rational patch with double-precision poles and a derived open display mesh. Validation previews return diagnostics and bounds; they do not display a ghost mesh. Synchronous geometry cannot be interrupted midway. Manual commands with pointer-picking stages still need the viewport for those stages. Structured Workshop authoring covers the recorded document fields, with explicit validation findings; it does not establish electrical correctness beyond those checks. The interface does not provide general trimmed NURBS/B-rep editing or complete mouse-event emulation.

## Start and connect

Build Carbon normally, then choose a private socket directory. For example, in a shell with `XDG_RUNTIME_DIR` set:

```sh
install -d -m 700 "$XDG_RUNTIME_DIR/carbon-agent"
CARBON_AGENT_SOCKET="$XDG_RUNTIME_DIR/carbon-agent/control.sock" ./build/carbon
```

Configure an MCP client to launch the Python server with the same socket path. An example client configuration is below; replace the runtime path with the actual path for the signed-in user. The wrapper does not launch Carbon automatically.

```json
{
  "mcpServers": {
    "carbon": {
      "command": "python3",
      "args": ["/home/alex/elements/carbon/tools/carbon_mcp.py"],
      "env": {"CARBON_AGENT_SOCKET": "/run/user/1000/carbon-agent/control.sock"}
    }
  }
}
```

Alternatively use `--socket /absolute/private/path/control.sock` and `--timeout 30` on the Python server. The total app-call timeout can be 0.1–120 seconds. A missing socket yields `isError: true` with `app_unavailable`. No scene is created to make a disconnected server appear healthy.

`initialize`, `notifications/initialized`, `ping`, `tools/list`, and `tools/call` implement the MCP lifecycle. Supported protocol versions are 2025-11-25, 2025-06-18 and 2025-03-26. When a client proposes an unsupported version, initialization returns the server's preferred version and the client decides whether to continue. The complete bounded tool list is returned without pagination. Input/output use UTF-8 newline-delimited JSON-RPC; stdout carries only protocol messages. Tools return both text JSON and the actual app object as `structuredContent`.

These behaviors follow the official [MCP lifecycle](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle), [stdio transport](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports), and [tools specification](https://modelcontextprotocol.io/specification/2025-11-25/server/tools). This server deliberately does not advertise tasks, streaming progress, resources, prompts, or hot-changing tool lists.

## Available tools and manual equivalents

Read `carbon_status` first. It returns the current geometry and Workshop record revisions, units, selection, live body count and body ID capacity, triangle count, FPS average, logical window dimensions, available material IDs, shortcuts, import/busy state, screenshot path, and implementation limits. Use the latest `revision` as `expected_revision` on mutations. Errors include the app's current revision where available.

| Tool | Arguments and behavior | Manual equivalent |
|---|---|---|
| `carbon_status` | No arguments; real live status and limits | Status, inspector, Home shortcuts page |
| `carbon_ui` | Optional Boolean visible/shortcuts/material_drawer/workshop/drawings/nurbs; visible controls the whole UI; `gizmo_space`: face/world/object; empty arguments inspect UI state | Home, drawer, F8, F7, F5, axis controls |
| `carbon_entities` | `kind`: body/face/edge/point; `offset`, `limit` (1–500) | Selection and geometry inspector |
| `carbon_select` | `kind`, `ids`, `expected_revision`; rejects missing/locked/hidden bodies | Viewport selection |
| `carbon_view` | `preset`: front/back/right/left/top/bottom/iso; `display`: wireframe/ghosted/shaded/rendered; `frame`: all/selection; `ortho`, `grid`, `snap`; `layout`: 1/2/4 | Camera, display controls, Frame, snap switch |
| `carbon_environment` | Named environment controls below; empty arguments return HDRI entries | Environment drawer |
| `carbon_open` | Existing absolute `path`, `expected_revision`; refuses to replace a dirty document; STEP can return pending | Open |
| `carbon_save_copy` | New absolute `path`, `expected_revision`; supports `.stl`, `.ply`, `.aluframe`, `.obj`, `.off`, `.glb`, `.3mf` as supported by current app exporter, `.carbon-part` for an attached sketch-feature list, and a new directory whose name ends in `-blender` for the Blender package | Save a new copy / export |
| `carbon_primitive` | `kind`: box/cylinder/sphere/cone/plane; three positive `dimensions`; `units`: mm/in/m; `expected_revision` | Primitive command |
| `carbon_geometry` | Typed `operation`, optional `preview`, `expected_revision` | Photon Geometry commands |
| `carbon_command` | Optional `name`, scalar `number` as text, `enter`; `expected_revision` | Begin command, type number, Enter |
| `carbon_cancel` | Cancels active disposable command or pending import; otherwise clears selection | Escape |
| `carbon_undo`, `carbon_redo` | `expected_revision`; one edit step | Undo/redo |
| `carbon_screenshot` | Queues capture; returns pending. Read a new `last_screenshot` from status after a frame | Screenshot |
| `carbon_input` | One pointer or keyboard event: `action` move/button/key/text/scroll/release with `x`, `y`, `button` 0–7, `down`, `key` name, `mods`, `text`, `dy`; returns the cursor, ImGui capture flags, command state and hint | The mouse and keyboard themselves |
| `carbon_drawing` | `action`: show/start/status/cancel; start needs new absolute output_directory and expected_revision; optional title/client/studio/revision_label/stamp_path/notes/png | F7 drawing export panel |
| `carbon_nurbs` | `action`: panel/status/new/open/save/set_pole/publish; native patch actions below | F5 NURBS editor |
| `carbon_measure` | Two `points` plus `units`, or no points for selection bounds | Measure |
| `carbon_material` | Body `ids`, numeric `preset`, `expected_revision`; IDs/names come from status | Material inspector |
| `carbon_workshop` | `action`: show/report/document/replace_document/load/snapshot/save_copy/show_in_viewport/light/undo_record/redo_record; current `expected_revision` and `expected_record_revision` for all actions except show/report/document. Every reply carries `status` (the window's status line), `viewport_pending` and `viewport_bound`, so a caller can wait for `show_in_viewport` and read why nothing was published | Workshop controls |
| `carbon_tree` | `action`: status / activate (`instance`, 0 = the assembly) / select (`instance`, `add`) / open (`instance` or `stack`, `open`) / visible (`instance`, `visible`) / hold (`instance`, `kind` rigid/revolute/slider, `origin` and `axis` in world coordinates, optional `holder`) / value (`instance`, `value`) / limit (`instance`, `lower`, `upper`; neither = none) / reparent (`instance`, `holder`); all but status need `expected_revision` and an assembly shown in the viewport | COMPONENTS tree, the `J` hold tool |
| `carbon_part` | `action`: status / sketch (`plane` xy/xz/yz or `face` id, `offset`, `units`) / relation (`row` text) / apply / discard / edit_sketch (`feature`) / set (`feature` with `distance`, `through`, `mode`, `name`, or `relation` + `value`) / remove (`feature`) / save (`path`) / open (`path`); all but status need `expected_revision` | SKETCH and FEATURES panel |
| `carbon_catalog` | `query`, `offset`, `limit`; changes the catalog filter; returns recorded definition IDs, part numbers, names and ready-asset counts | Catalog search |

`carbon_tree status` returns the rows as the sidebar draws them (label, depth, stack, hold, position, limits, visibility, whether inside the active component), the active component and its path, the selection, the running hold step, the feature list of an active made part, and `targets`: this frame's pixel centres for rows (`tree:<id>`, `tree:open:<id>`, `tree:eye:<id>`), path words (`crumb:<id>`), hold words (`hold:slider`) and link cells (`link:lower`). Edits go through the same functions as the pointer; a refusal returns the status-line text and changes nothing. `value` is absolute, measured from where the link was declared.

`carbon_part status` returns the open sketch (plane, origin, axes, degrees of freedom, entities with world anchors, relations, selection) and the feature list with each feature's resolved plane, depth and bodies. It also returns `targets`: the pixel centres of this frame's chips, rows and buttons, so a scripted session can aim real pointer events at them. `relation` takes one row of the sketch grammar (`distance L1 305`, `dx O C1 12.35`, `horizontal L2`, `equal L1 L3`); `set` retypes a committed feature and replays the list. A refusal leaves the document unchanged and returns the status-line text. `carbon_command` accepts `sketch` to start the plane picker; drawing still goes through `carbon_input`, like a person.

`carbon_input` feeds the same GLFW/ImGui callbacks the window system uses, so a scripted click lands in the real pick, marquee, gumball, command and numeric-entry code. Coordinates are logical window pixels from the top-left, or `world: [x, y, z]` in scene units, which the app projects through the live camera (refused when behind the camera); `mods` are GLFW modifier bits (1 shift, 2 ctrl, 4 alt, 8 super); `key` is one printable character or a name (`enter`, `escape`, `tab`, `backspace`, `delete`, `space`, arrows, `home`, `end`, `shift`, `ctrl`, `alt`, `f1`–`f12`); `text` is printable ASCII delivered to the character callback, which is how numeric entry reaches a command. One event per call, serviced one per frame, so send a move, then a press, then a release. After `move` the injected position overrides the physical pointer for every cursor read until `release` or a real pointer motion. `tools/carbon_drive.py` wraps this; `tools/carbon_review_session.py` plays complete storyboards and saves the screenshots.

Save Copy never overwrites an existing path and preserves the active source binding, dirty flag and in-memory frame records. A copy does not mark the source document saved; use the manual Save/Save As workflow before replacing a dirty document. Mesh exports do not carry all parametric, supplier, electrical and manufacturing metadata. `.aluframe` preserves supported frame records; Workshop has its separate assembly-document save-copy action. Successful file creation is not a claim of exact STEP round-trip.

Workshop `light` takes a component `instance` ID and Boolean `enabled`, with optional `source_solid` from that component's current verified viewport mapping. It changes recorded emitters without bypassing the electrical power checks. `undo_record` and `redo_record` operate the local Workshop document history, separate from mesh undo; `undo_light`/`redo_light` are aliases for that same history. `show_in_viewport` is asynchronous; verify the resulting status and scene after completion. Loading a Workshop document and requesting materialization are distinct actions.

Workshop `document` returns the complete recorded JSON object and `record_revision`. Edit the typed component definitions, pins, routes, mates, prices, manufacturing records or other supported fields, then send `replace_document` with that object, the current geometry `expected_revision`, and `expected_record_revision`. Structural, unit, finite-value and reference errors reject the complete change atomically; electrical/manufacturing audit findings remain visible in the returned report so drafts can be corrected. A changed document creates one record undo entry; an identical replacement is a no-op. Existing viewport geometry remains until explicit materialization, with stale record/body mappings invalidated. Unknown or missing metadata is never silently promoted to verified sourcing or compliance. The 1 MiB response limit also applies to document retrieval; large documents must use explicit file load/save workflows.

Drawing `start` captures a visible-mesh snapshot and returns acceptance with a `job_id`; it does not imply that a PDF exists yet. Poll `status` until `busy` is false, check `succeeded`, and inspect the returned output directory. Optional identity fields remain blank unless supplied. `cancel` requests cancellation of the background drawing job; completion can race cancellation. Output is editable SVG, vector PDF and the optional native 5K technical PNG views (axonometric, front, top and right), with the mesh snapshot/configuration retained for reproducibility. The actual generator's mesh-based dimensions, hidden-line behavior and documented export limits apply equally to UI and MCP calls.

The environment field ranges match the current drawer: `rotation` 0–360 degrees, `strength` 0–3, `saturation` 0–2, `fill` 0–0.35, `backdrop` 0–2, `floor_size` 0.1–10, `dome_height` 0.25–4, `floor_level` −10–10, Boolean `ground` and `denoise`, and integer `hdri` from the returned entries. These projection controls are visual environment settings, not manufacturing dimensions. Values are all validated before publication.

Manual command names are `move`, `copy`, `rotate`, `rotate3d`, `scale`, `scale1d`, `pushpull`, `hole`, `pocket`, `chamfer`, `union`, `subtract`, `intersect`, `split`, `mirror`, `linear_pattern`, `circular_pattern`, `line`, `rectangle`, `circle`, `slot`, `arc`, `offset`, `trim`, `extrude`, `rail`, `bracket`, `mount`, `gap`, the connector palette entries `angle`, `cube`, `cap`, `foot`, and `profile` (cycles the active rail profile, exactly like the sidebar button). `carbon_status` carries a `frame` object: the active profile, record counts, open joints and every rail record with its id, profile, length, origin, axis, function tag and current body id, so a script can aim `world` clicks at real rail ends. The status shortcut list also includes UI actions that are not `carbon_command` names. Inspect each command's returned `hint` and `active` state. Numeric command input uses the current display units for lengths and unitless values for angles/factors, exactly as in the manual UI. Use typed geometry operations when the complete operation should be specified without viewport picks.

`carbon_nurbs` actions use the actual native patch editor:

| Action | Required additional arguments | Effect |
|---|---|---|
| `panel` | None | Open the editor |
| `status` | Optional offset/limit | Return native degree/count, paginated double-precision poles/weights, and display binding |
| `new` | width, height, units, expected_revision | Create a bicubic 4×4 planar patch and publish its open display mesh |
| `open` | Existing absolute path, expected_revision | Load native patch data and publish a new display body |
| `save` | New absolute `.carbon-surface` path, expected_revision | Save native poles/weights/knots; refuses existing paths/symlinks |
| `set_pole` | index, position, units, expected_revision; optional weight | Validate and commit the pole change and display mesh as one undo step |
| `publish` | expected_revision; optional new_surface | Republish current native data; append when the previous display binding became invalid |

The native file preserves the rational patch; STL/PLY and other mesh exports preserve its tessellation. `set_pole` commits immediately, like Apply control point in the editor. A failed pole change or publication restores the prior native panel data. The app's global undo/redo stores the corresponding native revision alongside the mesh revision. Editing the derived mesh does not reverse-engineer new poles: the binding becomes invalid, and the next native publication creates a new display body to preserve those mesh edits. A native surface is open unless an independent validated solid operation establishes otherwise.

## Typed geometry contract

`src/operation_json.cpp` parses the interchange behind `src/geom/op_json.hpp`. Every operation includes `type` and explicit `units` (`mm`, `in`, `m`), even when the operation has only IDs. Coordinates and lengths are converted to millimetres; directions and angle values are not length-scaled. Body/face/edge IDs are those returned by the current document, and must be queried again after topology changes.

| Type | Fields besides type/units |
|---|---|
| `transform` | `bodies`; 16-value column-major affine `matrix` (translation is length-scaled) |
| `delete` | `bodies` |
| `offset_face` | `face`, `distance` |
| `chamfer` | `edges`, `distance` |
| `boolean` | `lhs`, `rhs`, `mode`: union/difference/intersection |
| `hole` | `targets`, plane fields, `diameter`, optional `through` (default true), `depth` when through=false |
| `pocket` | `targets`, plane fields, `loops`, `depth` |
| `extrude` | Plane fields, `loops`, `distance`, `mode`: add/cut/intersect; explicit `targets` required for cut/intersect |
| `split` | `bodies`, plane fields |
| `mirror` | `bodies`, plane fields, optional `keep_original` (default true) |
| `linear_pattern` | `bodies`, 3-vector `step`, `count` 2–1000 |
| `circular_pattern` | `bodies`, 3-vector `origin`, 3-vector axis `normal`, `step_degrees`, `count` 2–1000 |

Plane fields are 3-vector `origin`, nonzero `normal`, and optional perpendicular `x_axis`. `loops` is an array of 2D polygon loops in that plane, each with at least three points. Limits are 256 loops and 16,384 total points. Entity lists are bounded at 10,000 IDs and reject duplicates. The evaluator remains responsible for topology, finite-value, winding, manifold and operation-specific validation. These polygon profiles are not general rational spline surfaces.

For example, after inspecting revision `7` and selecting a suitable mesh body ID `0`, validate a through-hole without modifying the document:

```json
{
  "name": "carbon_geometry",
  "arguments": {
    "expected_revision": 7,
    "preview": true,
    "operation": {
      "type": "hole",
      "units": "mm",
      "targets": [0],
      "origin": [0, 0, 10],
      "normal": [0, 0, 1],
      "diameter": 3.2,
      "through": true
    }
  }
}
```

The coordinates and IDs above are illustrative, not a fixture silently loaded by the server. Read the actual validation result and revision. To commit a validated operation, send it with `preview: false` and the still-current revision. A stale revision fails. An invalid preview is an error. Committed operations use the same `commit_geom_op` boundary and undo path as the manual UI. Direct destructive typed solid edits are refused on a live frame document to keep parametric rail/component records consistent; use frame commands or an explicit exported mesh copy.

## Boundaries, security and failure handling

`AgentBridge` has no transport worker thread. The UI thread calls `poll(handler)` and owns application state. Each poll accepts at most eight connections, reads at most 64 KiB, writes at most 64 KiB, and invokes at most one app handler. At most eight clients are kept. This bounds I/O work; parsing a maximum-sized message, saving a file, or executing a geometry operation can still occupy the UI thread. Geometry worker offload is a separate task.

The internal socket protocol is one request/response per connection:

```text
uint32 big-endian body length, then that many UTF-8 JSON bytes
request:  {"id":"unique-request-id","method":"carbon_status","params":{}}
response: {"id":"unique-request-id","result":{"ok":true,"revision":7,...}}
transport failure: {"id":...,"error":{"code":"...","message":"..."}}
```

Frames are 1 byte–1 MiB. The bridge rejects malformed JSON, invalid UTF-8, duplicate keys, non-finite values, excess nesting (>64), excess node count (>65,536), invalid IDs and envelope fields. A client has five seconds to finish input and thirty seconds to drain a response. The wrapper separately bounds MCP input to 1 MiB and wrapped output to 3 MiB. Oversized MCP input closes the stdio connection after one error.

The socket parent must be an existing owned non-symlink directory with mode 0700, or a final parent that the bridge can create with mode 0700. The socket is mode 0600. Both directions check the peer UID using Linux `SO_PEERCRED`. The bridge refuses to replace an existing path and only removes its own socket inode on shutdown. It does not chmod arbitrary directories. After a crash, inspect a stale socket and confirm no Carbon instance owns it before manually removing it. There is no TCP listener, HTTP endpoint, public discovery, shell execution tool, or automatic network fetch.

The wrapper never retries a request automatically. A timeout, disconnect, invalid response or oversized result after sending a mutation can mean that the application committed but the response was lost. Query status and inspect the artifact before deciding what to do next. Request IDs correlate responses; there is no replay database or exactly-once guarantee across disconnections. Revision checks protect geometry edits, not all UI settings. Workshop mutations additionally require the separate record revision, which changes on manual and agent record edits, load, snapshot, undo and redo. These checks reject stale state; they do not reserve exclusive session ownership.

`notifications/cancelled` is accepted without a reply as MCP requires, but the serial wrapper cannot process it while blocked waiting for a synchronous app handler. `carbon_cancel` cancels an active disposable manual preview or asynchronous import when it reaches the UI thread; it cannot undo a completed operation or preempt a synchronous geometry call. This follows the protocol's allowance for [cancellation races](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/cancellation) without claiming stronger cancellation than the app implements.

## Verification

The focused C++ test uses real Unix sockets and a deterministic test callback. Python tests use explicit fake application fixtures for protocol/result propagation and real local sockets for framing/security checks. These tests establish transport behavior, not rendered UI correctness.

```sh
c++ -std=c++20 -Wall -Wextra -Wpedantic -Isrc \
  tools/agent_bridge_test.cpp src/agent_bridge.cpp src/alu/jsonio.cpp \
  -o /tmp/carbon_agent_bridge_test
/tmp/carbon_agent_bridge_test
python3 -m unittest discover -s tools -p test_carbon_mcp.py -v
```

Covered cases include negotiation/initialization, notifications, schema failures before dispatch, disconnected app errors, actual result propagation, failed previews, duplicate/non-finite JSON, oversized/truncated/fragmented frames, response ID mismatch, timeout without retry, socket ownership/modes, exception containment, and shutdown preserving a replacement file. The live acceptance path is a separate isolated Carbon session: query status; create a primitive; preview and commit a valid operation; verify invalid and stale operations leave geometry unchanged; exercise undo/redo; export a new file; request a real screenshot; and load/report/show the Workshop fixture. Record actual results rather than treating successful compilation or fixture callbacks as proof of the full app.

`tools/carbon_mcp_smoke.py` exercises that full desktop/stdin/socket path and saves a JSON report, logs, exported files and real screenshots in a fresh temporary directory. It uses `CARBON_SETTINGS_PATH`, `CARBON_RECOVERY_PATH` and separate XDG config/data/cache directories, without changing `HOME` or touching a user's existing app session. The September 14, 2026 run passed the full 21-tool workflow on the live desktop app: actual hardware rendered mode, six mesh exports, native patch/pole save/reopen and global undo/redo, rejected invalid poles, hidden-UI derived-mesh transform undo/redo without stale native binding, explicit append after detachment, UI panel screenshots, real PDF/SVG/four native 5K exports, actual drawing cancellation, and structured Workshop replacement with stale/malformed rejection, metadata undo/redo/no-op and later explicit materialization. A separate live run verified two synthetic connectors and a red 2 mm diameter rounded cable with a 67.854 mm centerline in the inspector. Both generated PDF pages and all six SVGs passed physical stroke audit (black, round caps/joins, maximum 1 pt); PDF fonts were embedded Neue Haas. These synthetic fixtures demonstrate implementation behavior, not official component geometry or manufacturing approval. The 0.738-second agent-readiness measurement concerns a warm reference-cube launch only; it is not a cold-launch or complex-scene benchmark. Test logs and screenshots are local review artifacts, not silently substituted production data.
