"""End-to-end test of the authoring methods (ISSUE-099), driven only through the MCP bridge.

1. Copies Templates/BlankProject into a work folder, starts the MCP bridge and a hidden Debug engine on that project
   (Tools/Verify/Invoke-EngineCheck.ps1) and waits for the bridge to attach.
2. Builds a tiny original scene ("Coin Garden") with MCP tools only:
   scene_new -> Camera / Sun / Floor / Player (model, colliders, Character script) -> a Coin saved as a Prefab ->
   three Coin instances under a "Coins" parent -> materials, an imported texture and a scene asset ->
   scene_save_as / scene_save.
3. Checks every step by reading back (entity_query / component_get / prefab_status / assets_search / files on disk)
   and exercises editor_undo / editor_redo on entity, component, prefab, asset and script commands.
4. script_create + undo (the files and Script.vcxproj are restored). script_build runs only with --build-script
   (it builds the engine's Script project with MSBuild); otherwise it is skipped with the reason.
5. scene_load of the saved scene and a second read-back, play_start / play_stop (mutations are refused while playing).
6. project_export when a GameEngineAssetPacker is available (skipped with the reason otherwise), then engine_quit.
   The engine check must exit 0.

    python -I Tools/MCP/mcp_authoring_selftest.py [--work <dir>] [--keep] [--build-script]

Exit code 0 on success. Python standard library only.
"""

from __future__ import annotations

import argparse
import json
import shutil
import struct
import sys
import tempfile
import time
import zlib
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from engine_client import REPO_ROOT, AutomationClient, free_port, launch_engine  # noqa: E402
from mcp_schema_selftest import PROTOCOL, McpProcess, Session, wait_state  # noqa: E402

NEW_METHODS = {
    "entity.create", "entity.delete", "entity.rename", "entity.reparent", "entity.duplicate",
    "component.types", "component.get", "component.add", "component.remove", "component.set", "script.attach",
    "prefab.create", "prefab.instantiate", "prefab.apply", "prefab.revert", "prefab.status",
    "scene.new", "scene.save", "scene.saveAs",
    "assets.search", "assets.import", "assets.create", "assets.move", "assets.rename",
    "script.list", "script.create", "script.build", "script.reload",
    "project.export", "job.status",
}
SCRIPT_DIR = REPO_ROOT / "Script"
SCRIPT_NAME = "CoinSpinner"


def log(message: str) -> None:
    print(f"[mcp-authoring] {message}", flush=True)


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)
    log("ok: " + message)


def skip(message: str) -> None:
    log("SKIP: " + message)


def write_png(path: Path, color: tuple[int, int, int], size: int = 8) -> None:
    row = b"\x00" + bytes(color) * size

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(row * size)) + chunk(b"IEND", b""))


def close(a: float, b: float, eps: float = 1e-3) -> bool:
    return abs(a - b) <= eps


class Author:
    """Helpers over the MCP session. Entity ids change after undo / redo, so entities are found by name."""

    def __init__(self, s: Session, project: Path):
        self.s = s
        self.project = project

    def call(self, tool: str, **arguments: Any) -> dict:
        return self.s.call(tool, **arguments)

    def error(self, tool: str, code: int, fragment: str = "", **arguments: Any) -> str:
        result = self.s.call_raw(tool, **arguments)
        text = next((c["text"] for c in result["content"] if c["type"] == "text"), "")
        if not result.get("isError") or f"engine error {code}" not in text or fragment not in text:
            raise AssertionError(f"{tool} {json.dumps(arguments)[:300]} should fail with {code} '{fragment}', got: {text[:500]}")
        self.s.called.add(next(name for name in self.s.descriptors if _tool(name) == tool))
        return text

    def find(self, name: str) -> list[dict]:
        return self.call("entity_query", name=name)["entities"]

    def one(self, name: str) -> dict:
        found = self.find(name)
        if len(found) != 1:
            raise AssertionError(f"expected one entity named {name}, found {len(found)}")
        return found[0]

    def fields(self, name: str, component: str) -> dict:
        return self.call("component_get", id=self.one(name)["id"], component=component)["components"][component]

    def undo(self, expect: str = "") -> dict:
        result = self.call("editor_undo")
        check(result["undone"] and expect in result["description"], f"editor_undo '{result['description']}'")
        return result

    def redo(self, expect: str = "") -> dict:
        result = self.call("editor_redo")
        check(result["redone"] and expect in result["description"], f"editor_redo '{result['description']}'")
        return result

    def file(self, logical: str) -> Path:
        return self.project / logical


