"""End-to-end test of the automation method descriptors and the generated MCP tools (ISSUE-098).

1. Starts the MCP bridge (gameengine_mcp.py --port <P>) with no engine running: it must list only
   engine_launch with a "not attached" explanation, and an engine tool call must fail with that message.
2. Starts a hidden Debug engine on port P through Tools/Verify/Invoke-EngineCheck.ps1. The bridge must
   attach by itself and send notifications/tools/list_changed.
3. Checks rpc.discover: every method has a description and params / result JSON Schemas that use only the
   supported keywords (no leftover $ref), registration problems are empty, and engine.info lists the same names.
4. Checks engine-side params validation (-32602 with the offending path) for missing / mistyped / unknown params.
5. Checks tools/list: one tool per method (dots -> underscores, camelCase -> snake_case) whose inputSchema /
   outputSchema are the descriptor's schemas, plus engine_launch and the 14 pre-ISSUE-098 tool names.
6. Calls a representative set of tools through MCP (core, editor.*, input.*, ui.*, physics.*, assets.*, profiler.*) on generated
   CharacterPhysics (Joints / Cct) and PrismRun scenes and validates every structuredContent against the
   method's result schema. Also reads the resources and prompts.
7. engine_quit; the engine check must exit 0.

    python -I Tools/MCP/mcp_schema_selftest.py [--work <dir>] [--keep]

Exit code 0 on success. Python standard library only.
"""

from __future__ import annotations

import argparse
import json
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from typing import Any, Optional

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from engine_client import REPO_ROOT, AutomationClient, AutomationError, free_port, launch_engine  # noqa: E402
from gameengine_mcp import tool_name  # noqa: E402
from schema_check import unsupported_keywords, validate  # noqa: E402

PROTOCOL = "2025-06-18"
LEGACY_TOOLS = ["engine_info", "scene_list", "scene_load", "play_start", "play_stop", "play_state", "entity_query",
                "entity_get", "entity_set_transform", "capture_view", "log_tail", "perf_snapshot", "engine_quit", "engine_launch"]
MIN_METHODS = 53


def log(message: str) -> None:
    print(f"[mcp-schema] {message}", flush=True)


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)
    log("ok: " + message)


class McpProcess:
    """The bridge as a child process; responses and notifications are read on a thread."""

    def __init__(self, arguments: list[str]):
        self.process = subprocess.Popen(
            [sys.executable, "-I", str(HERE / "gameengine_mcp.py"), *arguments],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=sys.stderr,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        self.next_id = 1
        self.responses: "queue.Queue[dict]" = queue.Queue()
        self.notifications: "queue.Queue[dict]" = queue.Queue()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self) -> None:
        assert self.process.stdout
        for line in self.process.stdout:
            message = json.loads(line)
            (self.responses if "id" in message else self.notifications).put(message)

    def send(self, message: dict) -> None:
        assert self.process.stdin
        self.process.stdin.write((json.dumps(message) + "\n").encode())
        self.process.stdin.flush()

    def request(self, method: str, params: Optional[dict] = None, timeout: float = 900) -> dict:
        request_id = self.next_id
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}})
        while True:
            response = self.responses.get(timeout=timeout)
            if response.get("id") == request_id:
                return response

    def result(self, method: str, params: Optional[dict] = None) -> Any:
        response = self.request(method, params)
        if "error" in response:
            raise RuntimeError(f"{method}: {response['error']}")
        return response["result"]

    def notify(self, method: str) -> None:
        self.send({"jsonrpc": "2.0", "method": method})

    def wait_notification(self, method: str, timeout: float) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                if self.notifications.get(timeout=0.5).get("method") == method:
                    return True
            except queue.Empty:
                pass
        return False

    def close(self) -> None:
        if self.process.stdin:
            self.process.stdin.close()
        try:
            self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()


