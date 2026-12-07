"""GameEngine MCP bridge: a stdio MCP server that forwards tool calls to the
engine's Automation server (engine.automation, JSON-RPC on 127.0.0.1).

Usage (see README.md for client configuration):

    python -I Tools/MCP/gameengine_mcp.py [--port 47811]            # attach to a running engine (default port 47811)
    python -I Tools/MCP/gameengine_mcp.py --launch [--project <dir>] [--scene <path>]
                                                                    # start a hidden Debug engine on first use

The tools are generated from the engine's `rpc.discover` descriptors (ISSUE-098): every automation
method becomes one tool whose inputSchema / outputSchema are the method's params / result JSON
Schemas. Tool name = method name with dots -> underscores and camelCase -> snake_case
(`entity.setTransform` -> `entity_set_transform`); the dotted method name is accepted as an alias.
The local `engine_launch` tool starts a hidden Debug engine through Tools/Verify/Invoke-EngineCheck.ps1
(hidden, Debug, low priority, memory-limited, machine-wide queue). It is never started visibly.

While no engine is attached the bridge lists `engine_launch` plus the tools of the last engine it saw
(a cache file); calling one of those explains how to start the engine. When an engine appears (attach,
launch) and the tool set changes, the bridge sends notifications/tools/list_changed.

Python standard library only.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import re
import sys
import tempfile
import threading
import traceback
from pathlib import Path
from typing import Any, Callable, Optional

sys.path.insert(0, str(Path(__file__).resolve().parent))
from engine_client import REPO_ROOT, AutomationClient, AutomationError, EngineLaunch, launch_engine  # noqa: E402

SERVER_NAME = "gameengine"
SERVER_VERSION = "0.2.0"
DEFAULT_PORT = 47811
# Newest first. The client's version is used when supported, otherwise the newest.
PROTOCOL_VERSIONS = ["2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"]
STRUCTURED_OUTPUT_SINCE = "2025-06-18"  # outputSchema / structuredContent
ANNOTATIONS_SINCE = "2025-03-26"        # tool annotations
WATCH_INTERVAL = 3.0
BOM = "﻿"  # Windows PowerShell pipes prepend one

LAUNCH_SCHEMA = {
    "type": "object",
    "properties": {
        "project": {"type": "string", "description": "Project root (omit for legacy repo-root mode)"},
        "scene": {"type": "string", "description": "Start scene"},
        "profile": {"type": "string", "enum": ["Minimal", "Default", "Full"], "description": "Module profile (default Minimal)"},
    },
    "additionalProperties": False,
}
LAUNCH_DESCRIPTION = (
    "Start a hidden Debug engine with the automation server (through Tools/Verify/Invoke-EngineCheck.ps1) "
    "and attach to it. Waits for the machine-wide check queue. Replaces the attached engine, if any."
)

# Methods that only read state (MCP readOnlyHint). Everything else may change the engine.
READ_ONLY_SUFFIXES = (".get", ".list", ".state", ".info", ".query", ".tail", ".snapshot", ".read", ".discover",
                      ".actions", ".widgets", ".selected", ".events", ".joints", ".characters", ".common", ".values",
                      ".types", ".search", ".status")


def tool_name(method: str) -> str:
    """entity.setTransform -> entity_set_transform (MCP tool names: [a-zA-Z0-9_-])."""
    return re.sub(r"(?<=[a-z0-9])([A-Z])", r"_\1", method).replace(".", "_").lower()


def fallback_descriptor(method: str) -> dict:
    """Descriptor for an engine that predates ISSUE-098 (rpc.discover returns names only)."""
    return {"name": method, "group": method.split(".", 1)[0], "description": f"Engine automation method {method}.",
            "params": {"type": "object", "properties": {}, "additionalProperties": True},
            "result": {"type": "object"}, "errors": []}


class EngineUnavailable(Exception):
    pass


class Bridge:
    def __init__(self, args: argparse.Namespace, notify: Callable[[str], None] = lambda _method: None):
        self.args = args
        self.notify = notify
        self.client: Optional[AutomationClient] = None
        self.launch: Optional[EngineLaunch] = None
        self.lock = threading.RLock()
        self.port: Optional[int] = args.port if args.port else (None if args.launch else DEFAULT_PORT)
        self.protocol = PROTOCOL_VERSIONS[-1]
        self.descriptors: list[dict] = []
        self.catalog_source = "none"  # engine | cache | none
        self.detached_reason = "no engine attached yet"
        self.cache_path = None if args.no_cache else Path(args.cache) if args.cache else self.default_cache_path()
        self.load_cache()
        if self.port:
            self.try_attach(self.port)

    # ---- catalog ----

    @staticmethod
    def default_cache_path() -> Path:
        digest = hashlib.sha1(str(REPO_ROOT).lower().encode("utf-8")).hexdigest()[:8]
        return Path(tempfile.gettempdir()) / "GameEngineMCP" / f"catalog-{digest}.json"

    def load_cache(self) -> None:
        if not self.cache_path or not self.cache_path.is_file():
            return
        try:
            cached = json.loads(self.cache_path.read_text(encoding="utf-8"))
            if isinstance(cached.get("descriptors"), list):
                self.descriptors = cached["descriptors"]
                self.catalog_source = "cache"
        except (OSError, ValueError):
            pass

    def save_cache(self) -> None:
        if not self.cache_path:
            return
        try:
            self.cache_path.parent.mkdir(parents=True, exist_ok=True)
            self.cache_path.write_text(json.dumps({"descriptors": self.descriptors}, ensure_ascii=False), encoding="utf-8")
        except OSError:
            pass

    def signature(self) -> tuple:
        return tuple(sorted(d["name"] for d in self.descriptors))

    def set_descriptors(self, discovered: Any) -> None:
        before = self.signature()
        descriptors = discovered.get("descriptors") if isinstance(discovered, dict) else None
        if not isinstance(descriptors, list):
            descriptors = [fallback_descriptor(m) for m in (discovered or {}).get("methods", [])]
        self.descriptors = descriptors
        self.catalog_source = "engine"
        self.save_cache()
        if self.signature() != before:
            self.notify("notifications/tools/list_changed")
            self.notify("notifications/resources/list_changed")

    def descriptor(self, name: str) -> Optional[dict]:
        for d in self.descriptors:
            if name in (d["name"], tool_name(d["name"]), d["name"].replace(".", "_")):
                return d
        return None

    # ---- engine connection ----

    def try_attach(self, port: int) -> bool:
        with self.lock:
            if self.client is not None:
                return True
            try:
                client = AutomationClient(port, connect_timeout=1.0)
            except OSError as error:
                self.detached_reason = f"no engine is listening on 127.0.0.1:{port} ({error.__class__.__name__})"
                return False
            try:
                discovered = client.call("rpc.discover")
            except (OSError, ValueError, AutomationError) as error:
                client.close()
                self.detached_reason = f"the engine on port {port} did not answer rpc.discover: {error}"
                return False
            self.client = client
            self.port = port
            self.detached_reason = ""
            self.set_descriptors(discovered)
            return True

    def detach(self, reason: str) -> None:
        if self.client is not None:
            self.client.close()
        self.client = None
        self.detached_reason = reason

    def not_running_message(self) -> str:
        how = []
        if self.port:
            how.append(f"start the engine with --automation-port {self.port} (or enable engine.automation in the project for port {DEFAULT_PORT})")
        how.append("call the engine_launch tool to start a hidden Debug engine")
        return f"GameEngine is not attached: {self.detached_reason}. To use the engine tools, " + ", or ".join(how) + "."

    def ensure_client(self) -> AutomationClient:
        if self.client is None:
            if self.port and self.try_attach(self.port):
                pass
            elif self.args.launch:
                self.start_engine(self.args.project, self.args.scene, self.args.profile)
            else:
                raise EngineUnavailable(self.not_running_message())
        assert self.client is not None
        return self.client

    def start_engine(self, project: Optional[str], scene: Optional[str], profile: str) -> dict:
        self.detach("replaced by engine_launch")
        self.launch = launch_engine(project=project, scene=scene, profile=profile, label="mcp: gameengine bridge")
        if not self.try_attach(self.launch.port):
            raise EngineUnavailable(self.not_running_message())
        assert self.client is not None
        return {"port": self.launch.port, "info": self.client.call("engine.info")}

    def call_engine(self, method: str, params: dict) -> Any:
        client = self.ensure_client()
        try:
            return client.call(method, params)
        except (OSError, ConnectionError, ValueError) as error:
            self.detach(f"the connection to the engine was lost ({error})")
            raise EngineUnavailable(self.not_running_message()) from error

    def watch(self, stop: threading.Event) -> None:
        """Attach when an engine appears on the configured port (sends list_changed)."""
        while not stop.wait(WATCH_INTERVAL):
            if self.client is None and self.port and self.lock.acquire(blocking=False):
                try:
                    self.try_attach(self.port)
                finally:
                    self.lock.release()

    # ---- MCP: tools ----

    def structured(self) -> bool:
        return self.protocol >= STRUCTURED_OUTPUT_SINCE

    def tool_list(self) -> list[dict]:
        tools = []
        for d in self.descriptors:
            description = d.get("description", "")
            errors = [e for e in d.get("errors", []) if isinstance(e, dict)]
            if errors:
                description += " Errors: " + "; ".join(f"{e.get('code')} when {e.get('when')}" for e in errors) + "."
            if d["name"] == "capture.view":
                description += " The image is also returned inline."
            if self.client is None:
                description += f" [Engine not attached: {self.detached_reason}.]"
            tool = {"name": tool_name(d["name"]), "description": description, "inputSchema": d.get("params") or {"type": "object"}}
            result = d.get("result")
            if self.structured():
                tool["title"] = d["name"]
                if isinstance(result, dict) and result.get("type") == "object":
                    tool["outputSchema"] = result
            if self.protocol >= ANNOTATIONS_SINCE:
                tool["annotations"] = {"readOnlyHint": d["name"].endswith(READ_ONLY_SUFFIXES), "openWorldHint": False}
            tools.append(tool)
        launch_description = LAUNCH_DESCRIPTION
        if self.client is None:
            launch_description += " " + self.not_running_message()
        tools.append({"name": "engine_launch", "description": launch_description, "inputSchema": LAUNCH_SCHEMA})
        return tools

    def call_tool(self, name: str, arguments: dict) -> dict:
        with self.lock:
            if name == "engine_launch":
                result = self.start_engine(arguments.get("project"), arguments.get("scene"), arguments.get("profile", "Minimal"))
                return {"content": [{"type": "text", "text": json.dumps(result, ensure_ascii=False, indent=1)}], "isError": False}
            descriptor = self.descriptor(name)
            if descriptor is None and self.client is None and self.catalog_source != "engine":
                # The tool may exist on the engine; attach (or launch) first, then look again.
                try:
                    self.ensure_client()
                except EngineUnavailable as error:
                    return error_result(str(error))
                descriptor = self.descriptor(name)
            if descriptor is None:
                raise KeyError(name)
            method = descriptor["name"]
            try:
                result = self.call_engine(method, arguments)
            except EngineUnavailable as error:
                return error_result(str(error))
            except AutomationError as error:
                return error_result(f"engine error {error.code}: {error.rpc_message}")
            content: list[dict] = [{"type": "text", "text": json.dumps(result, ensure_ascii=False, indent=1)}]
            if method == "capture.view" and isinstance(result, dict):
                png = Path(result.get("path", ""))
                if png.is_file() and png.stat().st_size <= 8 * 1024 * 1024:
                    content.append({"type": "image", "mimeType": "image/png", "data": base64.b64encode(png.read_bytes()).decode("ascii")})
            if method == "engine.quit":
                self.detach("the engine was closed with engine_quit")
            reply: dict = {"content": content, "isError": False}
            if self.structured() and isinstance(result, dict):
                reply["structuredContent"] = result
            return reply

    # ---- MCP: resources ----

    RESOURCES = [
        ("gameengine://methods", "methods", "Automation methods (rpc.discover descriptors with JSON Schemas)", "rpc.discover", {}),
        ("gameengine://engine/info", "engine-info", "Engine version, project, modules, play state", "engine.info", {}),
        ("gameengine://scenes", "scenes", "Active scenes and the play state", "scene.list", {}),
        ("gameengine://log/tail", "log-tail", "The newest 200 engine log entries (info and above)", "log.tail", {"limit": 200}),
        ("gameengine://perf", "perf", "FPS, CPU frame breakdown and memory", "perf.snapshot", {}),
    ]
    TEMPLATES = [
        ("gameengine://entity/{id}", "entity", "All components of one entity (entity.get); id from entity_query"),
        ("gameengine://methods/{name}", "method", "One automation method descriptor, e.g. gameengine://methods/scene.load"),
    ]

    def resource_list(self) -> list[dict]:
        return [{"uri": uri, "name": name, "description": description, "mimeType": "application/json"}
                for uri, name, description, _method, _params in self.RESOURCES]

    def template_list(self) -> list[dict]:
        return [{"uriTemplate": uri, "name": name, "description": description, "mimeType": "application/json"}
                for uri, name, description in self.TEMPLATES]

    def read_resource(self, uri: str) -> Any:
        with self.lock:
            if uri == "gameengine://methods" and self.client is None:
                return {"source": self.catalog_source, "attached": False, "note": self.not_running_message(),
                        "methods": [d["name"] for d in self.descriptors], "descriptors": self.descriptors}
            for known, _name, _description, method, params in self.RESOURCES:
                if uri == known:
                    return self.call_engine(method, params)
            match = re.fullmatch(r"gameengine://entity/(\d+)", uri)
            if match:
                return self.call_engine("entity.get", {"id": int(match.group(1))})
            match = re.fullmatch(r"gameengine://methods/(.+)", uri)
            if match:
                descriptor = self.descriptor(match.group(1))
                if descriptor is None:
                    raise KeyError(uri)
                return descriptor
            raise KeyError(uri)

    # ---- MCP: prompts ----

    PROMPTS = {
        "playtest_scene": {
            "description": "Load a scene, play it for a while, and report log errors, a capture and what moved.",
            "arguments": [{"name": "scene", "description": "Scene file path", "required": True},
                          {"name": "seconds", "description": "How long to play (default 5)", "required": False}],
            "text": ("Playtest the GameEngine scene {scene}:\n"
                     "1. play_state; if not stopped, play_stop and poll play_state until stopped.\n"
                     "2. scene_load with path={scene}; then entity_query (limit 50) to note key entities and positions.\n"
                     "3. log_tail with since=0, limit=1 and keep its `last` as the cursor.\n"
                     "4. play_start, poll play_state until playing, wait about {seconds} seconds.\n"
                     "5. capture_view (player, an absolute .png path in a temp folder), entity_query again, "
                     "log_tail since the cursor with minLevel=3, and perf_snapshot.\n"
                     "6. play_stop and poll until stopped.\n"
                     "Report: warnings / errors from the log, what moved, FPS and memory, and anything that looks wrong in the capture."),
        },
        "inspect_entity": {
            "description": "Find an entity by name and explain its components and transform.",
            "arguments": [{"name": "name", "description": "Entity name (substring allowed)", "required": True}],
            "text": ("Inspect the GameEngine entity named like '{name}': entity_query with name='{name}' and contains=true, "
                     "then entity_get for each match (at most 5). Summarize each entity's components and notable values, "
                     "its transform and parent, and point out suspicious settings. Do not change anything."),
        },
    }

    def prompt_list(self) -> list[dict]:
        return [{"name": name, "description": p["description"], "arguments": p["arguments"]} for name, p in self.PROMPTS.items()]

    def get_prompt(self, name: str, arguments: dict) -> dict:
        prompt = self.PROMPTS[name]
        values = {"seconds": "5"}
        values.update({k: str(v) for k, v in arguments.items()})
        for argument in prompt["arguments"]:
            if argument["required"] and argument["name"] not in arguments:
                raise ValueError(f"missing prompt argument '{argument['name']}'")
        return {"description": prompt["description"],
                "messages": [{"role": "user", "content": {"type": "text", "text": prompt["text"].format(**values)}}]}

    def instructions(self) -> str:
        state = (f"Attached to the engine on 127.0.0.1:{self.port}." if self.client is not None else self.not_running_message())
        return ("Drives a GameEngine editor through its localhost automation server. Tools mirror the engine's automation "
                "methods (rpc.discover); parameters are validated by the engine against the published schemas. "
                "scene_load needs the stopped play state; after play_start / play_stop poll play_state. " + state)


def error_result(text: str) -> dict:
    return {"content": [{"type": "text", "text": text}], "isError": True}


def negotiate(requested: Optional[str]) -> str:
    return requested if requested in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0]


def serve(bridge: Bridge, read_line: Callable[[], str], write: Callable[[dict], None]) -> None:
    while True:
        line = read_line()
        if not line:
            return
        line = line.strip().lstrip(BOM)
        if not line:
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError as error:
            write({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": f"parse error: {error}"}})
            continue
        if not isinstance(message, dict):
            write({"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": "batches are not supported"}})
            continue
        method = message.get("method")
        request_id = message.get("id")
        params = message.get("params") or {}
        if request_id is None:
            continue  # notifications (notifications/initialized, cancelled, ...)

        def reply(result: Any) -> None:
            write({"jsonrpc": "2.0", "id": request_id, "result": result})

        def fail(code: int, text: str) -> None:
            write({"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": text}})

        try:
            if method == "initialize":
                bridge.protocol = negotiate(params.get("protocolVersion"))
                reply({
                    "protocolVersion": bridge.protocol,
                    "capabilities": {"tools": {"listChanged": True}, "resources": {"listChanged": True}, "prompts": {"listChanged": False}},
                    "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
                    "instructions": bridge.instructions(),
                })
            elif method == "ping":
                reply({})
            elif method == "tools/list":
                with bridge.lock:
                    if bridge.client is None and bridge.port:
                        bridge.try_attach(bridge.port)
                    reply({"tools": bridge.tool_list()})
            elif method == "tools/call":
                name = params.get("name", "")
                try:
                    reply(bridge.call_tool(name, params.get("arguments") or {}))
                except KeyError:
                    fail(-32602, f"unknown tool: {name}")
                except Exception as error:  # noqa: BLE001 - reported to the MCP client
                    reply(error_result(f"{type(error).__name__}: {error}"))
            elif method == "resources/list":
                reply({"resources": bridge.resource_list()})
            elif method == "resources/templates/list":
                reply({"resourceTemplates": bridge.template_list()})
            elif method == "resources/read":
                uri = params.get("uri", "")
                try:
                    data = bridge.read_resource(uri)
                except KeyError:
                    fail(-32002, f"resource not found: {uri}")
                    continue
                except EngineUnavailable as error:
                    fail(-32000, str(error))
                    continue
                except AutomationError as error:
                    fail(-32000, f"engine error {error.code}: {error.rpc_message}")
                    continue
                reply({"contents": [{"uri": uri, "mimeType": "application/json", "text": json.dumps(data, ensure_ascii=False, indent=1)}]})
            elif method == "prompts/list":
                reply({"prompts": bridge.prompt_list()})
            elif method == "prompts/get":
                name = params.get("name", "")
                if name not in bridge.PROMPTS:
                    fail(-32602, f"unknown prompt: {name}")
                    continue
                try:
                    reply(bridge.get_prompt(name, params.get("arguments") or {}))
                except ValueError as error:
                    fail(-32602, str(error))
            else:
                fail(-32601, f"method not found: {method}")
        except Exception as error:  # noqa: BLE001
            fail(-32603, f"internal error: {type(error).__name__}: {error}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", type=int, help=f"attach to an engine on 127.0.0.1:<port> (default {DEFAULT_PORT} without --launch); "
                                                 "the bridge keeps watching the port while no engine is attached")
    parser.add_argument("--launch", action="store_true", help="start a hidden Debug engine on first use")
    parser.add_argument("--project", help="project root for --launch")
    parser.add_argument("--scene", help="start scene for --launch")
    parser.add_argument("--profile", default="Minimal", choices=["Minimal", "Default", "Full"])
    parser.add_argument("--cache", help="file for the last discovered tool list (default: %%TEMP%%/GameEngineMCP/catalog-<repo>.json)")
    parser.add_argument("--no-cache", action="store_true", help="do not read or write the tool list cache")
    args = parser.parse_args()

    stdin = sys.stdin.buffer
    stdout = sys.stdout.buffer
    write_lock = threading.Lock()
    initialized = threading.Event()

    def read_line() -> str:
        line = stdin.readline().decode("utf-8", errors="replace")
        if '"notifications/initialized"' in line:
            initialized.set()
        return line

    def write(message: dict) -> None:
        data = (json.dumps(message, ensure_ascii=False) + "\n").encode("utf-8")
        with write_lock:
            stdout.write(data)
            stdout.flush()

    def notify(method: str) -> None:
        if initialized.is_set():
            write({"jsonrpc": "2.0", "method": method})

    bridge = Bridge(args, notify)
    stop = threading.Event()
    threading.Thread(target=bridge.watch, args=(stop,), daemon=True).start()
    try:
        serve(bridge, read_line, write)
    except Exception:  # noqa: BLE001
        traceback.print_exc(file=sys.stderr)
        return 1
    finally:
        stop.set()
        if bridge.client is not None and bridge.launch is not None:
            # A bridge-launched engine is closed with the bridge.
            try:
                bridge.client.call("engine.quit")
            except Exception:  # noqa: BLE001
                pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
