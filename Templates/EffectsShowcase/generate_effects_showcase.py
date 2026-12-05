"""Generate the EffectsShowcase scenes (Asset/Scene/Main.scene, Asset/Scene/Perf.scene).

Usage:  python generate_effects_showcase.py [--variant Main|Perf] [--out <path>]

Effekseer reference scenes (all values fixed, no randomness). Effects come from the engine's Asset/Effect folder
(project paths fall back to the engine root), play on start and loop, so they animate only under `--play`
(lockstep: 1 frame = 1 fixed step, so a capture frame is reproducible).
  * Main: one instance of every renderer type in Asset/Effect: Laser 01-03, Sprite (billboard / fixed / fixed-Y),
    Ribbon (parent / sword), Ring (two shapes), Track, Model (UV scroll), Distortion, spawn methods and turbulence
    (one of them with a custom material, Emissive.efkmat). A dark floor and a few colored boxes behind the
    distortion effect, so additive and distortion effects are visible.
  * Perf: a grid of instances in front of the camera plus the same grid behind it (off-screen). Measures update / draw
    cost per instance and what culling saves. Cheap effects only, so the total stays far below the
    Effekseer instance limit and every path simulates the same particles.
Standard library only; the verifier runs it as `python -I ... --out <path>` when the scene is missing.
"""
import argparse
import math
import os

# ---------------------------------------------------------------- scene writer
# (the same small helper is inlined in every Templates/*/generate_*.py, because a
#  template must stay self-contained when the Hub copies it)


def fmt(value):
    text = f"{value:.6f}".rstrip("0").rstrip(".")
    return text if text not in ("-0", "") else "0"


def v3(x, y, z):
    return f"{{x: {fmt(x)}, y: {fmt(y)}, z: {fmt(z)}}}"


def v4(x, y, z, w):
    return f"{{x: {fmt(x)}, y: {fmt(y)}, z: {fmt(z)}, w: {fmt(w)}}}"


def look_rotation(dx, dy, dz):
    """Quaternion [x, y, z, w] that turns +z (TransformComponent::front) toward (dx, dy, dz)."""
    length = math.sqrt(dx * dx + dy * dy + dz * dz)
    dx, dy, dz = dx / length, dy / length, dz / length
    yaw = math.atan2(dx, dz)
    pitch = -math.asin(max(-1.0, min(1.0, dy)))
    sy, cy = math.sin(yaw / 2), math.cos(yaw / 2)
    sp, cp = math.sin(pitch / 2), math.cos(pitch / 2)
    return (cy * sp, sy * cp, -sy * sp, cy * cp)


def yaw_rotation(degrees):
    half = math.radians(degrees) / 2
    return (0.0, math.sin(half), 0.0, math.cos(half))


class Scene:
    def __init__(self):
        self.blocks = []
        self.next_id = 1

    def add(self, name, position=(0, 0, 0), rotation=(0, 0, 0, 1), scale=(1, 1, 1), parent=0, components=()):
        entity_id = self.next_id
        self.next_id += 1
        lines = [f"  - Entity: {entity_id}", "    Components:",
                 "      - Component: NameComponent", f"        Name: {name}",
                 "      - Component: TransformComponent",
                 f"        Position: {v3(*position)}",
                 f"        Rotation: [{', '.join(fmt(v) for v in rotation)}]",
                 f"        Scale: {v3(*scale)}",
                 f"        Parent: {parent}"]
        for component in components:
            lines.append(component)
        self.blocks.append("\n".join(lines) + "\n")
        return entity_id

    def write(self, path):
        cap = self.next_id + 64
        header = ("SceneSettings:\n  Storage:\n"
                  f"    ExpectedEntities: {cap}\n    ExpectedTransforms: {cap}\n"
                  f"    ExpectedRenderables: {cap}\n    ExpectedCullingComponents: {cap}\n"
                  f"    ExpectedStaticEntities: {cap}\n"
                  "    PreallocatedTransformPages: 0\n    PreallocatedTagPages: 0\n"
                  f"    RenderPacketReserve: {cap}\n    VisibleEntityReserve: {cap}\n"
                  "    StaticBatchReserve: 16\n    AllowRuntimeGrowth: true\n    LogCapacityGrowth: false\n"
                  "Entities:\n")
        path = os.path.abspath(path)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(header + "".join(self.blocks))
        return path