def coin_layout(a: Author, when: str) -> list:
    """Logs the coins (name, world x) so a lost instance override shows the step that lost it."""
    layout = sorted((e["name"], round(e["transform"]["worldPosition"][0], 2))
                    for e in a.call("entity_query", name="Coin", contains=True)["entities"] if e["name"] != "Coins")
    log(f"coins {when}: {layout}")
    return layout


EXPECTED_COINS = [("Coin0", -2.0), ("Coin1", 0.0), ("Coin2", 2.0)]


def _tool(method: str) -> str:
    from gameengine_mcp import tool_name
    return tool_name(method)


# ---------------------------------------------------------------------------------------------------------------------

def build_scene(a: Author) -> None:
    created = a.call("scene_new", name="CoinGarden", template="empty")
    check(created["entityCount"] == 0 and created["path"] == "", "scene_new empty: an unsaved scene without entities")
    check(not a.call("editor_undo")["undone"], "scene_new cleared the undo history")

    types = {t["name"]: t["addable"] for t in a.call("component_types")["types"]}
    needed = ["NameComponent", "TransformComponent", "CameraComponent", "LightComponent", "ModelRendererComponent",
              "ColliderComponent", "ScriptComponent"]
    check(all(name in types for name in needed), f"component_types lists {len(types)} types including {needed}")

    camera = a.call("entity_create", name="Camera", position=[0, 6, -12], rotationEuler=[0.45, 0, 0],
                    components=[{"component": "CameraComponent"}])
    check("CameraComponent" in camera["components"] and close(camera["transform"]["position"][1], 6), "entity_create Camera")
    a.call("entity_create", name="Sun", rotationEuler=[0.9, 0.4, 0], components=[{"component": "LightComponent"}])

    floor = a.call("entity_create", name="Floor", position=[0, -0.1, 0], scale=[12, 0.2, 12], strict=True, components=[
        {"component": "ModelRendererComponent", "fields": {"FilePath": "Asset/Model/cube.obj"}},
        {"component": "ColliderComponent", "fields": {"isDynamic": False, "colliders": [{"type": 0, "size": [1, 1, 1]}]}},
    ])
    check(floor["ignored"] == [] and {"ModelRendererComponent", "ColliderComponent"} <= set(floor["components"]),
          "entity_create Floor with a model and a box collider (strict)")
    collider = a.fields("Floor", "ColliderComponent")
    check(collider["isDynamic"] is False and len(collider["colliders"]) == 1 and collider["colliders"][0]["type"] == 0,
          "component_get Floor collider reads back")
    check(a.fields("Floor", "ModelRendererComponent").get("FilePath") == "Asset/Model/cube.obj", "component_get Floor model path")

    player = a.call("entity_create", name="Player", position=[0, 1, 0], components=[
        {"component": "ModelRendererComponent", "fields": {"FilePath": "Asset/Model/cube.obj"}},
    ])
    added = a.call("component_add", id=player["id"], component="ColliderComponent",
                   fields={"isDynamic": True, "colliders": [{"type": 1, "radius": 0.5}]})
    check(added["fields"]["isDynamic"] is True and close(added["fields"]["colliders"][0]["radius"], 0.5),
          "component_add Player sphere collider")
    a.undo()
    check("ColliderComponent" not in a.call("component_get", id=a.one("Player")["id"])["components"], "undo removed the collider")
    a.redo()
    check("ColliderComponent" in a.call("component_get", id=a.one("Player")["id"])["components"], "redo added it again")

    # Script (Character from the engine's Script.dll)
    scripts = a.call("script_list")
    if not scripts["loaded"] or "Character" not in scripts["scripts"]:
        raise AssertionError(f"Script.dll with Character is required (script_list: {scripts})")
    attached = a.call("script_attach", id=a.one("Player")["id"], script="Character", fields={"speed": 7.5, "hp": 3}, strict=True)
    check(close(attached["fields"]["Character"]["speed"], 7.5) and attached["fields"]["Character"]["hp"] == 3,
          "script_attach Character speed 7.5 hp 3")
    a.error("script_attach", -32602, "", id=a.one("Player")["id"], script="Character", fields={"bogus": 1}, strict=True)
    a.error("script_attach", -32000, "", id=a.one("Player")["id"], script="NoSuchScript")
    a.undo()
    check("ScriptComponent" not in a.call("component_get", id=a.one("Player")["id"])["components"], "undo detached the script")
    a.redo()
    check(close(a.fields("Player", "ScriptComponent")["Character"]["speed"], 7.5), "redo attached it again")

    # rename
    renamed = a.call("entity_rename", id=a.one("Player")["id"], name="Hero")
    check(renamed["name"] == "Hero" and renamed["undo"], "entity_rename Player -> Hero")
    a.undo()
    check(len(a.find("Player")) == 1 and not a.find("Hero"), "undo restored the name")
    a.redo()
    check(len(a.find("Hero")) == 1 and not a.find("Player"), "redo renamed again")

    # component_set (partial merge)
    moved = a.call("component_set", id=a.one("Hero")["id"], component="TransformComponent", fields={"Position": {"y": 2.5}})
    check(close(moved["transform"]["position"][1], 2.5) and close(moved["transform"]["position"][0], 0)
          and moved["ignored"] == [], "component_set Position.y only (x unchanged)")
    a.undo()
    check(close(a.one("Hero")["transform"]["position"][1], 1), "undo restored Position.y")
    a.redo()
    check(close(a.one("Hero")["transform"]["position"][1], 2.5), "redo set it again")
    lenient = a.call("component_set", id=a.one("Hero")["id"], component="TransformComponent",
                     fields={"NotAField": 1})
    check(lenient["ignored"] == ["NotAField"], f"component_set reports ignored fields {lenient['ignored']}")
    a.error("component_set", -32602, "", id=a.one("Hero")["id"], component="TransformComponent", fields={"NotAField": 1}, strict=True)
    a.error("component_set", -32602, "Parent", id=a.one("Hero")["id"], component="TransformComponent", fields={"Parent": 0})
    a.error("component_set", -32602, "", id=a.one("Hero")["id"], component="NoSuchComponent", fields={"x": 1})
    a.error("component_remove", -32000, "", id=a.one("Hero")["id"], component="TransformComponent")
    a.error("entity_rename", -32000, "", id=123456789, name="x")