class Session:
    """Tool calls through the bridge, validated against the descriptors."""

    def __init__(self, mcp: McpProcess, descriptors: dict[str, dict]):
        self.mcp = mcp
        self.descriptors = descriptors
        self.called: set[str] = set()
        self.last_content: list[dict] = []

    def call_raw(self, tool: str, **arguments: Any) -> dict:
        return self.mcp.result("tools/call", {"name": tool, "arguments": arguments})

    def call(self, tool: str, **arguments: Any) -> dict:
        result = self.call_raw(tool, **arguments)
        text = next((c["text"] for c in result["content"] if c["type"] == "text"), "")
        if result.get("isError"):
            raise RuntimeError(f"{tool}: {text}")
        self.last_content = result["content"]
        method = next(name for name, d in self.descriptors.items() if tool_name(name) == tool)
        structured = result.get("structuredContent")
        if structured is None:
            raise AssertionError(f"{tool}: no structuredContent")
        if json.loads(text) != structured:
            raise AssertionError(f"{tool}: text content differs from structuredContent")
        error = validate(self.descriptors[method]["result"], structured, "result")
        if error:
            raise AssertionError(f"{tool}: result does not match its schema: {error}\n{json.dumps(structured)[:2000]}")
        self.called.add(method)
        return structured

    def app_error(self, tool: str, **arguments: Any) -> str:
        """Call that may be refused by the engine state (-32000). Returns '' on success."""
        result = self.call_raw(tool, **arguments)
        text = next((c["text"] for c in result["content"] if c["type"] == "text"), "")
        method = next(name for name in self.descriptors if tool_name(name) == tool)
        if result.get("isError"):
            if "-32000" not in text:
                raise AssertionError(f"{tool}: unexpected error {text}")
            self.called.add(method)
            return text
        error = validate(self.descriptors[method]["result"], result.get("structuredContent"), "result")
        if error:
            raise AssertionError(f"{tool}: result does not match its schema: {error}")
        self.last_content = result["content"]
        self.called.add(method)
        return ""


def generate(template: str, out: Path, *arguments: str) -> None:
    generators = list((REPO_ROOT / "Templates" / template).glob("generate*.py"))
    check(len(generators) == 1, f"{template} has one scene generator")
    subprocess.run([sys.executable, "-I", str(generators[0]), "--out", str(out), *arguments], check=True, stdout=subprocess.DEVNULL)
    check(out.is_file(), f"generated {out.name}")


def wait_state(s: Session, state: str, timeout: float = 30.0) -> None:
    deadline = time.monotonic() + timeout
    while True:
        current = s.call("play_state")
        if current["state"] == state and not current["transitioning"]:
            return
        if time.monotonic() > deadline:
            raise AssertionError(f"play_state did not reach {state}: {current}")
        time.sleep(0.1)


def expect_invalid(client: AutomationClient, method: str, params: dict, fragment: str) -> None:
    try:
        client.call(method, params)
    except AutomationError as error:
        check(error.code == -32602 and fragment in error.rpc_message, f"{method} {json.dumps(params)} -> -32602 '{error.rpc_message}'")
        return
    raise AssertionError(f"{method} {params} should fail with -32602")


