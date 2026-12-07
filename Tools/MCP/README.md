# Tools/MCP — Automation server and MCP bridge

Two parts:

- **`engine.automation`** (Engine Module, Editor category, off by default): a JSON-RPC 2.0 server inside
  `GameEngine.exe`. Source: `Source/GameApplication/Engine/Automation/`.
- **`gameengine_mcp.py`**: a stdio MCP server (Python standard library only) that exposes every JSON-RPC method as an
  MCP tool, generated from the engine's `rpc.discover` descriptors. It attaches to a running engine, or starts a hidden
  Debug engine through `Tools/Verify/Invoke-EngineCheck.ps1`.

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

### Method descriptors (`rpc.discover`)

Every method declares a description, a **params JSON Schema**, a **result JSON Schema** and its app-level errors where
it is registered (ISSUE-098). `rpc.discover` returns them:

```json
{"formatVersion": 1,
 "methods": ["engine.info", "..."],
 "descriptors": [{"name": "scene.load", "group": "core", "description": "...",
                  "params": {"type": "object", "properties": {"path": {"type": "string", "minLength": 1}, "additive": {"type": "boolean"}},
                             "required": ["path"], "additionalProperties": false},
                  "result": {"type": "object", "properties": {"name": {"type": "string"}, "...": {}}, "required": ["..."]},
                  "errors": [{"code": -32000, "when": "not in the stopped state ..."}]}],
 "errorCodes": {"-32602": "invalid params ...", "...": "..."},
 "problems": []}
```

- `methods` (the plain name list) is unchanged for older clients; `engine.info.methods` has the same names.
  `rpc.discover {"method": "scene.load"}` returns one descriptor.
- Schemas are fully expanded (no `$ref`) and use this subset: `type`, `properties`, `required`, `additionalProperties`,
  `items`, `minItems`, `maxItems`, `enum`, `const`, `minimum`, `maximum`, `exclusiveMinimum`, `exclusiveMaximum`,
  `minLength`, `anyOf`, `oneOf` (plus `description`).
- **The engine validates params against the schema before running the method.** A mismatch returns `-32602` with the
  path, for example `invalid params for entity.get: params.id: expected integer, got string` or
  `invalid params for scene.load: params: unknown property 'addtive' (allowed: additive, path)`. Params schemas reject
  unknown properties, so a misspelled parameter is an error instead of being silently ignored. Missing or `null` params
  mean `{}`. Integers must be JSON integers (`1.0` is not an entity id).
- `problems` lists schema registration errors (invalid JSON, unresolved `$ref`, duplicate names). It is empty in a
  healthy build; the engine also logs them at start-up.

Method groups (`rpc.discover` has the exact params and results):

| Group | Methods |
|---|---|
| core | `engine.info`, `engine.quit`, `rpc.discover`, `scene.list`, `scene.load`, `play.start`, `play.stop`, `play.state`, `entity.query`, `entity.get`, `entity.setTransform`, `capture.view`, `log.tail`, `perf.snapshot` |
| editor (ISSUE-055) | `editor.selection.get/set/delete/duplicate/parent`, `editor.sceneView.get/set`, `editor.transformSelection`, `editor.frameSelected`, `editor.camera.get/set`, `editor.inspector.common/values/set`, `editor.undo/redo` |
| input (ISSUE-058) | `input.actions`, `input.action.read/press/hold/release`, `input.map.enable/switch`, `input.binding.set/reset`, `input.bindings.save/load` |
| ui (ISSUE-059) | `ui.widgets`, `ui.click`, `ui.focus`, `ui.navigate`, `ui.selected`, `ui.value`, `ui.events`, `ui.pointer` |
| physics (ISSUE-062) | `physics.joints`, `physics.characters` |
| assets (ISSUE-054) | `assets.hotReload.status`, `assets.hotReload.set` |
| profiler (ISSUE-073) | `profiler.start`, `profiler.stop`, `profiler.status`, `profiler.save`, `profiler.load`, `profiler.frame` |
| schema (ISSUE-100) | `schema.components`, `schema.systems`, `schema.validateScene` |
| authoring (ISSUE-099) | `entity.create/delete/rename/reparent/duplicate`, `component.types/get/add/remove/set`, `script.attach` |
| prefab (ISSUE-099) | `prefab.create`, `prefab.instantiate`, `prefab.apply`, `prefab.revert`, `prefab.status` |
| scene (ISSUE-099) | `scene.new`, `scene.save`, `scene.saveAs` (open = core `scene.load`) |
| assetdb (ISSUE-099) | `assets.search`, `assets.import`, `assets.create` (folder / material / scene), `assets.move`, `assets.rename` |
| script (ISSUE-099) | `script.list`, `script.create`, `script.build`, `script.reload` |
| build (ISSUE-099) | `project.export`, `job.status` |

Notes the schemas cannot express:

- `scene.load` requires the stopped play state. Relative paths resolve against the project root, then the engine root.
- `play.start` / `play.stop` only request the transition (TempSave → StartAll, or StopAll → TempLoad); it happens in
  the next `Update`. Poll `play.state` until `transitioning` is false.
