"""Client for the engine's Automation server (engine.automation module).

Protocol: JSON-RPC 2.0 over TCP 127.0.0.1, one JSON message per line (UTF-8).
The engine only binds 127.0.0.1; this client refuses any other host.

Launching goes through Tools/Verify/Invoke-EngineCheck.ps1 so the engine runs the
same way as every other automated check: Debug only, hidden, no focus, low
priority, inside a memory-limited job, one engine at a time on the machine.

Python standard library only.
"""

from __future__ import annotations

import json
import os
import socket
import subprocess
import threading
import time
from pathlib import Path
from typing import Any, Optional

LOOPBACK = "127.0.0.1"
REPO_ROOT = Path(__file__).resolve().parents[2]
ENGINE_CHECK = REPO_ROOT / "Tools" / "Verify" / "Invoke-EngineCheck.ps1"


class AutomationError(Exception):
    """A JSON-RPC error returned by the engine."""

    def __init__(self, code: int, message: str):
        super().__init__(f"{message} (code {code})")
        self.code = code
        self.rpc_message = message


class AutomationClient:
    def __init__(self, port: int, host: str = LOOPBACK, timeout: float = 60.0, connect_timeout: Optional[float] = None):
        if host not in (LOOPBACK, "localhost"):
            raise ValueError("the automation server is localhost-only; refusing host " + host)
        self.port = port
        self._sock = socket.create_connection((LOOPBACK, port), timeout=connect_timeout if connect_timeout is not None else timeout)
        self._sock.settimeout(timeout)
        self._buffer = b""
        self._next_id = 1
        self._lock = threading.Lock()

    def close(self) -> None:
        try:
            self._sock.close()
        except OSError:
            pass

    def __enter__(self) -> "AutomationClient":
        return self

    def __exit__(self, *_exc: Any) -> None:
        self.close()

    def _read_line(self) -> bytes:
        while b"\n" not in self._buffer:
            chunk = self._sock.recv(65536)
            if not chunk:
                raise ConnectionError("automation server closed the connection")
            self._buffer += chunk
        line, self._buffer = self._buffer.split(b"\n", 1)
        return line

    def call(self, method: str, params: Optional[dict] = None) -> Any:
        with self._lock:
            request_id = self._next_id
            self._next_id += 1
            message = {"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}}
            self._sock.sendall((json.dumps(message) + "\n").encode("utf-8"))
            while True:
                response = json.loads(self._read_line().decode("utf-8", errors="replace"))
                if response.get("id") != request_id:
                    continue  # stale response from a timed-out call
                if "error" in response:
                    error = response["error"]
                    raise AutomationError(int(error.get("code", -32000)), str(error.get("message", "")))
                return response.get("result")

    def wait_play_state(self, state: str, timeout: float = 30.0) -> dict:
        deadline = time.monotonic() + timeout
        while True:
            current = self.call("play.state")
            if current.get("state") == state and not current.get("transitioning"):
                return current
            if time.monotonic() > deadline:
                raise TimeoutError(f"play.state did not reach '{state}': {current}")
            time.sleep(0.1)


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind((LOOPBACK, 0))
        return probe.getsockname()[1]


def wait_for_port(port: int, timeout: float, process: Optional[subprocess.Popen] = None) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process is not None and process.poll() is not None:
            raise RuntimeError(f"engine check exited before the automation server started (exit {process.returncode})")
        try:
            with socket.create_connection((LOOPBACK, port), timeout=1.0):
                return
        except OSError:
            time.sleep(0.5)
    raise TimeoutError(f"automation server did not start on {LOOPBACK}:{port} within {timeout:.0f} s")


class EngineLaunch:
    """A hidden Debug engine started through Invoke-EngineCheck.ps1 with --automation-port."""

    def __init__(self, process: subprocess.Popen, port: int, output: list[str]):
        self.process = process
        self.port = port
        self.output = output

    @property
    def result_line(self) -> Optional[str]:
        for line in reversed(self.output):
            if line.startswith("[verify] result:"):
                return line
        return None

    def wait(self, timeout: float) -> int:
        return self.process.wait(timeout=timeout)


def _ps_quote(value: str) -> str:
    return "'" + value.replace("'", "''") + "'"


def launch_engine(
    port: Optional[int] = None,
    project: Optional[str] = None,
    scene: Optional[str] = None,
    seconds: float = 1800,
    profile: str = "Minimal",
    label: str = "mcp: automation",
    repo_root: Path = REPO_ROOT,
    extra_arguments: Optional[list[str]] = None,
    startup_timeout: float = 600,
    player_view_realtime: bool = True,
) -> EngineLaunch:
    """Start the engine hidden (Debug) through the verify script and wait for the automation port.

    The check blocks while another engine check holds the machine-wide queue, so
    startup_timeout covers the queue wait plus engine start-up.
    """
    port = port or free_port()
    script = repo_root / "Tools" / "Verify" / "Invoke-EngineCheck.ps1"
    engine_args = ["--automation-port", str(port)]
    if player_view_realtime:
        # Hidden editors only redraw the Play View when asked to; without this, player captures show a stale frame.
        engine_args += ["--player-view-realtime", "1280x720"]
    engine_args += list(extra_arguments or [])
    command = (
        f"& {_ps_quote(str(script))} -RepositoryRoot {_ps_quote(str(repo_root))} -Configuration Debug"
        f" -Label {_ps_quote(label)} -Profile {profile} -Seconds {seconds} -TimeoutSeconds {int(seconds) + 120}"
        f" -ExtraArguments @({', '.join(_ps_quote(a) for a in engine_args)})"
    )
    if project:
        command += f" -Project {_ps_quote(project)}"
    if scene:
        command += f" -Scene {_ps_quote(scene)}"
    command += "; exit $LASTEXITCODE"

    creation = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    process = subprocess.Popen(
        ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command],
        cwd=str(repo_root),
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        creationflags=creation,
    )
    output: list[str] = []

    def pump() -> None:
        assert process.stdout is not None
        for raw in process.stdout:
            try:
                text = raw.decode("utf-8")
            except UnicodeDecodeError:
                text = raw.decode("mbcs", errors="replace")  # Windows PowerShell writes the console code page
            output.append(text.rstrip("\r\n"))

    threading.Thread(target=pump, daemon=True).start()
    try:
        wait_for_port(port, startup_timeout, process)
    except BaseException:
        # Do not leave the check waiting in the queue (it would start an engine nobody talks to later).
        if process.poll() is None:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, creationflags=creation)
        raise
    return EngineLaunch(process, port, output)