def check_descriptors(client: AutomationClient) -> dict[str, dict]:
    discovered = client.call("rpc.discover")
    names = discovered["methods"]
    descriptors = {d["name"]: d for d in discovered["descriptors"]}
    check(discovered["problems"] == [], f"no schema registration problems ({discovered['problems']})")
    check(len(names) >= MIN_METHODS and sorted(names) == sorted(descriptors), f"{len(names)} methods, one descriptor each")
    check(sorted(client.call("engine.info")["methods"]) == sorted(names), "engine.info lists the same methods")
    for name, d in descriptors.items():
        if not d["description"] or d["params"].get("type") != "object" or not isinstance(d["result"], dict):
            raise AssertionError(f"{name}: incomplete descriptor {d}")
        if d["params"].get("additionalProperties") is not False:
            raise AssertionError(f"{name}: params schema should reject unknown properties")
        for part in ("params", "result"):
            bad = unsupported_keywords(d[part], f"{name}.{part}")
            if bad or "$ref" in json.dumps(d[part]):
                raise AssertionError(f"{name}: unsupported schema keywords {bad}")
        for error in d["errors"]:
            if not isinstance(error.get("code"), int) or not error.get("when"):
                raise AssertionError(f"{name}: bad errors entry {error}")
    check(True, "every descriptor has a description, an object params schema and a result schema in the supported subset")
    groups = sorted({d["group"] for d in descriptors.values()})
    check({"core", "editor", "input", "ui", "physics", "assets"} <= set(groups), f"groups {groups}")
    only = client.call("rpc.discover", {"method": "scene.load"})
    check(only["methods"] == ["scene.load"] and len(only["descriptors"]) == 1, "rpc.discover {method} returns one descriptor")
    check(validate(descriptors["rpc.discover"]["result"], discovered, "result") == "", "rpc.discover matches its own result schema")

    # ---- engine-side params validation ----
    expect_invalid(client, "entity.get", {}, "missing required property 'id'")
    expect_invalid(client, "entity.get", {"id": "7"}, "params.id: expected integer")
    expect_invalid(client, "entity.setTransform", {"id": 1, "position": [0, 1]}, "params.position")
    expect_invalid(client, "scene.load", {"path": "x.scene", "addtive": True}, "unknown property 'addtive'")
    expect_invalid(client, "play.state", {"verbose": True}, "takes no parameters")
    expect_invalid(client, "capture.view", {"path": "C:/x.png", "view": "side"}, "params.view: must be one of")
    expect_invalid(client, "log.tail", {"minLevel": 9}, "params.minLevel: must be <= 5")
    expect_invalid(client, "editor.selection.set", {"mode": "invert"}, "params.mode")
    expect_invalid(client, "input.action.hold", {"action": "Jump", "value": [1]}, "params.value")
    expect_invalid(client, "ui.navigate", {"direction": "north"}, "params.direction")
    expect_invalid(client, "physics.joints", {"id": -1}, "params.id: must be >= 0")
    expect_invalid(client, "component.set", {"id": 1, "component": "NameComponent"}, "missing required property 'fields'")
    expect_invalid(client, "assets.create", {"kind": "texture", "path": "Asset/x.png"}, "params.kind")
    try:
        client.call("no.such.method")
        raise AssertionError("unknown method should fail")
    except AutomationError as error:
        check(error.code == -32601, "unknown method -> -32601")
    return descriptors


def check_tools(mcp: McpProcess, descriptors: dict[str, dict]) -> None:
    tools = {t["name"]: t for t in mcp.result("tools/list")["tools"]}
    for name, d in descriptors.items():
        tool = tools.get(tool_name(name))
        if tool is None:
            raise AssertionError(f"no tool for {name} ({tool_name(name)})")
        if tool["inputSchema"] != d["params"]:
            raise AssertionError(f"{tool['name']}: inputSchema differs from the descriptor")
        if tool.get("outputSchema") != d["result"]:
            raise AssertionError(f"{tool['name']}: outputSchema differs from the descriptor")
    check(len(tools) == len(descriptors) + 1, f"tools/list: {len(descriptors)} engine tools + engine_launch")
    missing = [n for n in LEGACY_TOOLS if n not in tools]
    check(not missing, f"the 14 pre-ISSUE-098 tool names still exist ({missing})")