- `entity.setTransform` is not an editor command (no undo); a physics body may overwrite it on its next step while
  playing. The `editor.*` edits are undoable commands, each undone by one `editor.undo`.
- `capture.view` uses the same capture code as `--capture-frame` (`LaunchDiagnostics::CaptureView`).
- `log.tail`: pass the returned `last` as the next `since`. The buffer keeps the last 4000 entries.
- `physics.joints`: `connected` is the connected entity's scene index (0 = world); `force` / `torque` are the constraint
  force / torque of the last step (`PxConstraint::getForce`), frozen at the break for a broken joint.
- `assets.hotReload.status`: `records` are the reloads with `seq > since`; pass `lastSeq` as the next `since`.
  `assets.hotReload.set`: changes made while off are applied when it is turned on. Hidden / background launches start
  with hot reload off unless `--hot-reload on`.
- `schema.*` return the same data as `GameEngine.exe --export-schema` (committed in `Docs/Reference`) and
  `--validate-scene`: component field descriptors / JSON Schema, system tasks with reads / writes / ordering edges,
  and scene / prefab diagnostics (`schema.validateScene` takes an absolute `path` or YAML `text`).
- Authoring (ISSUE-099): every mutating call (`entity.*`, `component.add/remove/set`, `script.attach`, `prefab.create/
  instantiate/revert`, `assets.import/create/move/rename`, `script.create`) is **one undo step** (`editor.undo` /
  `editor.redo`) and needs the stopped play state; reads work in any state. Results carry `undo` (the command's undo
  description). Like the editor, `entity.delete` and `component.remove` clear the older undo history (the delete itself
  stays undoable); `scene.new` / `scene.load` clear it; `prefab.apply` rewrites the Prefab asset and is not undoable.
  `prefab.revert` is the editor's Revert All: only the root's TransformComponent (placement) is kept, so a root renamed
  by `prefab.instantiate` gets the Prefab's name back. `prefab.apply` differs from the editor's Apply All
  (`PrefabSystem::ApplyAll`, which also writes the root's name and Position / Rotation into the Prefab and so moves the
  other instances): the root's name and placement stay instance overrides (`overrides` > 0 after an apply is normal).
- **Entity ids change after undo / redo** of create / delete / duplicate / instantiate (the entity is recreated):
  find the entity again by name (`entity.query`).
- Component fields are the scene-file form produced by each component's own YAML encode / decode (`component.get`
  shows them; vectors such as `Position` are maps `{x, y, z}`). `component.set` merges objects deeply and replaces arrays
  and scalars; fields the component does not read are returned in `ignored` (`strict: true` fails instead).
  `TransformComponent.Parent` cannot be set this way: use `entity.reparent` (keeps the local transform).
- `script.attach` accepts scripts of the loaded `Script.dll` (`script.list`). A script made with `script.create` is
  written to the engine's `Script/Script/` and added to `Script.vcxproj`; build it with `script.build` (MSBuild of
  `Script.vcxproj`, Debug x64, found through vswhere; poll `job.status`), then `script.reload`. Without Visual Studio the
  build returns -32000 "not available".
- Asset mutations only touch the project's `Asset/` folder; moves and renames keep the `.meta` and so the GUID.
  `.mat` files are data only (MaterialComponent fields) until the engine has a material importer.
- `project.export` runs `GameEngineAssetPacker` (from `Tools/Portable/Build-PortablePlayer.ps1`, `params.packer` or
  `GAMEENGINE_ASSET_PACKER`) in the background and copies the Portable Player next to the `.gepak`. Without a packer it
  returns -32000 "project export is not available". Save the scene first.

Component names are the names used in scene files, for example `TransformComponent`, `NameComponent`,
`PlatformerCharacterController`. An unknown name in `entity.query` is an error.
Entity ids belong to one scene's registry, so results always carry `scene`. `id` is `(generation << 32) | index`.
In Edit mode the player view refreshes about once per second, so a capture right after `scene.load` can fail with
"no output"; retry after a moment.

### Adding a method

Register it in the `MethodSpec` table next to its handler (`AutomationInternal.h` describes the format):

```cpp
namespace {
const MethodSpec kFooMethods[] = {
    { "foo.bar", "What it does (shown to MCP clients).",
      R"json({"properties": {"id": {"$ref": "#/$defs/entityId"}}, "required": ["id"]})json",          // params
      R"json({"type": "object", "properties": {"ok": {"type": "boolean"}}, "required": ["ok"]})json", // result
      R"json([{"code": -32000, "when": "the entity does not exist"}])json" },                         // errors (optional)
};
std::optional<MethodResult> DispatchFoo(const AutomationContext& context, const std::string& method, const Json& params);
const MethodGroupRegistration kFooGroup({ "foo", 50, kFooMethods, &DispatchFoo /*, optional group $defs */ });
}
```

- A new group is a new `.cpp` with a static `MethodGroupRegistration` (add it to `GameEngine.vcxproj` / `.filters`);
  no central list needs editing. Adding a method to an existing group is one table row plus its handler branch.
  `order` sorts the groups in `rpc.discover` (core 0, editor 10, input 20, ui 30, physics 40, assets / profiler 50,
  schema 60, authoring 70, prefab 72, scene 74, assetdb 80, script 82, build 84).