def build_coins(a: Author) -> None:
    coin = a.call("entity_create", name="Coin", position=[0, 0.6, 0], scale=[0.4, 0.4, 0.1], components=[
        {"component": "ModelRendererComponent", "fields": {"FilePath": "Asset/Model/cube.obj"}},
        {"component": "ColliderComponent", "fields": {"isDynamic": False, "colliders": [{"type": 1, "radius": 0.5, "isTrigger": True}]}},
    ])
    created = a.call("prefab_create", id=coin["id"], path="Asset/Prefab/Coin.prefab")
    check(created["path"].endswith("Asset/Prefab/Coin.prefab") and Path(created["file"]).is_file() and created["guid"],
          f"prefab_create {created['path']} guid {created['guid']}")
    check(a.call("prefab_status", id=a.one("Coin")["id"])["instance"], "the source entity became an instance")
    a.undo("")
    check(not a.call("prefab_status", id=a.one("Coin")["id"])["instance"], "undo unlinked the instance (file kept)")
    check(Path(created["file"]).is_file(), "the .prefab file stays after undo")
    a.redo()
    check(a.call("prefab_status", id=a.one("Coin")["id"])["instance"], "redo made it an instance again")
    deleted = a.call("entity_delete", id=a.one("Coin")["id"])
    check(deleted["deleted"] == 1 and not a.find("Coin"), "entity_delete the source coin")

    parent = a.call("entity_create", name="Coins", position=[0, 0, 4])
    for i in range(3):
        placed = a.call("prefab_instantiate", path="Asset/Prefab/Coin.prefab", position=[i * 2.0 - 2.0, 0.6, 0], name=f"Coin{i}")
        check(placed["name"] == f"Coin{i}" and close(placed["transform"]["position"][0], i * 2.0 - 2.0), f"prefab_instantiate Coin{i}")
    a.undo()
    check(not a.find("Coin2"), "undo removed the last instance")
    a.redo()
    check(len(a.find("Coin2")) == 1, "redo placed it again")
    a.error("prefab_instantiate", -32000, "", path="Asset/Prefab/Missing.prefab")

    for i in range(3):
        moved = a.call("entity_reparent", id=a.one(f"Coin{i}")["id"], parent=a.one("Coins")["id"])
        check(moved["changed"] and moved["parent"] == a.one("Coins")["id"], f"entity_reparent Coin{i} under Coins")
    check(close(a.one("Coin2")["transform"]["worldPosition"][2], 4), "Coin2 follows the Coins parent (world z = 4)")
    a.undo()
    check(close(a.one("Coin2")["transform"]["worldPosition"][2], 0), "undo unparented Coin2 (world z = 0)")
    a.redo()
    check(abs(a.one("Coin2")["transform"]["worldPosition"][2] - 4) < 1e-3, "redo parented Coin2 again (world z = 4)")

    # override + revert on a separate instance (Revert All also returns the root name to the Prefab's, like the editor)
    status = a.call("prefab_status", id=a.one("Coin1")["id"])
    check(status["instance"] and status["path"].endswith("Coin.prefab"), f"prefab_status Coin1 ({status['overrides']} overrides)")
    a.call("prefab_instantiate", path="Asset/Prefab/Coin.prefab", position=[0, 0.6, -3], name="CoinProbe")
    base = a.call("prefab_status", id=a.one("CoinProbe")["id"])["overrides"]
    collider = a.fields("CoinProbe", "ColliderComponent")
    collider["colliders"][0]["isTrigger"] = False
    a.call("component_set", id=a.one("CoinProbe")["id"], component="ColliderComponent", fields={"colliders": collider["colliders"]})
    changed = a.call("prefab_status", id=a.one("CoinProbe")["id"])["overrides"]
    check(changed > base, f"the collider change is an override ({base} -> {changed})")
    reverted = a.call("prefab_revert", id=a.one("CoinProbe")["id"])
    root = reverted["root"]
    after = a.call("component_get", id=root["id"], component="ColliderComponent")["components"]["ColliderComponent"]
    # Only the kept placement (Position) can remain an override.
    check(reverted["overrides"] <= 1 and root["name"] == "Coin" and after["colliders"][0]["isTrigger"] is True
          and close(root["transform"]["position"][2], -3),
          "prefab_revert restored the prefab values and name, kept the placement")
    a.undo()
    check(a.fields("CoinProbe", "ColliderComponent")["colliders"][0]["isTrigger"] is False, "undo of revert brought the overrides back")
    a.redo()
    check(not a.find("CoinProbe") and a.fields("Coin", "ColliderComponent")["colliders"][0]["isTrigger"] is True, "redo reverted again")
    a.call("entity_delete", id=a.one("Coin")["id"])

    # apply: change the prefab for every instance (not undoable by design)
    collider = a.fields("Coin0", "ColliderComponent")
    collider["colliders"][0]["radius"] = 0.75
    a.call("component_set", id=a.one("Coin0")["id"], component="ColliderComponent", fields={"colliders": collider["colliders"]})
    pending = a.call("prefab_status", id=a.one("Coin0")["id"])["overrides"]
    applied = a.call("prefab_apply", id=a.one("Coin0")["id"])
    # The root placement stays an instance override (Apply All keeps the Prefab's root Transform).
    check(applied["overrides"] < pending and "0.75" in Path(created["file"]).read_text(encoding="utf-8", errors="replace"),
          f"prefab_apply wrote the change to Coin.prefab ({pending} -> {applied['overrides']} overrides)")
    check(close(a.fields("Coin2", "ColliderComponent")["colliders"][0]["radius"], 0.75), "prefab_apply updated the other instances")
    check("Coin0" not in Path(created["file"]).read_text(encoding="utf-8", errors="replace"),
          "prefab_apply kept the root name out of the Prefab")
    check(coin_layout(a, "after prefab_apply") == EXPECTED_COINS, "prefab_apply kept every instance's name and placement")
    for i in range(3):
        overrides = a.call("prefab_status", id=a.one(f"Coin{i}")["id"])["overrides"]
        check(overrides >= 1, f"Coin{i} keeps its name / placement overrides after the apply ({overrides})")

    # duplicate / delete
    copy = a.call("entity_duplicate", id=a.one("Coin0")["id"], name="CoinExtra", position=[4, 0.6, 0])
    check(copy["name"] == "CoinExtra" and close(copy["transform"]["position"][0], 4), "entity_duplicate Coin0 -> CoinExtra")
    a.undo()
    check(not a.find("CoinExtra"), "undo removed the copy")
    a.redo()
    check(len(a.find("CoinExtra")) == 1, "redo duplicated again")
    a.call("entity_delete", id=a.one("CoinExtra")["id"])
    check(not a.find("CoinExtra"), "entity_delete CoinExtra")
    a.undo()
    check(len(a.find("CoinExtra")) == 1, "undo of delete restored it")
    a.redo()
    check(not a.find("CoinExtra"), "redo deleted it again")
    check(coin_layout(a, "after the prefab steps") == EXPECTED_COINS, "the three coins keep their names and positions")


