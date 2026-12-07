# Tools/MCP — Automation server and MCP bridge

Two parts:

- **`engine.automation`** (Engine Module, Editor category, off by default): a JSON-RPC 2.0 server inside
  `GameEngine.exe`. Source: `Source/GameApplication/Engine/Automation/`.
- **`gameengine_mcp.py`**: a stdio MCP server (Python standard library only) that exposes the JSON-RPC methods as
  MCP tools. It attaches to a running engine, or starts a hidden Debug engine through `Tools/Verify/Invoke-EngineCheck.ps1`.

## Starting the automation server

| How | Port |
|---|---|
| `GameEngine.exe --automation-port <port>` (1024–65535). Enables `engine.automation` even if the project has it off | `<port>` |
| The project enables `engine.automation` in `Project.geproject` (Module Manager or Hub) | `47811` |

- The server binds **127.0.0.1 only**. No option binds another address, and connections from a non-loopback peer are
  closed immediately. There is no authentication beyond that, so anything running as any user on this machine can
  connect while the engine runs with the module on.
- At most 4 clients. When listening, the engine logs `Automation: listening on 127.0.0.1:<port>` and, in non-interactive
  launches, writes `[automation] listening 127.0.0.1:<port>` to stderr.
- If the port is taken (`SO_EXCLUSIVEADDRUSE`), the server logs an error and the engine keeps running without it.

## Protocol

TCP, UTF-8, **one JSON-RPC 2.0 message per line** (`\n`). Requests without `id` are notifications (no response).
Errors use the JSON-RPC codes: `-32700` parse error, `-32600` invalid request, `-32601` unknown method,
`-32602` invalid params, `-32603` internal error, `-32000` engine refused (for example "requires the stopped state").

Every request runs **on the main thread at the start of a frame**, before `Update`. `capture.view` runs just before
Present of that frame, so it reads that frame's output.

| Method | Params | Result |
|---|---|---|
| `engine.info` | — | `engineVersion`, `hasProject`, `projectName`, `projectRoot`, `engineRoot`, `modules`, `hidden`, `interactive`, `frame`, `playState`, `automationPort`, `processId`, `methods` |
| `engine.quit` | — | Closes the main window (normal shutdown path) |
| `rpc.discover` | — | `methods` |
| `scene.list` | — | `scenes: [{name, path, entityCount}]`, `playState` |
| `scene.load` | `path`, `additive?` | `{name, path, entityCount}`. Replaces the open scenes unless `additive`. **Stopped state only.** Relative paths resolve against the project root, then the engine root |
| `play.start` / `play.stop` | — | `{requested, changed}`. The transition (TempSave → StartAll, or StopAll → TempLoad) happens in the next `Update`; poll `play.state` |
| `play.state` | — | `{state: playing\|stopped\|paused\|step, transitioning, frame, time}` |
| `entity.query` | `name?`, `contains?`, `component?`, `scene?`, `limit?` (200) | `entities: [{id, index, scene, name, transform: {position, rotationEuler, scale, worldPosition}}]`, `truncated` |
| `entity.get` | `id`, `scene?` | Summary plus `components: {<Name>: <same fields as the scene file>}` |
| `entity.setTransform` | `id`, `scene?`, `position?`, `rotationEuler?` (radians), `scale?` | Updated summary. A physics body may overwrite it on its next step while playing |
| `capture.view` | `path` (absolute `.png`), `view?` = `player` \| `editor` \| `final` | `{path, view, summary, frame}`. Same capture code as `--capture-frame` (`LaunchDiagnostics::CaptureView`) |
| `log.tail` | `since?` (0), `minLevel?` (2 = info; 0 trace … 5 critical), `limit?` (200) | `entries: [{seq, level, function, message, timeMs}]`, `last`. Pass `last` as the next `since`. The buffer keeps the last 4000 entries |
| `physics.joints` | `scene?`, `id?` | `joints: [{id, index, scene, name, type, connected, created, broken, breakStep, force, forceMagnitude, torque, torqueMagnitude, anchor, connectedAnchor, distance, hingeAngleDeg, hingeVelocityDeg}]`. `connected` is the connected entity's scene index (0 = world); `force` / `torque` are the constraint force / torque of the last step (`PxConstraint::getForce`), frozen at the break for a broken joint |
| `physics.characters` | `scene?`, `id?` | `characters: [{id, index, scene, name, ready, grounded, flags, position, velocity, pushCount}]` for `CharacterControllerComponent` (`flags`: 1 sides, 2 above, 4 below) |
| `assets.hotReload.status` | `since?` (0) | `{available, enabled, batches, reloads, failures, pending, lastSeq, roots, records: [{seq, kind, path, guid, ok, message, ms}]}` (ISSUE-054). `records` are the reloads with `seq > since`; `kind` is `texture`, `model`, `material` (.mtl), `model-texture`, `compiled-shader`, `material-shader`, `shader` or `database` |
| `assets.hotReload.set` | `enabled` | Turns asset hot reload on / off (changes made while off are applied when it is turned on). Hidden / background launches start with it off unless `--hot-reload on` |
| `perf.snapshot` | — | `fps`, `fixedUpdateFps`, `deltaTime`, `totalTime`, `cpuMs` (update, framePacingWait, renderSchedule, editorUIBuild, imguiRender, present, total), `memoryMB` |

