"""End-to-end test of the scene view tools (ISSUE-055) through the automation API.

Starts a hidden Debug engine with --automation-port through Tools/Verify/Invoke-EngineCheck.ps1
(legacy repo-root mode) on a scene generated from Templates/MaterialGallery and checks, through the editor.* methods:

- multi-selection: replace / toggle / add, active entity
- snap values: a snapped move lands on the move step; a snapped rotation about the selection center
  turns every object by exactly the rotate step
- one undo restores the whole multi-object move
- bulk edit: one Transform axis and a generic YAML property on every selected entity, then one undo
- delete / duplicate / parent of the selection, each undone by one undo
- Frame Selected: the camera keeps its rotation and moves so the selection center lies straight ahead

    python -I Tools/MCP/scene_view_selftest.py

Exit code 0 on success. Python standard library only.
"""

from __future__ import annotations

import math
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from engine_client import REPO_ROOT, AutomationClient, launch_engine  # noqa: E402

TEMPLATE = "MaterialGallery"
EPSILON = 1.0e-3


def log(message: str) -> None:
    print(f"[scene-view] {message}", flush=True)


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)
    log("ok: " + message)


def near(a: float, b: float, epsilon: float = EPSILON) -> bool:
    return abs(a - b) <= epsilon


def vec_near(a: list[float], b: list[float], epsilon: float = EPSILON) -> bool:
    return all(near(x, y, epsilon) for x, y in zip(a, b))


def sub(a: list[float], b: list[float]) -> list[float]:
    return [x - y for x, y in zip(a, b)]


def length(v: list[float]) -> float:
    return math.sqrt(sum(x * x for x in v))


def positions(client: AutomationClient, ids: list[int]) -> dict[int, list[float]]:
    result = {}
    for entity_id in ids:
        result[entity_id] = client.call("entity.get", {"id": entity_id})["transform"]["position"]
    return result


def transforms(client: AutomationClient, ids: list[int]) -> dict[int, dict[str, Any]]:
    return {entity_id: client.call("entity.get", {"id": entity_id})["transform"] for entity_id in ids}


def pick_root_entities(client: AutomationClient, count: int) -> list[int]:
    """Entities with a Transform and no parent, so local position == world position."""
    entities = client.call("entity.query", {"component": "TransformComponent", "limit": 500})["entities"]
    roots = []
    for entity in entities:
        detail = client.call("entity.get", {"id": entity["id"]})
        transform = detail["components"].get("TransformComponent") or {}
        if int(transform.get("Parent", 0)) == 0 and not detail["components"].get("CameraComponent"):
            roots.append(entity["id"])
        if len(roots) == count:
            break
    return roots


def generate_scene(out: Path) -> None:
    generators = list((REPO_ROOT / "Templates" / TEMPLATE).glob("generate*.py"))
    if len(generators) != 1:
        raise RuntimeError(f"{TEMPLATE} has {len(generators)} scene generators")
    subprocess.run([sys.executable, "-I", str(generators[0]), "--out", str(out)], check=True, stdout=subprocess.DEVNULL)
    if not out.is_file():
        raise RuntimeError(f"generator did not write {out}")


