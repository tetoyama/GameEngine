"""End-to-end test of asset hot reload (ISSUE-054).

1. Copies Templates/BlankProject into a work folder and adds three test objects:
     left   a cube with a project texture  (Asset/Texture/HotReloadTexture.png, red)
     middle an OBJ cube whose .mtl sets Kd  (Asset/Model/HotReloadCube.obj + .mtl, red)
     right  a cube using a test material shader (Source/Shader/Material/HotReloadProbe.hlsli, red)
   The project's EngineConfig adds the probe shader as ShaderMaterial 5 and sends the generated
   material shaders to Source/Shader/AutoGenHotReloadTest, so the committed AutoGen folder is not touched.
2. Starts a hidden Debug editor on that project through Tools/Verify/Invoke-EngineCheck.ps1
   (--automation-port, --hot-reload on).
3. While it runs, rewrites the files and checks after each step that
   assets.hotReload.status reports the reload and the player view capture changed colour:
     texture  red -> green  (saved as temp file + rename, like Photoshop)
     .mtl     Kd red -> blue
     shader   red -> blue, then a compile error: the error is in the log and the picture stays blue
4. Removes the probe shader and the generated shader folder, quits the engine.

    python -I Tools/MCP/hot_reload_selftest.py [--work <dir>] [--keep]

Exit code 0 on success. Python standard library only.
"""

from __future__ import annotations

import argparse
import os
import shutil
import struct
import sys
import tempfile
import time
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from engine_client import REPO_ROOT, AutomationClient, launch_engine  # noqa: E402

PROBE_NAME = "HotReloadProbe.hlsli"
PROBE_PATH = REPO_ROOT / "Source" / "Shader" / "Material" / PROBE_NAME
GENERATED_SHADER_DIR = REPO_ROOT / "Source" / "Shader" / "AutoGenHotReloadTest"

RED = (230, 20, 20)
GREEN = (20, 220, 20)


def log(message: str) -> None:
    print(f"[hot-reload] {message}", flush=True)


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)
    log("ok: " + message)


# ---------------------------------------------------------------- PNG

def write_png(path: Path, color: tuple[int, int, int], size: int = 16) -> None:
    row = b"\x00" + bytes(color) * size
    raw = row * size

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
    path.write_bytes(data)


