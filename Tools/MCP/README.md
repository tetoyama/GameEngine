# Tools/MCP — Automation server and MCP bridge

Two parts:

- **`engine.automation`** (Engine Module, Editor category, off by default): a JSON-RPC 2.0 server inside
  `GameEngine.exe`. Source: `Source/GameApplication/Engine/Automation/`.
- **`gameengine_mcp.cpp`** (built by `build_mcp.ps1` to `Tools/MCP/Bin/gameengine_mcp.exe`): a stdio MCP server that exposes every JSON-RPC method as an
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
| editor (ISSUE-055) | `editor.selection.get/set/delete/duplicate/parent`, `editor.sceneView.get/set`, `editor.transformSelection`, `editor.frameSelected`, `editor.placeAsset`, `editor.openAsset`, `editor.camera.get/set`, `editor.inspector.common/values/set`, `editor.undo/redo`, `editor.key` (tap a key with modifiers, e.g. Ctrl+S), `editor.mouse` (move / press / wheel / type over the editor UI, also when hidden) |
| input (ISSUE-058) | `input.actions`, `input.action.read/press/hold/release`, `input.map.enable/switch`, `input.binding.set/reset`, `input.bindings.save/load` |
| ui (ISSUE-059) | `ui.widgets`, `ui.click`, `ui.focus`, `ui.navigate`, `ui.selected`, `ui.value`, `ui.events`, `ui.pointer` |
| physics (ISSUE-062) | `physics.joints`, `physics.characters` |
| assets (ISSUE-054) | `assets.hotReload.status`, `assets.hotReload.set` |
| profiler (ISSUE-073) | `profiler.start`, `profiler.stop`, `profiler.status`, `profiler.save`, `profiler.load`, `profiler.frame` |
| schema (ISSUE-100) | `schema.components`, `schema.systems`, `schema.validateScene` |
| authoring (ISSUE-099) | `entity.create/delete/rename/reparent/duplicate`, `component.types/get/add/remove/set`, `script.attach` |
| prefab (ISSUE-099) | `prefab.create`, `prefab.instantiate`, `prefab.apply`, `prefab.revert`, `prefab.status` |
| scene (ISSUE-099) | `scene.new`, `scene.save`, `scene.saveAs`, `scene.recovery` (open = core `scene.load`) |
| assetdb (ISSUE-099) | `assets.search`, `assets.import`, `assets.create` (folder / material / scene), `assets.move`, `assets.rename` |
| script (ISSUE-099) | `script.list`, `script.create`, `script.build`, `script.reload`; `script.autoBuild.status`, `script.autoBuild.set` (ISSUE-068) |
| build (ISSUE-099) | `project.export`, `job.status` |

Notes the schemas cannot express:

- `scene.load` requires the stopped play state. With `background: true` it works in any state: the current scene keeps running, and `scene.list` reports `backgroundLoadProgress` until the switch. Relative paths resolve against the project root, then the engine root.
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
  `Script.vcxproj`, x64, same configuration as the engine, found through vswhere; poll `job.status`), then `script.reload`. Without Visual Studio the
  build returns -32000 "not available".
- `script.autoBuild.*` (ISSUE-068): while on, saving a source in `Script/` builds and reloads `Script.dll` without
  `script.build` / `script.reload`; a build made during play mode is reloaded after `play.stop`. Poll
  `script.autoBuild.status` until `reloads` or `failures` goes up. Hidden / background launches start with it off unless
  `--script-auto-build on`.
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
- The MCP bridge picks the method up automatically (tool `foo_bar`). `McpE2ETest` fails when a descriptor
  is incomplete; extend it to call the new method.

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

Build the bridge once (Visual Studio 2022 C++ tools):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/MCP/build_mcp.ps1
```

Attach to an engine you started (`--automation-port 47811`, or a project with the module on). The engine may also be
started after the bridge:

```json
{
  "mcpServers": {
    "gameengine": {
      "command": "C:/path/to/GameEngine/Tools/MCP/Bin/gameengine_mcp.exe",
      "args": ["--port", "47811"]
    }
  }
}
```

Start a hidden Debug engine on first use (through `Invoke-EngineCheck.ps1`; build Debug x64 first):

```json
{
  "mcpServers": {
    "gameengine": {
      "command": "C:/path/to/GameEngine/Tools/MCP/Bin/gameengine_mcp.exe",
      "args": ["--launch",
               "--project", "C:/path/to/MyProject"]
    }
  }
}
```

Claude Code: `claude mcp add gameengine -- C:/path/to/GameEngine/Tools/MCP/Bin/gameengine_mcp.exe --launch`.

- A launched engine is hidden, Debug, low priority and memory-limited, and waits in the machine-wide check queue.
  It runs for at most 30 minutes (`-Seconds 1800`), and the bridge closes it with `engine.quit` when the bridge exits.
- A launched engine also gets `--player-view-realtime 1280x720`. A hidden editor otherwise does not redraw the Play
  View, and `player` captures return a stale image. When you attach to an editor you started yourself, keep the Play
  View visible or start it with that option.
- Without `--project` the engine runs in legacy repo-root mode, where repository scenes and template scenes resolve.
- The default profile is `Minimal` (LLM, AgentOS and audio off). Use `--profile Default` or `Full` to keep them.

## Self-tests

All tests are C++ and run through `Tools/Verify/Invoke-SmokeTest.ps1 -Test <name>`.

- `McpBridgeSmokeTest` (also in the `ci` suite): the bridge against a small fake engine. Attach, tool generation, results,
  errors, the tool cache, and attaching again after the engine restarts.
- `McpE2ETest`: the bridge against a real, hidden Debug engine (build Debug x64 first). Copies `Templates/BlankProject` to
  `%TEMP%`, checks that every method has a complete descriptor and a matching tool, that wrong params return `-32602`, and
  that broken scene files are refused. Then it builds a small "Coin Garden" scene with MCP tools only (scene, components,
  scripts, Prefabs, assets, save / load, play), undoing and redoing each edit. Every result is validated against the
  method's result schema. `script.create` + undo must restore `Script.vcxproj` byte for byte.
- `SceneBackgroundLoadE2ETest`: compares how long the engine stops when a scene with large textures loads at once and in the background, and
  checks a broken scene, a newer request, switching during play, stopping, and quitting while a scene loads.
- `PlayRecoveryE2ETest`: plays the physics-heavy Shardfall in real time and checks that the editor keeps answering (a slow frame must not run away).
- `AssetHotReloadE2ETest`: starts the editor hidden with hot reload on, rewrites a texture, a `.mtl` and a material shader that are in use,
  and checks `assets.hotReload.status` and the picture after each change. A damaged texture or a shader with an error must keep the previous one.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test ScriptAutoBuildE2ETest
```

Script auto build (ISSUE-068): starts the editor hidden with `--script-auto-build on`, creates `AutoBuildProbe` in the
engine's `Script` project and checks build + reload after create and edit (field values are kept), a compile error (logged,
previous scripts stay), a change during play mode (reloaded after stop) and off / on. The probe files are removed and
`Script.vcxproj` and `Script.dll` / `.lib` / `.exp` are restored afterwards. Needs Visual Studio 2022.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test AutomationSchemaSmokeTest
```

The schema validator and `$ref` expansion without the engine (also in the `ci` suite).