def camera(target, fov=1.0, near=0.1, far=1024.0):
    return ("      - Component: CameraComponent\n        isLock: true\n"
            f"        Target: {v3(*target)}\n        NearClip: {fmt(near)}\n"
            f"        FarClip: {fmt(far)}\n        FOV: {fmt(fov)}")


# LightComponent.LightType: 2 point, 3 spot, 4 directional CSM.
def light(light_type, color=(1, 1, 1), ambient=(0, 0, 0), position=(0, 0, 0), direction=(0, 0, 1),
          range_=0.0, inner=0.0, outer=0.0, bias=0.002, shadow=True, csm=None):
    text = ("      - Component: LightComponent\n        Enable: 1\n"
            f"        LightType: {light_type}\n        CastShadow: {1 if shadow else 0}\n"
            f"        Position: {v4(*position, 0)}\n        Direction: {v4(*direction, 0)}\n"
            f"        Diffuse: {v4(*color, 1)}\n        Ambient: {v4(*ambient, 1)}\n"
            f"        Param: {v4(range_, inner, outer, bias)}")
    if csm:
        text += ("\n        CSM:\n" + "\n".join(f"          {key}: {value}" for key, value in csm.items()))
    return text


# MaterialComponent.ShaderID: 0 Unlit, 1 PBR, 2 PBRToon, 3 Toon, 4 RimToon (EngineConfig ShaderMaterial order).
UNLIT, PBR = 0, 1


def material(shader, color=(1, 1, 1), metallic=0.0, roughness=0.5, emissive=(0, 0, 0), emissive_intensity=0.0,
             diffuse_texture=False, environment=True):
    return ("      - Component: MaterialComponent\n"
            f"        ShaderID: {shader}\n        Material:\n"
            f"          BaseColor: {v4(*color, 1)}\n          Metallic: {fmt(metallic)}\n"
            f"          Roughness: {fmt(roughness)}\n          AO: 0\n"
            f"          EmissiveColor: {v3(*emissive)}\n          EmissiveIntensity: {fmt(emissive_intensity)}\n"
            f"          UseDiffuseTexture: {str(diffuse_texture).lower()}\n"
            "          UseNormalTexture: false\n"
            f"          UseEnvironmentMap: {str(environment).lower()}")


def texture(path="Asset\\Texture\\white.tga", uv=1.0):
    return ("      - Component: TextureComponent\n"
            f"        FilePath: {path}\n        UV_Slice_X: {fmt(uv)}\n        UV_Slice_Y: {fmt(uv)}\n"
            "        AnimationNum: 0")


def model(path, blender=False):
    return ("      - Component: ModelRendererComponent\n"
            f"        FilePath: {path}\n        isBlender: {str(blender).lower()}\n        AnimationTime: 0")


def box(scene, name, position, size, color=(0.8, 0.8, 0.8), roughness=0.8, emissive=(0, 0, 0),
        emissive_intensity=0.0):
    """cube.obj is a unit cube (-0.5..0.5), so scale == size."""
    return scene.add(name, position, (0, 0, 0, 1), size, components=(
        material(PBR, color, 0.0, roughness, emissive, emissive_intensity), texture(),
        model("Asset\\Model\\cube.obj")))


def effect(path, loop=True, time_scale=1.0):
    return ("      - Component: EffectComponent\n"
            f"        FilePath: {path}\n        Loop: {str(loop).lower()}\n        Volume: 1\n"
            f"        PlayOnStart: true\n        TimeScale: {fmt(time_scale)}\n        MaxPlayTime: 0")


EFFECT_DIR = "Asset/Effect/"


def effect_entity(scene, name, file_name, position, scale=0.35, yaw=0.0):
    return scene.add(name, position, yaw_rotation(yaw), (scale, scale, scale),
                     components=(effect(EFFECT_DIR + file_name),))


def environment(scene):
    sun_dir = (0.35, -0.8, 0.5)
    scene.add("Sun (CSM)", (0, 30, 0), look_rotation(*sun_dir), components=(
        light(4, color=(0.55, 0.55, 0.6), ambient=(0.08, 0.08, 0.1), direction=sun_dir, range_=500, bias=0.002,
              csm={"CascadeCount": 2}),))
    # dark floor: additive effects read best on a dark background
    box(scene, "Floor", (0, -0.5, 6), (60, 1, 60), color=(0.12, 0.12, 0.14), roughness=0.95)


# ---------------------------------------------------------------- scenes


