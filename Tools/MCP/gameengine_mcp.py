"""GameEngine MCP bridge: a stdio MCP server that forwards tool calls to the
engine's Automation server (engine.automation, JSON-RPC on 127.0.0.1).

Usage (see README.md for client configuration):

    python -I Tools/MCP/gameengine_mcp.py --port 47811        # attach to a running engine
    python -I Tools/MCP/gameengine_mcp.py --launch [--project <dir>] [--scene <path>]
                                                             # start a hidden Debug engine on first use

With --launch the engine is started through Tools/Verify/Invoke-EngineCheck.ps1
(hidden, Debug, low priority, memory-limited, machine-wide queue). It is never
started visibly. The `engine_launch` tool does the same on demand.

Python standard library only.
"""

from __future__ import annotations

import argparse
import base64
import json
import sys
import threading
import traceback
from pathlib import Path
from typing import Any, Callable, Optional

sys.path.insert(0, str(Path(__file__).resolve().parent))
from engine_client import AutomationClient, AutomationError, EngineLaunch, launch_engine  # noqa: E402

SERVER_NAME = "gameengine"
SERVER_VERSION = "0.1.0"
DEFAULT_PROTOCOL = "2024-11-05"


def _schema(properties: Optional[dict] = None, required: Optional[list[str]] = None) -> dict:
    schema: dict[str, Any] = {"type": "object", "properties": properties or {}}
    if required:
        schema["required"] = required
    return schema


VEC3 = {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}

# MCP tool name -> (engine method, description, input schema)
TOOLS: dict[str, tuple[str, str, dict]] = {
    "engine_info": ("engine.info", "Engine version, project, active modules, play state and frame number.", _schema()),
    "scene_list": ("scene.list", "List the active scenes with their file paths and entity counts.", _schema()),
    "scene_load": (
        "scene.load",
        "Load a scene file (replaces the open scenes unless additive). Requires the stopped play state. "
        "Relative paths resolve against the project root, then the engine root.",
        _schema({"path": {"type": "string"}, "additive": {"type": "boolean"}}, ["path"]),
    ),
    "play_start": ("play.start", "Enter play mode (scripts, physics and animation run). Poll play_state until 'playing'.", _schema()),
    "play_stop": ("play.stop", "Stop play mode; the scene is restored to its pre-play state.", _schema()),
    "play_state": ("play.state", "Current play state (playing/stopped/paused), whether a transition is pending, frame and time.", _schema()),
    "entity_query": (
        "entity.query",
        "Find entities by exact name (or substring with contains=true) and/or by component name as in the scene file (e.g. TransformComponent). "
        "Returns ids, scene, names and transforms.",
        _schema({
            "name": {"type": "string"},
            "contains": {"type": "boolean"},
            "component": {"type": "string"},
            "scene": {"type": "string"},
            "limit": {"type": "integer", "minimum": 1},
        }),
    ),
    "entity_get": (
        "entity.get",
        "All components of one entity, serialized the same way as the scene file.",
        _schema({"id": {"type": "integer"}, "scene": {"type": "string"}}, ["id"]),
    ),
    "entity_set_transform": (
        "entity.setTransform",
        "Set local position / rotationEuler (radians) / scale of an entity. Physics bodies may override it while playing.",
        _schema({"id": {"type": "integer"}, "scene": {"type": "string"}, "position": VEC3, "rotationEuler": VEC3, "scale": VEC3}, ["id"]),
    ),
    "capture_view": (
        "capture.view",
        "Write a PNG of a view: player (scene camera, after post effects), editor, or final (whole window). "
        "path must be an absolute .png path. The image is also returned inline.",
        _schema({"view": {"type": "string", "enum": ["player", "editor", "final"]}, "path": {"type": "string"}}, ["path"]),
    ),
    "log_tail": (
        "log.tail",
        "Engine log entries after sequence number `since` (0 = from the start of the buffer). "
        "minLevel: 0 trace .. 5 critical (default 2 = info). Pass the returned `last` as the next `since`.",
        _schema({"since": {"type": "integer"}, "minLevel": {"type": "integer"}, "limit": {"type": "integer"}}),
    ),
    "perf_snapshot": ("perf.snapshot", "FPS, CPU frame breakdown (ms) and process memory.", _schema()),
    "engine_quit": ("engine.quit", "Close the engine normally.", _schema()),
}

LOCAL_TOOLS = {
    "engine_launch": (
        "Start a hidden Debug engine with the automation server (through Tools/Verify/Invoke-EngineCheck.ps1) "
        "and attach to it. Waits for the machine-wide check queue.",
        _schema({"project": {"type": "string"}, "scene": {"type": "string"}, "profile": {"type": "string", "enum": ["Minimal", "Default", "Full"]}}),
    ),
}