Component names are the names used in scene files, for example `TransformComponent`, `NameComponent`,
`PlatformerCharacterController`. An unknown name in `entity.query` is an error.
Entity ids belong to one scene's registry, so results always carry `scene`. `id` is `(generation << 32) | index`.
In Edit mode the player view refreshes about once per second, so a capture right after `scene.load` can fail with
"no output"; retry after a moment.

## MCP tools

`engine_info`, `scene_list`, `scene_load`, `play_start`, `play_stop`, `play_state`, `entity_query`, `entity_get`,
`entity_set_transform`, `capture_view` (also returns the PNG inline), `log_tail`, `perf_snapshot`, `engine_quit`,
and `engine_launch` (start a hidden Debug engine and attach).

### Client configuration

Attach to an engine you started (`--automation-port 47811`, or a project with the module on):

```json
{
  "mcpServers": {
    "gameengine": {
      "command": "python",
      "args": ["-I", "C:/path/to/GameEngine/Tools/MCP/gameengine_mcp.py", "--port", "47811"]
    }
  }
}
```

Start a hidden Debug engine on first use (through `Invoke-EngineCheck.ps1`; build Debug x64 first):

```json
{
  "mcpServers": {
    "gameengine": {
      "command": "python",
      "args": ["-I", "C:/path/to/GameEngine/Tools/MCP/gameengine_mcp.py", "--launch",
               "--project", "C:/path/to/MyProject"]
    }
  }
}
```

Claude Code: `claude mcp add gameengine -- python -I C:/path/to/GameEngine/Tools/MCP/gameengine_mcp.py --launch`.

- A launched engine is hidden, Debug, low priority and memory-limited, and waits in the machine-wide check queue.
  It runs for at most 30 minutes (`-Seconds 1800`), and the bridge closes it with `engine.quit` when the bridge exits.
- A launched engine also gets `--player-view-realtime 1280x720`. A hidden editor otherwise does not redraw the Play
  View, and `player` captures return a stale image. When you attach to an editor you started yourself, keep the Play
  View visible or start it with that option.
- Without `--project` the engine runs in legacy repo-root mode, where repository scenes and template scenes resolve.
- The default profile is `Minimal` (LLM, AgentOS and audio off). Use `--profile Default` or `Full` to keep them.

## Python client

`engine_client.py` has `AutomationClient(port).call(method, params)` and `launch_engine(...)` for scripts.

## Self-test

```powershell
python -I Tools/MCP/automation_selftest.py
```

Generates the MaterialGallery and CharacterPhysics scenes into `%TEMP%`, starts a hidden Debug engine with
`--automation-port` through `Invoke-EngineCheck.ps1`, and drives it through the MCP bridge: load MaterialGallery →
capture, load CharacterPhysics → play → query `Player` (it must move) → `entity_get` → capture → `log_tail` →
`perf_snapshot` → `scene_load` while playing is refused → stop (the position is restored) → quit. The engine check must
exit 0.

```powershell
python -I Tools/MCP/scene_view_selftest.py
```

Scene view tools (ISSUE-055) through the `editor.*` methods on a scene generated from `Templates/MaterialGallery`: multi-selection
(replace / toggle / add), snapped move and rotation about the selection center, pivot rotation, bulk Transform and
generic YAML edits, delete / duplicate / parent — each undone by one `editor.undo` — and Frame Selected (camera rotation
kept, selection center straight ahead). Rectangle selection needs the mouse and is not covered.

```powershell
python -I Tools/MCP/hot_reload_selftest.py
```

Asset hot reload (ISSUE-054): copies `Templates/BlankProject` to `%TEMP%` with a textured cube, an OBJ cube with a `.mtl`
and a cube using a test material shader (`Source/Shader/Material/HotReloadProbe.hlsli`, removed afterwards; the generated
shaders go to `Source/Shader/AutoGenHotReloadTest`, also removed), starts the editor hidden with `--hot-reload on`, then
rewrites the texture (temp file + rename), the `.mtl` and the shader and checks `assets.hotReload.status` and the player
view colour after each step. Finally it writes a shader with a compile error: the error must be in the log and the cube
must keep the previous shader.

`editor.*` methods: `editor.selection.get/set/delete/duplicate/parent`, `editor.sceneView.get/set`,
`editor.transformSelection`, `editor.frameSelected`, `editor.camera.get/set`, `editor.inspector.common/values/set`,
`editor.undo/redo`.