def read_png(path: Path) -> tuple[int, int, int, bytes]:
    """Returns (width, height, channels, pixels) for 8-bit RGB / RGBA non-interlaced PNGs."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path} is not a PNG")
    offset = 8
    idat = b""
    width = height = channels = 0
    while offset < len(data):
        length, kind = struct.unpack(">I4s", data[offset:offset + 8])
        body = data[offset + 8:offset + 8 + length]
        offset += 12 + length
        if kind == b"IHDR":
            width, height, depth, color_type, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or interlace != 0 or color_type not in (2, 6):
                raise ValueError(f"unsupported PNG format depth={depth} color={color_type} interlace={interlace}")
            channels = 3 if color_type == 2 else 4
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    raw = zlib.decompress(idat)
    stride = width * channels
    out = bytearray(height * stride)
    previous = bytearray(stride)
    position = 0
    for y in range(height):
        filter_type = raw[position]
        position += 1
        line = bytearray(raw[position:position + stride])
        position += stride
        for x in range(stride):
            left = line[x - channels] if x >= channels else 0
            up = previous[x]
            up_left = previous[x - channels] if x >= channels else 0
            if filter_type == 1:
                line[x] = (line[x] + left) & 0xFF
            elif filter_type == 2:
                line[x] = (line[x] + up) & 0xFF
            elif filter_type == 3:
                line[x] = (line[x] + ((left + up) >> 1)) & 0xFF
            elif filter_type == 4:
                p = left + up - up_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - up_left)
                predictor = left if pa <= pb and pa <= pc else (up if pb <= pc else up_left)
                line[x] = (line[x] + predictor) & 0xFF
        out[y * stride:(y + 1) * stride] = line
        previous = line
    return width, height, channels, bytes(out)


def band_means(path: Path) -> list[tuple[float, float, float]]:
    """Mean RGB of the left / middle / right thirds of the vertical middle band of the image."""
    width, height, channels, pixels = read_png(path)
    y0, y1 = int(height * 0.35), int(height * 0.65)
    means = []
    for band in range(3):
        x0, x1 = width * band // 3, width * (band + 1) // 3
        total = [0, 0, 0]
        count = 0
        for y in range(y0, y1, 2):
            row = y * width * channels
            for x in range(x0, x1, 2):
                index = row + x * channels
                total[0] += pixels[index]
                total[1] += pixels[index + 1]
                total[2] += pixels[index + 2]
                count += 1
        means.append(tuple(t / count for t in total))
    return means


def fmt(rgb: tuple[float, float, float]) -> str:
    return "(" + ", ".join(f"{c:.1f}" for c in rgb) + ")"


# ---------------------------------------------------------------- project

def write_probe(color: str, broken: bool = False) -> None:
    body = "    return float4(input.baseColor.rgb * " + color + ", 1.0)\n" if broken else \
        "    return float4(input.baseColor.rgb * " + color + ", 1.0);\n"
    text = ("#ifndef MATERIAL_FUNC_HLSLI\n#include \"MaterialFunc.hlsli\"\n#endif\n\n"
            "// ISSUE-054 hot reload test shader (Tools/MCP/hot_reload_selftest.py). Not part of the engine.\n"
            "float4 ShadeMaterial_HotReloadProbe(MaterialInput input)\n{\n" + body + "}\n")
    PROBE_PATH.write_text(text, encoding="utf-8", newline="\n")


def v3(x, y, z) -> str:
    return f"{{x: {x}, y: {y}, z: {z}}}"


def entity(entity_id: int, name: str, position, scale, components: list[str]) -> str:
    lines = [f"  - Entity: {entity_id}", "    Components:",
             "      - Component: NameComponent", f"        Name: {name}",
             "      - Component: TransformComponent",
             f"        Position: {v3(*position)}", "        Rotation: [0, 0, 0, 1]",
             f"        Scale: {v3(*scale)}", "        Parent: 0"]
    return "\n".join(lines + components) + "\n"


def material(shader: int, textured: bool) -> str:
    return ("      - Component: MaterialComponent\n"
            f"        ShaderID: {shader}\n        Material:\n"
            "          BaseColor: {x: 1, y: 1, z: 1, w: 1}\n          Metallic: 0\n"
            "          Roughness: 1\n          AO: 0\n"
            "          EmissiveColor: {x: 0, y: 0, z: 0}\n          EmissiveIntensity: 0\n"
            f"          UseDiffuseTexture: {'true' if textured else 'false'}\n"
            "          UseNormalTexture: false\n          UseEnvironmentMap: false")


def texture(path: str) -> str:
    return ("      - Component: TextureComponent\n"
            f"        FilePath: {path}\n        UV_Slice_X: 1\n        UV_Slice_Y: 1\n        AnimationNum: 0")


def model(path: str) -> str:
    return ("      - Component: ModelRendererComponent\n"
            f"        FilePath: {path}\n        isBlender: false\n        AnimationTime: 0")


def build_project(work: Path) -> Path:
    project = work / "HotReloadProject"
    shutil.copytree(REPO_ROOT / "Templates" / "BlankProject", project)
    asset = project / "Asset"
    (asset / "Texture").mkdir(parents=True, exist_ok=True)
    (asset / "Model").mkdir(parents=True, exist_ok=True)

    write_png(asset / "Texture" / "HotReloadTexture.png", RED)
    obj = (REPO_ROOT / "Asset" / "Model" / "cube.obj").read_text(encoding="utf-8")
    check("mtllib cube.mtl" in obj and "usemtl Material" in obj, "engine cube.obj references cube.mtl / Material")
    (asset / "Model" / "HotReloadCube.obj").write_text(obj.replace("mtllib cube.mtl", "mtllib HotReloadCube.mtl"),
                                                       encoding="utf-8", newline="\n")
    (asset / "Model" / "HotReloadCube.mtl").write_text("newmtl Material\nKd 1 0 0\n", encoding="utf-8", newline="\n")

    config_path = asset / "EngineConfig.yaml"
    config = config_path.read_text(encoding="utf-8").replace("\r\n", "\n")
    check("ShaderPath: Source/Shader/AutoGen\n" in config and "RimToonShader.hlsli: ShadeMaterial_RimToon\n" in config,
          "BlankProject EngineConfig has the default material shaders")
    config = config.replace("ShaderPath: Source/Shader/AutoGen\n", "ShaderPath: Source/Shader/AutoGenHotReloadTest\n")
    config = config.replace("RimToonShader.hlsli: ShadeMaterial_RimToon\n",
                            "RimToonShader.hlsli: ShadeMaterial_RimToon\n"
                            f"      {PROBE_NAME}: ShadeMaterial_HotReloadProbe\n")
    config_path.write_text(config, encoding="utf-8", newline="\n")

    camera = ("      - Component: CameraComponent\n        isLock: true\n"
              f"        Target: {v3(0, 0, 0)}\n        NearClip: 0.1\n        FarClip: 100\n        FOV: 1")
    blocks = [
        entity(1, "Camera", (0, 0, -5), (1, 1, 1), [camera]),
        entity(2, "TextureCube", (-2, 0, 0), (1.6, 1.6, 1.6),
               [material(0, True), texture("Asset\\Texture\\HotReloadTexture.png"), model("Asset\\Model\\cube.obj")]),
        entity(3, "MtlCube", (0, 0, 0), (1.6, 1.6, 1.6),
               [material(0, False), texture("Asset\\Texture\\white.tga"), model("Asset\\Model\\HotReloadCube.obj")]),
        entity(4, "ShaderCube", (2, 0, 0), (1.6, 1.6, 1.6),
               [material(5, False), texture("Asset\\Texture\\white.tga"), model("Asset\\Model\\cube.obj")]),
    ]
    scene_path = asset / "Scene" / "HotReload.scene"
    scene_path.parent.mkdir(parents=True, exist_ok=True)
    header = ("SceneSettings:\n  Storage:\n    ExpectedEntities: 64\n    ExpectedTransforms: 64\n"
              "    ExpectedRenderables: 64\n    ExpectedCullingComponents: 64\n    ExpectedStaticEntities: 64\n"
              "    PreallocatedTransformPages: 0\n    PreallocatedTagPages: 0\n    RenderPacketReserve: 64\n"
              "    VisibleEntityReserve: 64\n    StaticBatchReserve: 16\n    AllowRuntimeGrowth: true\n"
              "    LogCapacityGrowth: false\nEntities:\n")
    scene_path.write_text(header + "".join(blocks), encoding="utf-8", newline="\n")
    return project


# ---------------------------------------------------------------- engine steps

def wait_record(client: AutomationClient, since: int, predicate, what: str, timeout: float = 30.0) -> dict:
    deadline = time.monotonic() + timeout
    while True:
        status = client.call("assets.hotReload.status", {"since": since})
        for record in status["records"]:
            if predicate(record):
                log(f"record: {record['kind']} {record['path']} ok={record['ok']} {record['message'].splitlines()[0] if record['message'] else ''}")
                return record
        if time.monotonic() > deadline:
            raise AssertionError(f"no hot reload record for {what}: {status['records']}")
        time.sleep(0.2)


def capture(client: AutomationClient, path: Path, settle: float = 1.5) -> list[tuple[float, float, float]]:
    time.sleep(settle)  # let the player view (and TAA history) show the new frames
    last_error = ""
    for _ in range(20):
        try:
            client.call("capture.view", {"view": "player", "path": str(path)})
            means = band_means(path)
            log(f"{path.name}: left {fmt(means[0])} middle {fmt(means[1])} right {fmt(means[2])}")
            return means
        except Exception as error:  # noqa: BLE001
            last_error = str(error)
            time.sleep(0.5)
    raise AssertionError(f"capture failed: {last_error}")


def run(work: Path) -> None:
    project = build_project(work)
    # The generated shaders include ShadowDepthBias.hlsli from their own folder (as Source/Shader/AutoGen does).
    GENERATED_SHADER_DIR.mkdir(parents=True, exist_ok=True)
    shutil.copy2(REPO_ROOT / "Source" / "Shader" / "AutoGen" / "ShadowDepthBias.hlsli", GENERATED_SHADER_DIR)
    write_probe("float3(1.0, 0.1, 0.1)")
    log(f"project: {project}")
    engine = launch_engine(project=str(project), scene="Asset/Scene/HotReload.scene", label="ISSUE-054: hot reload selftest",
                           seconds=900, extra_arguments=["--hot-reload", "on"])
    log(f"automation server up on 127.0.0.1:{engine.port}")
    quit_sent = False
    try:
        with AutomationClient(engine.port, timeout=120) as client:
            status = client.call("assets.hotReload.status")
            log("watching: " + "; ".join(status["roots"]))
            check(status["available"] and status["enabled"], "hot reload is available and enabled (--hot-reload on)")
            check(any(r.startswith("project.asset=") for r in status["roots"]) and
                  any(r.startswith("engine.shader=") for r in status["roots"]), "project assets and engine shaders are watched")

            before = capture(client, work / "0_before.png", settle=3.0)
            check(before[0][0] > before[0][1] + 30, "left cube starts red (texture)")
            check(before[1][0] > before[1][2] + 30, "middle cube starts red (.mtl Kd)")
            check(before[2][0] > before[2][2] + 30, "right cube starts red (probe shader)")

            # --- texture: temp file + rename (Photoshop / many image editors) ---
            seq = client.call("assets.hotReload.status")["lastSeq"]
            texture_path = project / "Asset" / "Texture" / "HotReloadTexture.png"
            temporary = texture_path.with_name(texture_path.name + ".tmp")
            write_png(temporary, GREEN)
            os.replace(temporary, texture_path)
            wait_record(client, seq, lambda r: r["kind"] == "texture" and r["path"].endswith("HotReloadTexture.png") and r["ok"],
                        "texture")
            after_texture = capture(client, work / "1_texture.png")
            check(after_texture[0][1] > after_texture[0][0] + 30 and after_texture[0][1] > before[0][1] + 40,
                  f"left cube turned green without restart {fmt(before[0])} -> {fmt(after_texture[0])}")

            # --- material (.mtl) ---
            seq = client.call("assets.hotReload.status")["lastSeq"]
            (project / "Asset" / "Model" / "HotReloadCube.mtl").write_text("newmtl Material\nKd 0 0 1\n", encoding="utf-8", newline="\n")
            wait_record(client, seq, lambda r: r["kind"] == "material" and r["path"].endswith("HotReloadCube.obj") and r["ok"],
                        ".mtl")
            after_material = capture(client, work / "2_material.png")
            check(after_material[1][2] > after_material[1][0] + 30 and after_material[1][2] > after_texture[1][2] + 40,
                  f"middle cube turned blue without restart {fmt(after_texture[1])} -> {fmt(after_material[1])}")

            # --- material shader ---
            seq = client.call("assets.hotReload.status")["lastSeq"]
            write_probe("float3(0.1, 0.1, 1.0)")
            wait_record(client, seq, lambda r: r["kind"] == "material-shader" and r["ok"], "shader recompile", timeout=90)
            after_shader = capture(client, work / "3_shader.png")
            check(after_shader[2][2] > after_shader[2][0] + 30 and after_shader[2][2] > after_material[2][2] + 40,
                  f"right cube turned blue without restart {fmt(after_material[2])} -> {fmt(after_shader[2])}")

            # --- shader compile error: reported, previous shader stays ---
            log_cursor = client.call("log.tail", {"since": 0, "limit": 1})["last"]
            seq = client.call("assets.hotReload.status")["lastSeq"]
            write_probe("float3(0.1, 1.0, 0.1)", broken=True)
            wait_record(client, seq, lambda r: r["kind"] == "material-shader" and not r["ok"], "shader compile error", timeout=90)
            tail = client.call("log.tail", {"since": log_cursor, "limit": 500, "minLevel": 4})
            errors = [e["message"] for e in tail["entries"] if "compile failed" in e["message"]]
            check(bool(errors), f"the compile error is in the editor log ({len(errors)} line(s))")
            check(any("HotReloadProbe" in m or "error X" in m for m in errors), "the error names the shader / compiler message")
            after_error = capture(client, work / "4_error.png")
            check(abs(after_error[2][2] - after_shader[2][2]) < 8 and abs(after_error[2][1] - after_shader[2][1]) < 8,
                  f"right cube keeps the previous shader after the error {fmt(after_shader[2])} -> {fmt(after_error[2])}")

            status = client.call("assets.hotReload.status")
            log(f"status: batches={status['batches']} reloads={status['reloads']} failures={status['failures']}")
            client.call("engine.quit")
            quit_sent = True
    finally:
        if not quit_sent:
            try:
                with AutomationClient(engine.port, timeout=10) as client:
                    client.call("engine.quit")
            except Exception:  # noqa: BLE001
                pass

    exit_code = engine.wait(timeout=180)
    log(engine.result_line or "(no [verify] result line)")
    check(exit_code == 0, f"Invoke-EngineCheck exit code {exit_code}")


def cleanup_engine_files() -> None:
    PROBE_PATH.unlink(missing_ok=True)
    shutil.rmtree(GENERATED_SHADER_DIR, ignore_errors=True)


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--work", help="work folder (default: a new folder under %%TEMP%%)")
    parser.add_argument("--keep", action="store_true", help="keep the work folder")
    args = parser.parse_args()
    work = Path(args.work) if args.work else Path(tempfile.mkdtemp(prefix="GameEngineHotReloadTest-"))
    work.mkdir(parents=True, exist_ok=True)
    log(f"work folder: {work}")
    try:
        run(work)
    except Exception as error:  # noqa: BLE001
        log(f"FAILED: {type(error).__name__}: {error}")
        return 1
    finally:
        cleanup_engine_files()
        if not args.keep and not args.work:
            shutil.rmtree(work, ignore_errors=True)
    log("PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