def build_assets(a: Author, work: Path) -> None:
    folder = a.call("assets_create", kind="folder", path="Asset/Material")
    check(a.file("Asset/Material").is_dir() and folder["guid"] == "" and folder["content"] is None, "assets_create folder")
    material = a.call("assets_create", kind="material", path="Asset/Material/Gold.mat", fields={})
    check(a.file("Asset/Material/Gold.mat").is_file() and material["content"]["Kind"] == "Material", "assets_create material")
    a.error("assets_create", -32000, "", kind="material", path="Asset/Material/Gold.mat")
    a.undo()
    check(not a.file("Asset/Material/Gold.mat").exists(), "undo deleted Gold.mat")
    a.redo()
    check(a.file("Asset/Material/Gold.mat").is_file(), "redo created it again")
    moved = a.call("assets_move", path="Asset/Material/Gold.mat", to="Asset/Prefab/Gold.mat")
    check(a.file("Asset/Prefab/Gold.mat").is_file() and not a.file("Asset/Material/Gold.mat").exists(), "assets_move Gold.mat")
    a.undo()
    check(a.file("Asset/Material/Gold.mat").is_file(), "undo moved it back")

    source = work / "source"
    source.mkdir(exist_ok=True)
    write_png(source / "coin_icon.png", (240, 200, 40))
    imported = a.call("assets_import", source=str(source / "coin_icon.png"), path="Asset/Texture/")
    check(imported["path"] == "Asset/Texture/coin_icon.png" and imported["guid"] and a.file(imported["path"]).is_file()
          and imported["importer"] == "Texture", f"assets_import coin_icon.png guid {imported['guid']}")
    a.undo()
    check(not a.file("Asset/Texture/coin_icon.png").exists(), "undo removed the imported file")
    a.redo()
    check(a.file("Asset/Texture/coin_icon.png").is_file(), "redo imported it again")
    guid = a.call("assets_search", text="coin_icon")["assets"][0]["guid"]
    renamed = a.call("assets_rename", path="Asset/Texture/coin_icon.png", name="coin.png")
    check(renamed["guidKept"] and renamed["guid"] == guid and a.file("Asset/Texture/coin.png").is_file()
          and a.file("Asset/Texture/coin.png.meta").is_file() and not a.file("Asset/Texture/coin_icon.png").exists(),
          "assets_rename keeps the GUID and moves the .meta")
    a.undo()
    check(a.file("Asset/Texture/coin_icon.png").is_file(), "undo renamed it back")
    a.redo()
    found = a.call("assets_search", text="coin.png", importer="Texture")
    check(found["total"] >= 1 and found["assets"][0]["guid"] == guid, "assets_search finds the renamed texture with the same GUID")
    a.error("assets_move", -32000, "", path="Asset/Texture/coin.png", to="../outside.png")

    scene_asset = a.call("assets_create", kind="scene", path="Asset/Scene/Empty.scene")
    check(a.file("Asset/Scene/Empty.scene").is_file() and scene_asset["guid"], "assets_create scene")