def build_main():
    scene = Scene()
    scene.add("Camera", (0, 4.5, -13), components=(camera((0, 1.2, 4), fov=0.9),))
    environment(scene)
    # colored backdrop behind the distortion effect (distortion needs something to bend)
    box(scene, "Backdrop Red", (-1.2, 1.0, -1.0), (1.0, 2.0, 0.2), color=(0.9, 0.2, 0.15))
    box(scene, "Backdrop Green", (0.0, 1.0, -1.0), (1.0, 2.0, 0.2), color=(0.2, 0.85, 0.3))
    box(scene, "Backdrop Blue", (1.2, 1.0, -1.0), (1.0, 2.0, 0.2), color=(0.2, 0.35, 0.95))

    # front row: model, distortion, material
    effect_entity(scene, "Model UV", "Simple_Model_UV.efkefc", (-5.0, 0.5, -3.0))
    effect_entity(scene, "Distortion", "Simple_Distortion.efkefc", (0.0, 1.0, -2.0))
    effect_entity(scene, "Turbulence Material", "Simple_Turbulence_Particles.efkefc", (5.0, 0.5, -3.0))
    # row 1: lasers (fire along +x), track
    effect_entity(scene, "Laser 01", "Laser01.efkefc", (-7.0, 0.8, 1.0), yaw=90)
    effect_entity(scene, "Laser 02", "Laser02.efkefc", (-7.0, 0.8, 3.0), yaw=90)
    effect_entity(scene, "Laser 03", "Laser03.efkefc", (-7.0, 0.8, 5.0), yaw=90)
    effect_entity(scene, "Track", "Simple_Track1.efkefc", (5.0, 0.5, 2.0))
    # row 2: sprites
    effect_entity(scene, "Sprite Billboard", "Simple_Sprite_BillBoard.efkefc", (-6.0, 0.5, 8.0))
    effect_entity(scene, "Sprite Fixed", "Simple_Sprite_Fixed.efkefc", (-3.0, 0.5, 8.0))
    effect_entity(scene, "Sprite Fixed Y", "Simple_Sprite_FixedYAxis.efkefc", (0.0, 0.5, 8.0))
    effect_entity(scene, "Spawn Method", "Simple_SpawnMethod1.efkefc", (3.0, 0.5, 8.0))
    effect_entity(scene, "Fireworks", "Simple_Turbulence_Fireworks.efkefc", (6.0, 0.5, 8.0))
    # row 3: ribbons and rings
    effect_entity(scene, "Ribbon Parent", "Simple_Ribbon_Parent.efkefc", (-6.0, 1.0, 13.0))
    effect_entity(scene, "Ribbon Sword", "Simple_Ribbon_Sword.efkefc", (-2.0, 1.0, 13.0))
    effect_entity(scene, "Ring 1", "Simple_Ring_Shape1.efkefc", (2.0, 1.0, 13.0))
    effect_entity(scene, "Ring 2", "Simple_Ring_Shape2.efkefc", (6.0, 1.0, 13.0))
    return scene


PERF_EFFECTS = ["Simple_Sprite_BillBoard.efkefc", "Simple_Ring_Shape1.efkefc",
                "Simple_Track1.efkefc", "Simple_Sprite_FixedYAxis.efkefc"]
PERF_COLUMNS = 8
PERF_ROWS = 6
PERF_SPACING = 2.5


def build_perf():
    scene = Scene()
    scene.add("Camera", (0, 9.0, -6.0), components=(camera((0, 0.5, 12.0), fov=1.0),))
    environment(scene)
    count = 0
    for side, z0 in (("Front", 4.0), ("Behind", -14.0)):
        for row in range(PERF_ROWS):
            for col in range(PERF_COLUMNS):
                x = (col - (PERF_COLUMNS - 1) / 2) * PERF_SPACING
                z = z0 + row * PERF_SPACING if side == "Front" else z0 - row * PERF_SPACING
                file_name = PERF_EFFECTS[(row * PERF_COLUMNS + col) % len(PERF_EFFECTS)]
                effect_entity(scene, f"{side} {row}-{col}", file_name, (x, 0.5, z), scale=0.4)
                count += 1
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--variant", default="Main", choices=["Main", "Perf"])
    parser.add_argument("--out", default=None)
    args = parser.parse_args()
    out = args.out or os.path.join(os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene",
                                   f"{args.variant}.scene")
    scene = build_main() if args.variant == "Main" else build_perf()
    path = scene.write(out)
    print(f"Wrote {path}: {scene.next_id - 1} entities")


if __name__ == "__main__":
    main()