- Params schemas default to `type: object` with `additionalProperties: false`. The handler can rely on the types the
  schema checks; range and meaning checks stay in the handler.
- Shared definitions: `vec3`, `entityId`, `sceneFilter`, `playState`, `transform`, `entitySummary`
  (`AutomationRegistry.cpp`), plus group `$defs` (`selection` / `sceneViewSettings` / `editorCamera` in editor,
  `actionState` in input, `widget` in ui). `{"$ref": ..., "properties": {...}, "required": [...]}` adds to the referenced object.
- The MCP bridge picks the method up automatically (tool `foo_bar`). `mcp_schema_selftest.py` fails when a descriptor
  is incomplete or uses keywords outside the subset; extend it to call the new method.

## MCP bridge

The bridge reads `rpc.discover` when it attaches and turns **every method into a tool**:

- Tool name = method name with dots → underscores and camelCase → snake_case: `entity.setTransform` →
  `entity_set_transform`, `editor.sceneView.set` → `editor_scene_view_set`. The 14 tool names of the first bridge
  (`engine_info`, `scene_load`, `capture_view`, …) follow the same rule, so existing configurations keep working. The
  dotted method name (`entity.setTransform`) is also accepted by `tools/call`.
- `inputSchema` is the params schema and `outputSchema` the result schema. Results come back as JSON text and, for MCP
  2025-06-18 and later, as `structuredContent`. `capture_view` also returns the PNG inline. Engine errors are tool errors
  (`isError`) carrying the JSON-RPC code, e.g. `engine error -32602: invalid params for ...`.
- Tool annotations (MCP 2025-03-26 and later): `readOnlyHint` for methods that only read state (`*.get`, `*.list`,
  `*.query`, `*.state`, …).
- `engine_launch` (local): start a hidden Debug engine and attach.
- Protocol version: the bridge answers with the client's `protocolVersion` when it supports it (`2025-11-25`,
  `2025-06-18`, `2025-03-26`, `2024-11-05`), otherwise with the newest.

**No engine running**: with `--port` (default 47811 without `--launch`) the bridge starts anyway and keeps watching the
port. Until an engine answers it lists `engine_launch` (whose description says why nothing is attached and how to start
the engine) plus the tools of the last engine it saw (cached in `%TEMP%/GameEngineMCP/`; `--cache <file>`, `--no-cache`).
Calling an engine tool then returns that explanation as a tool error. When the engine appears, the bridge attaches and
sends `notifications/tools/list_changed` if the tool set changed. With `--launch` the first engine tool call starts the engine.

**Resources** (`application/json`): `gameengine://methods` (the descriptors), `gameengine://engine/info`,
`gameengine://scenes`, `gameengine://log/tail` (newest 200 entries), `gameengine://perf`, and the templates
`gameengine://entity/{id}` (entity.get) and `gameengine://methods/{name}` (one descriptor).

**Prompts**: `playtest_scene` (`scene`, `seconds?`: load, play, check log / capture / perf, stop) and
`inspect_entity` (`name`).

### Client configuration

Attach to an engine you started (`--automation-port 47811`, or a project with the module on). The engine may also be
started after the bridge:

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
`schema_check.py` validates a value against a descriptor schema (the same subset as the engine).

## Self-tests

```powershell
python -I Tools/MCP/mcp_schema_selftest.py
```

Descriptors and generated tools (ISSUE-098): starts the bridge with no engine (only `engine_launch`, with the reason),
then a hidden Debug engine on the bridge's port (the bridge attaches by itself and sends `tools/list_changed`). Checks
that every method has a complete descriptor in the supported subset, engine-side `-32602` validation, one tool per
method with matching `inputSchema` / `outputSchema` plus the 14 old names, then calls core, `editor.*`, `input.*`,
`ui.*` and `physics.*` tools on generated CharacterPhysics (Joints, Cct) and PrismRun scenes and validates every
`structuredContent` against the method's result schema. Also reads every resource and the prompts.

```powershell
python -I Tools/MCP/mcp_authoring_selftest.py [--build-script]
```

Authoring (ISSUE-099), through MCP tools only: copies `Templates/BlankProject` to `%TEMP%`, starts a hidden Debug
engine on it and builds a small "Coin Garden" scene — camera, light, floor (model + box collider), a player with a
sphere collider and the `Character` script, a Coin saved as `Asset/Prefab/Coin.prefab` and three instances under a
`Coins` parent — plus a material, an imported PNG (renamed with its GUID kept) and a scene asset, then `scene_save_as` /
`scene_save` / `scene_load` and reads everything back. Each edit is undone and redone; strict / invalid edits must fail.
`script_create` + undo must restore `Script.vcxproj` byte for byte. `script_build` (MSBuild) only runs with
`--build-script`; `project_export` is skipped with the reason when no packer is built. Ends with play start / stop and
`engine_quit` (exit 0).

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

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test AutomationSchemaSmokeTest
```

The schema validator and `$ref` expansion without the engine (also in the `ci` suite).