def exercise_scripts(a: Author, build_script: bool) -> None:
    project = SCRIPT_DIR / "Script.vcxproj"
    filters = SCRIPT_DIR / "Script.vcxproj.filters"
    before = (project.read_bytes(), filters.read_bytes())
    created = a.call("script_create", name=SCRIPT_NAME, fields=[
        {"name": "turnSpeed", "type": "float", "default": 90},
        {"name": "label", "type": "string", "default": "coin"},
    ], onUpdate="(void)deltaTime;")
    header, source = Path(created["header"]), Path(created["source"])
    check(header.is_file() and source.is_file() and b"CoinSpinner.cpp" in project.read_bytes()
          and "SCRIPT_REFLECT_FIELD(float, turnSpeed" in header.read_text(encoding="utf-8-sig"),
          "script_create wrote CoinSpinner.h / .cpp and added them to Script.vcxproj")
    check(SCRIPT_NAME in a.call("script_list")["sources"], "script_list lists the new source")
    a.error("script_create", -32000, "", name=SCRIPT_NAME)
    a.error("script_create", -32602, "", name="1bad")
    a.error("script_attach", -32000, "", id=a.one("Coin0")["id"], script=SCRIPT_NAME)

    if build_script:
        job = a.call("script_build")
        deadline = time.monotonic() + 900
        while True:
            status = a.call("job_status", job=job["job"], tail=20)
            if status["state"] != "running" or time.monotonic() > deadline:
                break
            time.sleep(2)
        check(status["state"] == "succeeded", f"script_build {status['state']} ({status['error']}) {status['output'][-5:]}")
        reloaded = a.call("script_reload")
        check(SCRIPT_NAME in reloaded["scripts"], "script_reload loads CoinSpinner")
        attached = a.call("script_attach", id=a.one("Coin0")["id"], script=SCRIPT_NAME, fields={"turnSpeed": 180})
        check(close(attached["fields"][SCRIPT_NAME]["turnSpeed"], 180), "script_attach CoinSpinner")
        a.undo()
    else:
        skip("script_build: building Script.dll needs MSBuild; run with --build-script to build and attach CoinSpinner")

    a.undo("")
    check(not header.exists() and not source.exists() and (project.read_bytes(), filters.read_bytes()) == before,
          "undo of script_create removed the files and restored Script.vcxproj byte for byte")
    a.redo()
    check(header.is_file(), "redo created the script again")
    a.undo()
    check(not header.exists(), "undo removed it again")
    reloaded = a.call("script_reload")
    check(reloaded["reloaded"] and "Character" in reloaded["scripts"], "script_reload keeps Character")