def exercise(s: Session, work: Path, scenes: dict[str, Path]) -> None:
    info = s.call("engine_info")
    check(info["hidden"] and "engine.automation" in info["modules"], "engine_info (hidden engine)")
    s.call("rpc_discover", method="play.state")

    # alias: the dotted method name works as a tool name
    aliased = s.call_raw("entity.query", limit=1)
    check(not aliased["isError"], "dotted method name accepted as a tool alias")
    invalid = s.call_raw("entity_get", id="nope")
    check(invalid["isError"] and "-32602" in invalid["content"][0]["text"], "schema violation comes back as a tool error with -32602")

    # ---- physics: joints ----
    loaded = s.call("scene_load", path=str(scenes["joints"]))
    check(loaded["entityCount"] > 10, f"loaded joint gallery ({loaded['entityCount']} entities)")
    s.call("scene_list")
    joints = s.call("physics_joints")["joints"]
    check(len(joints) >= 5, f"physics_joints lists {len(joints)} joints in edit mode")
    first = joints[0]
    check(len(s.call("physics_joints", id=first["id"])["joints"]) == 1, "physics_joints id filter")
    s.call("play_start")
    wait_state(s, "playing")
    time.sleep(2.0)
    created = [j for j in s.call("physics_joints")["joints"] if j["created"]]
    check(len(created) >= 5, f"{len(created)} joints created while playing")
    s.call("perf_snapshot")
    cursor = s.call("log_tail", since=0, limit=1)["last"]
    s.call("play_stop")
    wait_state(s, "stopped")
    tail = s.call("log_tail", since=cursor, limit=50, minLevel=0)
    check(tail["last"] >= cursor, f"log_tail returned {len(tail['entries'])} entries")

    # ---- physics: character controller ----
    s.call("scene_load", path=str(scenes["cct"]))
    characters = s.call("physics_characters")["characters"]
    check(len(characters) >= 1, f"physics_characters lists {len(characters)} controller(s)")

    # ---- schema.* (ISSUE-100) ----
    components = s.call("schema_components")
    check(components["componentCount"] >= 100 and components["problems"] == [], f"schema_components ({components['completeCount']}/{components['componentCount']} described)")
    light = s.call("schema_components", name="LightComponent")
    check(light["name"] == "LightComponent" and light["complete"], "schema_components name filter")
    check("properties" in s.call("schema_components", name="LightComponent", format="jsonschema"), "schema_components jsonschema")
    check("-32000" in s.app_error("schema_components", name="NoSuchComponent"), "schema_components refuses an unknown name")
    systems = s.call("schema_systems")
    check(systems["taskCount"] == len(systems["tasks"]) > 0, f"schema_systems lists {systems['taskCount']} tasks")
    validated = s.call("schema_validate_scene", path=str(scenes["cct"]))
    check(validated["fileCount"] == 1 and validated["errors"] == 0, f"schema_validate_scene file ({validated['warnings']} warning(s))")
    text = s.call("schema_validate_scene", text="Entities:\n  - Entity: 1\n    Components:\n      - Component: Missing\n")
    check(text["errors"] == 1 and text["diagnostics"][0]["code"] == "unknown-component", "schema_validate_scene text")

    # ---- profiler.* (ISSUE-073) ----
    started = s.call("profiler_start", capacity=600, clear=True)
    check(started["recording"] and started["capacity"] == 600, "profiler_start")
    time.sleep(1.0)
    check(s.call("profiler_status")["recording"], "profiler_status while recording")
    stopped = s.call("profiler_stop")
    check(not stopped["recording"] and stopped["frames"] >= 1, f"profiler_stop recorded {stopped['frames']} frame(s)")
    recording = work / "profiler_recording.json"
    saved = s.call("profiler_save", path=str(recording))
    check(recording.is_file() and saved["frames"] == stopped["frames"], "profiler_save")
    loaded = s.call("profiler_load", path=str(recording))
    check(loaded["frames"] == saved["frames"] and loaded["lastSerial"] == saved["lastSerial"], "profiler_load round trip")
    check(s.call("profiler_status")["hasLoaded"], "profiler_status sees the loaded file")
    frame = s.call("profiler_frame", source="file", serial=loaded["lastSerial"], depth=2)
    check(frame["serial"] == loaded["lastSerial"] and len(frame["threads"]) >= 1, "profiler_frame (file)")
    s.call("profiler_frame")
    check("-32000" in s.app_error("profiler_frame", serial=0), "profiler_frame refuses a frame outside the recording")
    relative = s.call_raw("profiler_save", path="relative.json")
    check(relative["isError"] and "-32602" in relative["content"][0]["text"], "profiler_save refuses a relative path")
    s.call("profiler_start", frames=5)

    # ---- entities and editor.* ----
    entities = s.call("entity_query", component="TransformComponent", limit=500)["entities"]
    roots = []
    for entity in entities:
        detail = s.call("entity_get", id=entity["id"])
        if int((detail["components"].get("TransformComponent") or {}).get("Parent", 0)) == 0 and "CameraComponent" not in detail["components"]:
            roots.append(entity)
        if len(roots) == 2:
            break
    check(len(roots) == 2, "found two root entities")
    ids = [e["id"] for e in roots]
    moved = s.call("entity_set_transform", id=ids[0], position=roots[0]["transform"]["position"])
    check(moved["id"] == ids[0], "entity_set_transform")
    selection = s.call("editor_selection_set", ids=ids)
    check(selection["count"] == 2 and selection["active"] == ids[-1], "editor_selection_set")
    check(s.call("editor_selection_get")["count"] == 2, "editor_selection_get")
    settings = s.call("editor_scene_view_set", space="global", pivot="center", translateSnap=0.5)
    check(settings["translateSnap"] == 0.5, "editor_scene_view_set")
    s.call("editor_scene_view_get")
    before = s.call("entity_get", id=ids[0])["transform"]["position"]
    s.call("editor_transform_selection", translation=[0.5, 0.0, 0.0], snap=False)
    undo = s.call("editor_undo")
    check(undo["undone"], f"editor_undo '{undo['description']}'")
    after = s.call("entity_get", id=ids[0])["transform"]["position"]
    check(all(abs(a - b) < 1e-4 for a, b in zip(before, after)), "undo restored the position")
    s.call("editor_redo")
    s.call("editor_undo")
    common = s.call("editor_inspector_common")["components"]
    check("TransformComponent" in common, "editor_inspector_common")
    values = s.call("editor_inspector_values", component="TransformComponent", path="Position.x")
    check(len(values["values"]) == 2, "editor_inspector_values")
    edited = s.call("editor_inspector_set", component="TransformComponent", field="Scale", axis=1, value=2.0)
    check(edited["changed"] == 2, "editor_inspector_set")
    s.call("editor_undo")
    s.call("editor_camera_get")
    s.call("editor_frame_selected")
    camera = s.call("editor_camera_get")
    s.call("editor_camera_set", position=camera["position"], rotationEuler=camera["rotationEuler"])
    duplicated = s.call("editor_selection_duplicate")
    check(duplicated["duplicated"] == 2, "editor_selection_duplicate")
    s.call("editor_undo")
    s.call("editor_selection_set", ids=ids)
    check(s.call("editor_selection_parent", parent=ids[1])["changed"] >= 1, "editor_selection_parent")
    s.call("editor_undo")
    s.call("editor_selection_set", ids=ids)
    check(s.call("editor_selection_delete")["deleted"] >= 2, "editor_selection_delete")
    s.call("editor_undo")
    s.call("editor_selection_set", mode="clear")

    # ---- capture ----
    shot = None
    for _ in range(20):
        if not s.app_error("capture_view", view="editor", path=str(work / "editor.png")):
            shot = work / "editor.png"
            break
        time.sleep(0.5)
    check(shot is not None and shot.stat().st_size > 1000, "capture_view editor")
    check(any(c["type"] == "image" for c in s.last_content), "capture_view returned the PNG inline")

    # ---- input.* ----
    actions = s.call("input_actions")
    names = [f"{m['name']}/{a['name']}" for m in actions["maps"] for a in m["actions"]]
    log(f"input actions: {names[:8]}{' ...' if len(names) > 8 else ''}")
    if names:
        action = names[0]
        s.call("input_action_read", action=action)
        s.call("input_action_press", action=action, frames=2)
        s.call("input_action_hold", action=action, value=1.0)
        s.call("input_action_release", action=action)
        map_name = actions["maps"][0]["name"]
        s.call("input_map_enable", map=map_name, enabled=True)
        s.call("input_map_switch", map=map_name)
        # Rebind the first non-composite binding, save, reset, load it back.
        simple = [(m["name"], a["name"], b["index"]) for m in actions["maps"] for a in m["actions"]
                  for b in a["bindings"] if b["composite"] == "None"]
        if simple:
            m, a, b = simple[0]
            rebound = s.call("input_binding_set", map=m, action=a, binding=b, path="<Keyboard>/k")
            check(rebound["path"].lower() == "<keyboard>/k", f"input_binding_set {m}/{a} -> {rebound['path']}")
            saved = s.call("input_bindings_save", path=str(work / "bindings.yaml"))
            check(saved["overrides"] >= 1, "input_bindings_save")
            s.call("input_binding_reset")
            check(s.call("input_bindings_load", path=str(work / "bindings.yaml"))["overrides"] == saved["overrides"], "input_bindings_load")
    else:
        check(s.app_error("input_action_read", action="NoSuchAction") != "", "input_action_read refuses an unknown action")
    check(s.call("input_action_release") == {"released": "all"}, "input_action_release (all)")
    check(s.call("input_binding_reset") == {"cleared": "all"}, "input_binding_reset (all)")

    # ---- ui.* ----
    s.call("scene_load", path=str(scenes["ui"]))
    widgets = s.call("ui_widgets")["widgets"]
    check(len(widgets) >= 3, f"ui_widgets lists {len(widgets)} widgets ({sorted({w['kind'] for w in widgets})})")
    s.call("ui_widgets", visibleOnly=True)
    s.call("ui_selected")
    s.call("ui_events")
    s.call("ui_navigate", direction="down")
    s.call("ui_pointer", x=10, y=10)
    check(s.call("ui_pointer", release=True)["override"] is False, "ui_pointer release")
    buttons = [w for w in widgets if w["kind"] == "Button"]
    if buttons:
        s.app_error("ui_focus", name=buttons[0]["name"])  # hidden result panel: refused (-32000) is fine
        s.app_error("ui_click", name=buttons[0]["name"])
    s.app_error("ui_value", name=widgets[0]["name"])

    # ---- assets.* (hidden launches start with hot reload off; keep it off) ----
    if not s.app_error("assets_hot_reload_status", since=0):
        s.call("assets_hot_reload_set", enabled=False)
    else:
        s.app_error("assets_hot_reload_set", enabled=False)

    # ---- authoring (ISSUE-099; mcp_authoring_selftest.py covers the changes) ----
    types = [t["name"] for t in s.call("component_types")["types"]]
    check("TransformComponent" in types and "ScriptComponent" in types, f"component_types lists {len(types)} types")
    s.call("component_get", id=widgets[0]["id"])
    s.call("assets_search", importer="Scene", limit=5)
    s.call("script_list")
    s.call("prefab_status", id=widgets[0]["id"])

    # ---- resources and prompts ----
    resources = [r["uri"] for r in s.mcp.result("resources/list")["resources"]]
    check({"gameengine://methods", "gameengine://scenes", "gameengine://log/tail"} <= set(resources), f"resources/list {resources}")
    for uri in resources + [f"gameengine://entity/{widgets[0]['id']}", "gameengine://methods/scene.load"]:
        contents = s.mcp.result("resources/read", {"uri": uri})["contents"]
        json.loads(contents[0]["text"])
    check(True, "every resource reads as JSON")
    templates = s.mcp.result("resources/templates/list")["resourceTemplates"]
    check(len(templates) >= 2, "resources/templates/list")
    prompts = [p["name"] for p in s.mcp.result("prompts/list")["prompts"]]
    check("playtest_scene" in prompts, f"prompts/list {prompts}")
    text = s.mcp.result("prompts/get", {"name": "playtest_scene", "arguments": {"scene": "Main.scene"}})["messages"][0]["content"]["text"]
    check("Main.scene" in text, "prompts/get fills the arguments")

    groups: dict[str, int] = {}
    for method in s.called:
        group = s.descriptors[method]["group"]
        groups[group] = groups.get(group, 0) + 1
    untested = sorted(set(s.descriptors) - s.called - {"engine.quit"})
    log(f"called {len(s.called)} of {len(s.descriptors)} methods through MCP by group {groups}; not called: {untested}")
    check({"core", "editor", "input", "ui", "physics", "assets"} <= set(groups), "every group was exercised")