def run(client: AutomationClient, scene: Path) -> None:
    info = client.call("engine.info")
    check("editor.selection.set" in info["methods"], "engine exposes editor.* methods")
    client.call("scene.load", {"path": str(scene)})

    ids = pick_root_entities(client, 3)
    check(len(ids) == 3, f"found 3 root entities {ids}")

    # ---- multi-selection ----
    selection = client.call("editor.selection.set", {"ids": ids})
    check(selection["count"] == 3 and selection["active"] == ids[-1], "replace selects 3, last is active")
    selection = client.call("editor.selection.set", {"ids": [ids[1]], "mode": "toggle"})
    check(selection["count"] == 2 and ids[1] not in selection["ids"], "toggle removes one")
    selection = client.call("editor.selection.set", {"ids": [ids[1]], "mode": "add"})
    check(selection["count"] == 3 and selection["active"] == ids[1], "add brings it back as active")
    check(client.call("editor.selection.get")["count"] == 3, "selection.get reports 3")

    # ---- snapped move, global, one undo ----
    view = client.call("editor.sceneView.set", {
        "space": "global", "pivot": "center", "snapEnabled": False,
        "translateSnap": 0.5, "rotateSnap": 15.0, "scaleSnap": 0.25,
    })
    check(view["translateSnap"] == 0.5 and view["pivot"] == "center", "scene view settings applied")
    before = positions(client, ids)
    client.call("editor.transformSelection", {"translation": [0.37, 0.0, 0.12], "snap": True})
    after = positions(client, ids)
    for entity_id in ids:
        delta = sub(after[entity_id], before[entity_id])
        check(vec_near(delta, [0.5, 0.0, 0.0]), f"snapped move of {entity_id} is [0.5, 0, 0] (got {delta})")
    undo = client.call("editor.undo")
    check(undo["undone"], f"undo '{undo['description']}'")
    restored = positions(client, ids)
    check(all(vec_near(restored[i], before[i]) for i in ids), "one undo restores all three positions")

    # Without snap the raw value is used.
    client.call("editor.transformSelection", {"translation": [0.37, 0.0, 0.0], "snap": False})
    raw = positions(client, ids)
    check(all(near(raw[i][0] - before[i][0], 0.37) for i in ids), "unsnapped move keeps 0.37")
    client.call("editor.undo")

    # ---- snapped rotation about the selection center ----
    center = [sum(before[i][k] for i in ids) / len(ids) for k in range(3)]
    client.call("editor.transformSelection", {"rotationDegrees": [0.0, 20.0, 0.0], "snap": True})
    rotated = positions(client, ids)
    for entity_id in ids:
        a = sub(before[entity_id], center)
        b = sub(rotated[entity_id], center)
        flat_a, flat_b = math.hypot(a[0], a[2]), math.hypot(b[0], b[2])
        check(near(flat_a, flat_b, 1e-2), f"{entity_id} keeps its distance to the center")
        if flat_a > 0.05:
            angle = math.degrees(math.atan2(a[0] * b[2] - a[2] * b[0], a[0] * b[0] + a[2] * b[2]))
            check(near(abs(angle), 15.0, 0.05), f"{entity_id} turned 15 deg about the center (got {angle:.3f})")
    client.call("editor.undo")
    check(all(vec_near(v, before[i]) for i, v in positions(client, ids).items()), "rotation undone in one step")

    # ---- pivot mode: rotation keeps positions ----
    client.call("editor.sceneView.set", {"pivot": "pivot"})
    client.call("editor.transformSelection", {"rotationDegrees": [0.0, 20.0, 0.0], "snap": True})
    check(all(vec_near(v, before[i]) for i, v in positions(client, ids).items()), "pivot rotation keeps every position")
    client.call("editor.undo")

    # ---- bulk edit: one Transform axis ----
    start = transforms(client, ids)
    edit = client.call("editor.inspector.set", {"component": "TransformComponent", "field": "Scale", "axis": 1, "value": 2.5})
    check(edit["changed"] == 3, "bulk edit changed 3 entities")
    edited = transforms(client, ids)
    for entity_id in ids:
        check(near(edited[entity_id]["scale"][1], 2.5), f"{entity_id} scale.y = 2.5")
        check(near(edited[entity_id]["scale"][0], start[entity_id]["scale"][0]), f"{entity_id} scale.x untouched")
    values = client.call("editor.inspector.values", {"component": "TransformComponent", "path": "Scale.y"})
    check(not values["mixed"] and len(values["values"]) == 3, f"Scale.y no longer mixed {values['values']}")
    client.call("editor.undo")
    undone = transforms(client, ids)
    check(all(vec_near(undone[i]["scale"], start[i]["scale"]) for i in ids), "one undo restores every scale")

    # ---- bulk edit: generic YAML property (NameComponent.Name) ----
    names_before = [client.call("entity.get", {"id": i})["name"] for i in ids]
    common = client.call("editor.inspector.common")["components"]
    log(f"common components: {common}")
    client.call("editor.inspector.set", {"component": "NameComponent", "path": "Name", "value": "BulkName"})
    names = [client.call("entity.get", {"id": i})["name"] for i in ids]
    check(names == ["BulkName"] * 3, "generic bulk edit renamed all three")
    client.call("editor.undo")
    check([client.call("entity.get", {"id": i})["name"] for i in ids] == names_before, "one undo restores all names")

    # ---- Frame Selected ----
    camera_before = client.call("editor.camera.get")
    framed = client.call("editor.frameSelected")
    check(framed["framed"], "frameSelected succeeded")
    camera = framed["camera"]
    check(vec_near(camera["rotationEuler"], camera_before["rotationEuler"]), "camera rotation unchanged")
    pitch, yaw = camera["rotationEuler"][0], camera["rotationEuler"][1]
    front = [math.sin(yaw) * math.cos(pitch), -math.sin(pitch), math.cos(yaw) * math.cos(pitch)]
    to_center = sub(framed["center"], camera["position"])
    distance = length(to_center)
    direction = [x / distance for x in to_center]
    check(vec_near(direction, front, 1e-3), f"selection center is straight ahead (dir {direction}, front {front})")
    check(near(distance, framed["distance"], 1e-3) and distance > framed["radius"], f"camera {distance:.2f} from the center, radius {framed['radius']:.2f}")

    # ---- duplicate / delete / parent, each one undo ----
    alive_before = client.call("scene.list")["scenes"][0]["entityCount"]
    duplicated = client.call("editor.selection.duplicate")
    check(duplicated["duplicated"] == 3 and duplicated["count"] == 3 and not set(duplicated["ids"]) & set(ids), "duplicate selects 3 new entities")
    check(client.call("scene.list")["scenes"][0]["entityCount"] >= alive_before + 3, "entity count grew")
    client.call("editor.undo")
    check(client.call("scene.list")["scenes"][0]["entityCount"] == alive_before, "one undo removes all duplicates")

    client.call("editor.selection.set", {"ids": ids})
    deleted = client.call("editor.selection.delete")
    check(deleted["deleted"] == 3 and deleted["count"] == 0, "delete removes 3 and clears the selection")
    client.call("editor.undo")
    restored_selection = client.call("editor.selection.get")
    check(restored_selection["count"] == 3, "one undo restores all three and reselects them")
    ids = restored_selection["ids"]

    client.call("editor.selection.set", {"ids": ids[:2]})
    parented = client.call("editor.selection.parent", {"parent": ids[2]})
    check(parented["changed"] == 2, "parent two under the third")
    for entity_id in ids[:2]:
        parent = client.call("entity.get", {"id": entity_id})["components"]["TransformComponent"]["Parent"]
        check(int(parent) == ids[2] & 0xffffffff, f"{entity_id} parent is the third entity")
    client.call("editor.undo")
    for entity_id in ids[:2]:
        parent = client.call("entity.get", {"id": entity_id})["components"]["TransformComponent"]["Parent"]
        check(int(parent) == 0, f"{entity_id} parent restored by one undo")


def main() -> int:
    work = Path(tempfile.mkdtemp(prefix="scene_view_selftest_"))
    scene = work / f"{TEMPLATE}.scene"
    generate_scene(scene)
    log(f"generated {scene}")
    log("starting hidden Debug engine through Invoke-EngineCheck.ps1 ...")
    started = time.monotonic()
    engine = launch_engine(label="ISSUE-055: scene view selftest", seconds=600)
    log(f"automation server up on 127.0.0.1:{engine.port} after {time.monotonic() - started:.1f} s")
    failure = None
    try:
        with AutomationClient(engine.port) as client:
            try:
                run(client, scene)
            finally:
                try:
                    client.call("engine.quit")
                except Exception:  # noqa: BLE001
                    pass
    except Exception as error:  # noqa: BLE001
        failure = error
    code = engine.wait(timeout=300)
    log(engine.result_line or "(no verify result line)")
    if failure:
        log(f"FAILED: {failure}")
        return 1
    if code != 0:
        log(f"FAILED: engine check exit code {code}")
        return 1
    log("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