def save_and_reload(a: Author) -> None:
    check(coin_layout(a, "before saving") == EXPECTED_COINS, "the coins are unchanged by the asset and script steps")
    for i in range(3):
        log(f"Coin{i} overrides before saving: {a.call('prefab_status', id=a.one(f'Coin{i}')['id'])['overrides']}")
    a.error("scene_save", -32000, "no file")
    saved = a.call("scene_save_as", path="Asset/Scene/CoinGarden.scene")
    check(a.file("Asset/Scene/CoinGarden.scene").is_file() and saved["name"] == "CoinGarden" and saved["guid"] and saved["bytes"] > 0,
          f"scene_save_as {saved['path']} ({saved['entityCount']} entities, guid {saved['guid']})")
    a.error("scene_save_as", -32000, "", path="C:/Windows/Temp/CoinGarden.scene")
    a.call("component_set", id=a.one("Hero")["id"], component="ScriptComponent", fields={"Character": {"hp": 5}})
    again = a.call("scene_save")
    check(again["path"] == saved["path"] and again["entityCount"] == saved["entityCount"], "scene_save to the same file")
    count = saved["entityCount"]

    loaded = a.call("scene_load", path="Asset/Scene/CoinGarden.scene")
    check(loaded["entityCount"] == count, f"scene_load CoinGarden ({loaded['entityCount']} entities)")
    hero = a.one("Hero")
    check(close(hero["transform"]["position"][1], 2.5), "Hero position survived the round trip")
    character = a.fields("Hero", "ScriptComponent")["Character"]
    check(close(character["speed"], 7.5) and character["hp"] == 5, "Hero Character script fields survived the round trip")
    for i in range(3):
        check(close(a.one(f"Coin{i}")["transform"]["worldPosition"][2], 4), f"Coin{i} is still a child of Coins (world z = 4)")
        status = a.call("prefab_status", id=a.one(f"Coin{i}")["id"])
        check(status["instance"] and status["path"].endswith("Coin.prefab"), f"Coin{i} is still a Coin.prefab instance")
    check(a.fields("Floor", "ColliderComponent")["colliders"][0]["type"] == 0, "Floor collider survived the round trip")


