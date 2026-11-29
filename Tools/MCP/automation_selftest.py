"""End-to-end test of engine.automation and the MCP bridge.

1. Generates the MaterialGallery and CharacterPhysics template scenes into a work folder.
2. Starts a hidden Debug engine with --automation-port through Tools/Verify/Invoke-EngineCheck.ps1
   (legacy repo-root mode, so the scenes' Asset/... references resolve from the repository).
3. Runs the MCP bridge (gameengine_mcp.py --port) as a child process and drives it over stdio MCP:
   load MaterialGallery -> capture, load CharacterPhysics -> play -> query the character ->
   get its components -> capture -> log tail -> perf -> stop -> quit.
4. Waits for the engine check to finish and requires its exit code 0.

    python -I Tools/MCP/automation_selftest.py [--work <dir>] [--keep]

Exit code 0 on success. Python standard library only.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from engine_client import REPO_ROOT, AutomationClient, launch_engine  # noqa: E402


class McpProcess:
    def __init__(self, port: int):
        self.process = subprocess.Popen(
            [sys.executable, "-I", str(HERE / "gameengine_mcp.py"), "--port", str(port)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=sys.stderr,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        self.next_id = 1

    def request(self, method: str, params: dict | None = None) -> Any:
        request_id = self.next_id
        self.next_id += 1
        assert self.process.stdin and self.process.stdout
        self.process.stdin.write((json.dumps({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}}) + "\n").encode())
        self.process.stdin.flush()
        line = self.process.stdout.readline()
        if not line:
            raise RuntimeError("MCP bridge exited")
        response = json.loads(line)
        if "error" in response:
            raise RuntimeError(f"{method}: {response['error']}")
        return response["result"]

    def notify(self, method: str) -> None:
        assert self.process.stdin
        self.process.stdin.write((json.dumps({"jsonrpc": "2.0", "method": method}) + "\n").encode())
        self.process.stdin.flush()

    def tool(self, tool_name: str, /, **arguments: Any) -> Any:
        result = self.request("tools/call", {"name": tool_name, "arguments": arguments})
        text = next((c["text"] for c in result["content"] if c["type"] == "text"), "")
        if result.get("isError"):
            raise RuntimeError(f"{tool_name}: {text}")
        self.last_content = result["content"]
        return json.loads(text)

    def close(self) -> None:
        if self.process.stdin:
            self.process.stdin.close()
        try:
            self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()


def log(message: str) -> None:
    print(f"[selftest] {message}", flush=True)


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)
    log("ok: " + message)


def generate(template: str, out: Path) -> None:
    generators = list((REPO_ROOT / "Templates" / template).glob("generate*.py"))
    check(len(generators) == 1, f"{template} has one scene generator")
    subprocess.run([sys.executable, "-I", str(generators[0]), "--out", str(out)], check=True, stdout=subprocess.DEVNULL)
    check(out.is_file(), f"generated {out.name}")


def wait_state(mcp: McpProcess, state: str, timeout: float = 30.0) -> None:
    deadline = time.monotonic() + timeout
    while True:
        current = mcp.tool("play_state")
        if current["state"] == state and not current["transitioning"]:
            check(True, f"play_state reached {state} at frame {current['frame']}")
            return
        if time.monotonic() > deadline:
            raise AssertionError(f"play_state did not reach {state}: {current}")
        time.sleep(0.1)


def capture_until_ok(mcp: McpProcess, path: Path, view: str = "player", attempts: int = 20) -> dict:
    # In Edit mode the player view refreshes about once per second; right after a load it may have no output yet.
    last_error = ""
    for _ in range(attempts):
        try:
            return mcp.tool("capture_view", view=view, path=str(path))
        except RuntimeError as error:
            last_error = str(error)
            time.sleep(0.5)
    raise AssertionError(f"capture never succeeded: {last_error}")


def run(work: Path) -> None:
    gallery = work / "MaterialGallery.scene"
    character = work / "CharacterPhysics.scene"
    generate("MaterialGallery", gallery)
    generate("CharacterPhysics", character)

    log("starting hidden Debug engine through Invoke-EngineCheck.ps1 ...")
    started = time.monotonic()
    engine = launch_engine(label="ISSUE-016: automation selftest", seconds=600)
    log(f"automation server up on 127.0.0.1:{engine.port} after {time.monotonic() - started:.1f} s")

    mcp = McpProcess(engine.port)
    quit_sent = False
    try:
        init = mcp.request("initialize", {"protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "selftest", "version": "1"}})
        mcp.notify("notifications/initialized")
        check(init["serverInfo"]["name"] == "gameengine", "MCP initialize")
        tools = [t["name"] for t in mcp.request("tools/list")["tools"]]
        log("tools: " + ", ".join(tools))
        check({"scene_load", "play_start", "entity_query", "capture_view", "log_tail"} <= set(tools), "tools/list has the core tools")

        info = mcp.tool("engine_info")
        check("engine.automation" in info["modules"] and info["hidden"], f"engine_info: hidden, modules={info['modules']}")

        # --- MaterialGallery: load + capture ---
        loaded = mcp.tool("scene_load", path=str(gallery))
        check(loaded["entityCount"] >= 50, f"loaded MaterialGallery ({loaded['entityCount']} entities)")
        listed = mcp.tool("scene_list")
        check(len(listed["scenes"]) == 1 and listed["scenes"][0]["name"] == loaded["name"], "scene_list shows only the loaded scene")
        time.sleep(1.0)  # let the player view render the new scene
        shot = capture_until_ok(mcp, work / "material_gallery.png")
        check(Path(shot["path"]).stat().st_size > 10_000, f"MaterialGallery capture {shot['summary']}")
        check(any(c["type"] == "image" for c in mcp.last_content), "capture returned an inline image")

        # --- CharacterPhysics: load + play ---
        loaded = mcp.tool("scene_load", path=str(character))
        check(loaded["entityCount"] >= 15, f"loaded CharacterPhysics ({loaded['entityCount']} entities)")
        players = mcp.tool("entity_query", name="Player")["entities"]
        check(len(players) == 1, "exactly one entity named Player")
        start_position = players[0]["transform"]["worldPosition"]

        log_cursor = mcp.tool("log_tail", since=0, limit=1)["last"]
        mcp.tool("play_start")
        wait_state(mcp, "playing")
        time.sleep(4.0)

        players = mcp.tool("entity_query", name="Player")["entities"]
        check(len(players) == 1, "Player still present while playing")
        moved = players[0]["transform"]["worldPosition"]
        distance = sum((a - b) ** 2 for a, b in zip(moved, start_position)) ** 0.5
        check(distance > 0.5, f"Player moved {distance:.2f} m while playing ({start_position} -> {moved})")

        details = mcp.tool("entity_get", id=players[0]["id"], scene=players[0]["scene"])
        component_names = sorted(details["components"].keys())
        log("Player components: " + ", ".join(component_names))
        check("TransformComponent" in details["components"], "entity_get returns the TransformComponent")

        check("PlatformerCharacterController" in details["components"], "entity_get includes the character controller")
        controlled = mcp.tool("entity_query", component="PlatformerCharacterController")["entities"]
        check([c["id"] for c in controlled] == [players[0]["id"]], "component query finds exactly the Player")

        shot = capture_until_ok(mcp, work / "character_physics_playing.png")
        check(Path(shot["path"]).stat().st_size > 10_000, f"CharacterPhysics capture while playing {shot['summary']}")
        check(Path(shot["path"]).read_bytes() != (work / "material_gallery.png").read_bytes(),
              "the two captures differ (the player view is not stale)")

        tail = mcp.tool("log_tail", since=log_cursor, limit=500)
        messages = [e["message"] for e in tail["entries"]]
        check(any("シーンを開始します" in m for m in messages), f"log_tail returned the play-start line ({len(messages)} new entries)")
        autopilot = [m for m in messages if "autopilot" in m]
        log(f"autopilot log lines: {len(autopilot)}" + (f", last: {autopilot[-1]}" if autopilot else ""))

        perf = mcp.tool("perf_snapshot")
        check(perf.get("fps", 0) > 0 and perf["memoryMB"]["privateBytes"] > 0, f"perf_snapshot fps={perf.get('fps'):.1f} private={perf['memoryMB']['privateBytes']:.0f} MB")

        # --- errors are reported, not fatal ---
        try:
            mcp.tool("scene_load", path=str(gallery))
            raise AssertionError("scene_load while playing should fail")
        except RuntimeError as error:
            check("stopped" in str(error), "scene_load while playing is refused")

        mcp.tool("play_stop")
        wait_state(mcp, "stopped")
        restored = mcp.tool("entity_query", name="Player")["entities"][0]["transform"]["worldPosition"]
        back = sum((a - b) ** 2 for a, b in zip(restored, start_position)) ** 0.5
        check(back < 0.05, f"play_stop restored the Player position (off by {back:.4f})")

        mcp.tool("engine_quit")
        quit_sent = True
    finally:
        mcp.close()
        if not quit_sent:
            # Never leave a hidden engine holding the check queue after a failure.
            try:
                with AutomationClient(engine.port, timeout=10) as client:
                    client.call("engine.quit")
            except Exception:  # noqa: BLE001
                pass

    exit_code = engine.wait(timeout=180)
    time.sleep(0.5)
    log(engine.result_line or "(no [verify] result line)")
    check(exit_code == 0, f"Invoke-EngineCheck exit code {exit_code}")
    result = json.loads(engine.result_line.split(":", 1)[1]) if engine.result_line else {}
    log(f"peak private {result.get('peakPrivateMB')} MB, run {result.get('runSeconds')} s, log {result.get('logPath')}")


def main() -> int:
    # The Windows console code page (cp932 here) cannot print every engine log character.
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--work", help="work folder (default: a new folder under %%TEMP%%)")
    parser.add_argument("--keep", action="store_true", help="keep the work folder")
    args = parser.parse_args()
    work = Path(args.work) if args.work else Path(tempfile.mkdtemp(prefix="GameEngineAutomationTest-"))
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