class Bridge:
    def __init__(self, args: argparse.Namespace):
        self.args = args
        self.client: Optional[AutomationClient] = None
        self.launch: Optional[EngineLaunch] = None
        self.lock = threading.Lock()
        if args.port:
            self.client = AutomationClient(args.port)

    def ensure_client(self) -> AutomationClient:
        if self.client is None:
            if not self.args.launch:
                raise RuntimeError("not attached to an engine: start the bridge with --port <n> or --launch, or call engine_launch")
            self.start_engine(self.args.project, self.args.scene, self.args.profile)
        assert self.client is not None
        return self.client

    def start_engine(self, project: Optional[str], scene: Optional[str], profile: str) -> dict:
        if self.client is not None:
            self.client.close()
            self.client = None
        self.launch = launch_engine(project=project, scene=scene, profile=profile, label="mcp: gameengine bridge")
        self.client = AutomationClient(self.launch.port)
        return {"port": self.launch.port, "info": self.client.call("engine.info")}

    def call_tool(self, name: str, arguments: dict) -> list[dict]:
        with self.lock:
            if name == "engine_launch":
                result = self.start_engine(arguments.get("project"), arguments.get("scene"), arguments.get("profile", "Minimal"))
                return [{"type": "text", "text": json.dumps(result, ensure_ascii=False, indent=1)}]
            if name not in TOOLS:
                raise KeyError(name)
            method = TOOLS[name][0]
            result = self.ensure_client().call(method, arguments)
            content = [{"type": "text", "text": json.dumps(result, ensure_ascii=False, indent=1)}]
            if name == "capture_view":
                png = Path(result.get("path", ""))
                if png.is_file() and png.stat().st_size <= 8 * 1024 * 1024:
                    content.append({"type": "image", "mimeType": "image/png", "data": base64.b64encode(png.read_bytes()).decode("ascii")})
            if name == "engine_quit":
                self.client.close()
                self.client = None
            return content


def tool_list() -> list[dict]:
    tools = [{"name": n, "description": d, "inputSchema": s} for n, (_m, d, s) in TOOLS.items()]
    tools += [{"name": n, "description": d, "inputSchema": s} for n, (d, s) in LOCAL_TOOLS.items()]
    return tools


def serve(bridge: Bridge, read_line: Callable[[], str], write: Callable[[dict], None]) -> None:
    while True:
        line = read_line()
        if not line:
            return
        line = line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError as error:
            write({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": f"parse error: {error}"}})
            continue
        method = message.get("method")
        request_id = message.get("id")
        params = message.get("params") or {}
        if request_id is None:
            continue  # notifications (notifications/initialized, cancelled, ...)

        def reply(result: Any) -> None:
            write({"jsonrpc": "2.0", "id": request_id, "result": result})

        if method == "initialize":
            reply({
                "protocolVersion": params.get("protocolVersion", DEFAULT_PROTOCOL),
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
                "instructions": "Drives a GameEngine editor through its localhost automation server. "
                                "scene_load needs the stopped play state; after play_start poll play_state.",
            })
        elif method == "ping":
            reply({})
        elif method == "tools/list":
            reply({"tools": tool_list()})
        elif method == "tools/call":
            name = params.get("name", "")
            try:
                reply({"content": bridge.call_tool(name, params.get("arguments") or {}), "isError": False})
            except KeyError:
                write({"jsonrpc": "2.0", "id": request_id, "error": {"code": -32602, "message": f"unknown tool: {name}"}})
            except AutomationError as error:
                reply({"content": [{"type": "text", "text": f"engine error: {error}"}], "isError": True})
            except Exception as error:  # noqa: BLE001 - reported to the MCP client
                reply({"content": [{"type": "text", "text": f"{type(error).__name__}: {error}"}], "isError": True})
        else:
            write({"jsonrpc": "2.0", "id": request_id, "error": {"code": -32601, "message": f"method not found: {method}"}})


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", type=int, help="attach to an engine already listening on 127.0.0.1:<port>")
    parser.add_argument("--launch", action="store_true", help="start a hidden Debug engine on first use")
    parser.add_argument("--project", help="project root for --launch")
    parser.add_argument("--scene", help="start scene for --launch")
    parser.add_argument("--profile", default="Minimal", choices=["Minimal", "Default", "Full"])
    args = parser.parse_args()

    stdin = sys.stdin.buffer
    stdout = sys.stdout.buffer
    write_lock = threading.Lock()

    def read_line() -> str:
        return stdin.readline().decode("utf-8", errors="replace")

    def write(message: dict) -> None:
        data = (json.dumps(message, ensure_ascii=False) + "\n").encode("utf-8")
        with write_lock:
            stdout.write(data)
            stdout.flush()

    try:
        bridge = Bridge(args)
    except OSError as error:
        print(f"[gameengine-mcp] cannot attach to 127.0.0.1:{args.port}: {error}", file=sys.stderr)
        return 1
    try:
        serve(bridge, read_line, write)
    except Exception:  # noqa: BLE001
        traceback.print_exc(file=sys.stderr)
        return 1
    finally:
        if bridge.client is not None and bridge.launch is not None:
            # A bridge-launched engine is closed with the bridge.
            try:
                bridge.client.call("engine.quit")
            except Exception:  # noqa: BLE001
                pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