def play_and_export(a: Author, work: Path) -> None:
    a.call("play_start")
    wait_state(a.s, "playing")
    a.error("entity_create", -32000, "", name="Late")
    a.call("play_stop")
    wait_state(a.s, "stopped")
    check(len(a.find("Hero")) == 1, "play_start / play_stop; mutations are refused while playing")

    out = work / "export"
    refused = a.s.app_error("project_export", output=str(out), name="CoinGarden")
    if refused:
        check("not available" in refused, "project_export reports 'not available'")
        skip(f"project_export: {refused.strip()[:200]}")
        return
    job = json.loads(a.s.last_content[0]["text"])
    deadline = time.monotonic() + 900
    while True:
        status = a.call("job_status", job=job["job"])
        if status["state"] != "running" or time.monotonic() > deadline:
            break
        time.sleep(2)
    check(status["state"] == "succeeded" and Path(job["pack"]).is_file(),
          f"project_export wrote {job['pack']} ({status['state']}: {status['error']} {status['output'][-3:]})")


def run(work: Path, build_script: bool) -> None:
    project = work / "project"
    shutil.copytree(REPO_ROOT / "Templates" / "BlankProject", project)
    script_backup = {p: p.read_bytes() for p in (SCRIPT_DIR / "Script.vcxproj", SCRIPT_DIR / "Script.vcxproj.filters")}

    port = free_port()
    mcp = McpProcess(["--port", str(port), "--cache", str(work / "catalog.json")])
    engine = None
    quit_sent = False
    try:
        mcp.result("initialize", {"protocolVersion": PROTOCOL, "capabilities": {}, "clientInfo": {"name": "authoring-selftest", "version": "1"}})
        mcp.notify("notifications/initialized")
        log("starting hidden Debug engine through Invoke-EngineCheck.ps1 ...")
        engine = launch_engine(port=port, project=str(project), scene="Asset/Scene/Main.scene",
                               label="ISSUE-099: MCP authoring selftest", seconds=1200,
                               startup_timeout=3600)  # covers waiting in the machine-wide check queue
        # A project-mode Debug engine can be busy importing assets right after the port opens: wait for it to answer
        # first, then give the bridge time to attach on its own.
        started = time.monotonic()
        with AutomationClient(port, timeout=600) as client:
            discovered = client.call("rpc.discover")
        log(f"the engine answered rpc.discover {time.monotonic() - started:.1f} s after the port opened")
        attached = mcp.wait_notification("notifications/tools/list_changed", 120)
        if not attached:
            log("engine check output:\n  " + "\n  ".join(engine.output[-30:]))
        check(attached, "the bridge attached")
        descriptors = {d["name"]: d for d in discovered["descriptors"]}
        check(discovered["problems"] == [] and NEW_METHODS <= set(descriptors),
              f"rpc.discover lists the {len(NEW_METHODS)} authoring methods without problems")
        tools = {t["name"] for t in mcp.result("tools/list")["tools"]}
        check({_tool(m) for m in NEW_METHODS} <= tools, "tools/list has a tool for each authoring method")

        a = Author(Session(mcp, descriptors), project)
        build_scene(a)
        build_coins(a)
        build_assets(a, work)
        exercise_scripts(a, build_script)
        save_and_reload(a)
        play_and_export(a, work)

        untested = sorted(NEW_METHODS - a.s.called)
        if not build_script:
            untested = [m for m in untested if m != "script.build"]
        if "job.status" in untested:
            a.error("job_status", -32000, "", job=999999)
            untested.remove("job.status")
        check(untested == [], f"every authoring method was called through MCP (missing: {untested})")
        a.call("engine_quit")
        quit_sent = True
    finally:
        mcp.close()
        if engine is not None and not quit_sent:
            try:
                with AutomationClient(port, timeout=10) as client:
                    client.call("engine.quit")
            except Exception:  # noqa: BLE001
                pass
        # The test creates CoinSpinner in the engine's Script project; never leave it behind.
        for suffix in (".h", ".cpp"):
            leftover = SCRIPT_DIR / "Script" / f"{SCRIPT_NAME}{suffix}"
            if leftover.exists():
                leftover.unlink()
        for path, data in script_backup.items():
            if path.read_bytes() != data:
                path.write_bytes(data)

    if engine is not None:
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
    parser.add_argument("--build-script", action="store_true",
                        help="also run script_build (MSBuild of Script.vcxproj, Debug x64), script_reload and attach CoinSpinner")
    args = parser.parse_args()
    work = Path(args.work) if args.work else Path(tempfile.mkdtemp(prefix="GameEngineMcpAuthoringTest-"))
    work.mkdir(parents=True, exist_ok=True)
    log(f"work folder: {work}")
    try:
        run(work, args.build_script)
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