def run(work: Path) -> None:
    scenes = {"joints": work / "Joints.scene", "cct": work / "Cct.scene", "ui": work / "PrismRun.scene"}
    generate("CharacterPhysics", scenes["joints"], "--variant", "Joints")
    generate("CharacterPhysics", scenes["cct"], "--variant", "Cct")
    generate("PrismRun", scenes["ui"], "--grid", "2")

    port = free_port()
    mcp = McpProcess(["--port", str(port), "--cache", str(work / "catalog.json")])
    engine = None
    quit_sent = False
    try:
        init = mcp.result("initialize", {"protocolVersion": PROTOCOL, "capabilities": {}, "clientInfo": {"name": "selftest", "version": "1"}})
        mcp.notify("notifications/initialized")
        check(init["protocolVersion"] == PROTOCOL and init["capabilities"]["tools"]["listChanged"], f"initialize negotiated {PROTOCOL}")
        tools = mcp.result("tools/list")["tools"]
        check([t["name"] for t in tools] == ["engine_launch"] and "not attached" in tools[0]["description"],
              "without an engine only engine_launch is listed, with the reason")
        refused = mcp.result("tools/call", {"name": "engine_info", "arguments": {}})
        check(refused["isError"] and "not attached" in refused["content"][0]["text"], "an engine tool explains that no engine is attached")

        log("starting hidden Debug engine through Invoke-EngineCheck.ps1 ...")
        started = time.monotonic()
        engine = launch_engine(port=port, label="ISSUE-098: MCP schema selftest", seconds=900)
        log(f"automation server up on 127.0.0.1:{port} after {time.monotonic() - started:.1f} s")
        check(mcp.wait_notification("notifications/tools/list_changed", 30), "the bridge attached by itself and sent tools/list_changed")

        with AutomationClient(port) as client:
            descriptors = check_descriptors(client)
        check_tools(mcp, descriptors)
        check((work / "catalog.json").is_file(), "the bridge cached the tool list")

        session = Session(mcp, descriptors)
        exercise(session, work, scenes)
        session.call("engine_quit")
        quit_sent = True
    finally:
        mcp.close()
        if engine is not None and not quit_sent:
            try:
                with AutomationClient(port, timeout=10) as client:
                    client.call("engine.quit")
            except Exception:  # noqa: BLE001
                pass

    exit_code = engine.wait(timeout=180)
    time.sleep(0.5)
    log(engine.result_line or "(no [verify] result line)")
    check(exit_code == 0, f"Invoke-EngineCheck exit code {exit_code}")


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--work", help="work folder (default: a new folder under %%TEMP%%)")
    parser.add_argument("--keep", action="store_true", help="keep the work folder")
    args = parser.parse_args()
    work = Path(args.work) if args.work else Path(tempfile.mkdtemp(prefix="GameEngineMcpSchemaTest-"))
    work.mkdir(parents=True, exist_ok=True)
    log(f"work folder: {work}")
    try:
        run(work)
    except Exception as error:  # noqa: BLE001
        log(f"FAILED: {type(error).__name__}: {error}")
        return 1
    finally:
        if not args.keep and not args.work:
            shutil.rmtree(work, ignore_errors=True)
    log("PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
