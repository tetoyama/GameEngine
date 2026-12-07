"""Generate the LodProbes test scenes (ISSUE-064).

Usage:  python generate_lod_probes.py [--variant lod|lod-static|probes] [--out <path>]

Variants (all values fixed, no randomness):
  lod         Asset/Scene/Lod.scene (StartScene). 8 x 16 LODGroup parents on a floor, z = 4 .. 64 m.
              Each parent has three child renderers LOD0 / LOD1 / LOD2 (UV spheres with 48x24 / 16x8 / 8x4
              segments, Asset/Model/lod_sphere_*.obj, tinted white / green / blue so the level is visible in the
              capture). Thresholds 0.12 / 0.05 / 0.015 of the screen height, cross-fade 10 %, culled below LOD2.
  lod-static  Asset/Scene/LodStatic.scene. The same field, but every renderer is a StaticEntity with a
              CullingComponent, so the static-batch CPU / GPU culling paths choose the level.
  probes      Asset/Scene/Probes.scene. A closed 8 x 4 x 8 m room (red left wall, green right wall, white
              elsewhere) lit by one shadowless point light, a LightProbeGroup (4 x 3 x 4 grid) and a box-projected
              ReflectionProbe (64 px). BakedData points at Asset/Baked/Probes/*.lprobe|.rprobe, which are committed
              with the template (re-bake with --bake-lighting; the baker overwrites the same files).
Models and textures resolve from the project first, then the engine root.
Standard library only; the verifier runs it as `python -I ... --variant <v> --out <path>` when the scene is missing.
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


def camera(target, fov=1.0, near=0.1, far=1024.0, post_effects=None):
    text = ("      - Component: CameraComponent\n        isLock: true\n"
            f"        Target: {v3(*target)}\n        NearClip: {fmt(near)}\n"
            f"        FarClip: {fmt(far)}\n        FOV: {fmt(fov)}")
    if post_effects:
        text += "\n" + post_effects
    return text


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
UNLIT, PBR, PBR_TOON, TOON, RIM_TOON = 0, 1, 2, 3, 4


def material(shader, color=(1, 1, 1), metallic=0.0, roughness=0.5, emissive=(0, 0, 0), emissive_intensity=0.0,
             diffuse_texture=False, normal_texture=False, environment=True):
    return ("      - Component: MaterialComponent\n"
            f"        ShaderID: {shader}\n        Material:\n"
            f"          BaseColor: {v4(*color, 1)}\n          Metallic: {fmt(metallic)}\n"
            f"          Roughness: {fmt(roughness)}\n          AO: 0\n"
            f"          EmissiveColor: {v3(*emissive)}\n          EmissiveIntensity: {fmt(emissive_intensity)}\n"
            f"          UseDiffuseTexture: {str(diffuse_texture).lower()}\n"
            f"          UseNormalTexture: {str(normal_texture).lower()}\n"
            f"          UseEnvironmentMap: {str(environment).lower()}")


def texture(path="Asset\\Texture\\white.tga", uv=1.0):
    return ("      - Component: TextureComponent\n"
            f"        FilePath: {path}\n        UV_Slice_X: {fmt(uv)}\n        UV_Slice_Y: {fmt(uv)}\n"
            "        AnimationNum: 0")


def model(path, animation_time=0.0, animations=None, blender=False):
    text = ("      - Component: ModelRendererComponent\n"
            f"        FilePath: {path}\n        isBlender: {str(blender).lower()}\n        AnimationTime: {fmt(animation_time)}")
    if animations:
        text += "\n        Animations:\n" + "\n".join(f"          {key}: {value}" for key, value in animations.items())
    return text


def sky(scene, texture_path="Asset\\Texture\\Daylight.png"):
    scene.add("Sky", scale=(500, 500, 500), components=(
        material(UNLIT, roughness=0, environment=False), texture(texture_path),
        model("Asset\\Model\\sky.fbx", blender=True),
        "      - Component: EnvironmentMapComponent\n        enabled: true"))


def box(scene, name, position, size, color=(0.8, 0.8, 0.8), metallic=0.0, roughness=0.8, shader=PBR,
        rotation=(0, 0, 0, 1), texture_path="Asset\\Texture\\white.tga", uv=1.0, emissive=(0, 0, 0),
        emissive_intensity=0.0):
    """cube.obj is a unit cube (-0.5..0.5), so scale == size."""
    textured = texture_path != "Asset\\Texture\\white.tga"
    return scene.add(name, position, rotation, size, components=(
        material(shader, color, metallic, roughness, emissive, emissive_intensity, diffuse_texture=textured),
        texture(texture_path, uv), model("Asset\\Model\\cube.obj")))


BALL_RADIUS = 0.2


def sphere(scene, name, position, radius, color, metallic=0.0, roughness=0.5, shader=PBR,
           emissive=(0, 0, 0), emissive_intensity=0.0):
    """ball.fbx has a radius of about BALL_RADIUS at scale 1."""
    s = radius / BALL_RADIUS
    return scene.add(name, position, (0, 0, 0, 1), (s, s, s), components=(
        material(shader, color, metallic, roughness, emissive, emissive_intensity),
        texture(), model("Asset\\Model\\ball.fbx")))

# ---------------------------------------------------------------- LOD field


LOD_MODELS = ["Asset\\Model\\lod_sphere_48x24.obj", "Asset\\Model\\lod_sphere_16x8.obj",
              "Asset\\Model\\lod_sphere_8x4.obj"]
LOD_TINTS = [(0.92, 0.92, 0.9), (0.45, 0.85, 0.45), (0.4, 0.55, 0.95)]
LOD_THRESHOLDS = [0.12, 0.05, 0.015]
FIELD_COLUMNS = 8
FIELD_ROWS = 16
FIELD_SPACING_X = 2.5
FIELD_SPACING_Z = 4.0
SPHERE_RADIUS = 0.5               # the OBJ spheres have radius 1 -> scale 0.5


def lod_group(levels, size):
    lines = ["      - Component: LODGroupComponent", "        Levels:"]
    for threshold, renderers in levels:
        lines.append(f"          - ScreenRelativeHeight: {fmt(threshold)}")
        lines.append(f"            Renderers: [{', '.join(str(r) for r in renderers)}]")
    lines += [f"        LocalCenter: {v3(0, 0, 0)}", f"        Size: {fmt(size)}",
              "        FadeWidth: 0.1", "        CrossFade: true", "        CullBelowLastLevel: true"]
    return "\n".join(lines)


STATIC = "      - Component: StaticEntityComponent\n      - Component: CullingComponent"


def build_lod(static):
    scene = Scene()
    scene.add("Camera", (0, 2.2, -2.0), components=(camera((0, 0.6, 30.0), fov=1.0, far=1024.0),))
    sun_dir = (0.4, -0.75, 0.5)
    scene.add("Sun (CSM)", (0, 20, 0), look_rotation(*sun_dir), components=(
        light(4, color=(1.0, 0.97, 0.92), ambient=(0.18, 0.19, 0.22), direction=sun_dir, range_=500, bias=0.002,
              csm={"CascadeCount": 3}),))
    sky(scene)
    box(scene, "Floor", (0, -0.25, 34), (40, 0.5, 80), color=(0.55, 0.55, 0.57), roughness=0.9)

    x0 = -FIELD_SPACING_X * (FIELD_COLUMNS - 1) / 2
    for row in range(FIELD_ROWS):
        for column in range(FIELD_COLUMNS):
            position = (x0 + column * FIELD_SPACING_X, SPHERE_RADIUS, 4.0 + row * FIELD_SPACING_Z)
            # 親 (LODGroup) の ID は子より先に決まる: 子の ID = 親 + 1 .. 親 + 3。
            parent = scene.next_id
            levels = [(LOD_THRESHOLDS[level], [parent + 1 + level]) for level in range(3)]
            scene.add(f"LOD {row:02d}-{column}", position, components=(lod_group(levels, 2 * SPHERE_RADIUS),))
            for level in range(3):
                components = [material(PBR, LOD_TINTS[level], 0.0, 0.45), texture(), model(LOD_MODELS[level])]
                if static:
                    components.append(STATIC)
                scene.add(f"LOD {row:02d}-{column}_LOD{level}", scale=(SPHERE_RADIUS,) * 3, parent=parent,
                          components=tuple(components))
    return scene


# ---------------------------------------------------------------- probe room


ROOM = 8.0
ROOM_HEIGHT = 4.0
WALL = 0.2


def point_light(position, color, ambient, range_):
    return light(2, color=color, ambient=ambient, position=position, range_=range_, shadow=False)


def build_probes():
    scene = Scene()
    scene.add("Camera", (0, 2.0, -3.3), components=(camera((0.0, 1.0, 1.5), fov=1.15, far=100.0),))
    light_position = (0, 3.4, 0.5)
    scene.add("Room Light", light_position, components=(
        point_light(light_position, (5.0, 4.7, 4.2), (0.04, 0.04, 0.045), 12.0),))
    sky(scene)
    half = ROOM / 2
    white = (0.8, 0.8, 0.8)
    box(scene, "Floor", (0, -WALL / 2, 0), (ROOM, WALL, ROOM), color=white, roughness=0.9)
    box(scene, "Ceiling", (0, ROOM_HEIGHT + WALL / 2, 0), (ROOM, WALL, ROOM), color=white, roughness=0.9)
    box(scene, "Wall Red", (-half - WALL / 2, ROOM_HEIGHT / 2, 0), (WALL, ROOM_HEIGHT, ROOM),
        color=(0.85, 0.12, 0.1), roughness=0.9)
    box(scene, "Wall Green", (half + WALL / 2, ROOM_HEIGHT / 2, 0), (WALL, ROOM_HEIGHT, ROOM),
        color=(0.12, 0.75, 0.15), roughness=0.9)
    box(scene, "Wall Back", (0, ROOM_HEIGHT / 2, half + WALL / 2), (ROOM, ROOM_HEIGHT, WALL), color=white,
        roughness=0.9)
    box(scene, "Wall Front", (0, ROOM_HEIGHT / 2, -half - WALL / 2), (ROOM, ROOM_HEIGHT, WALL), color=white,
        roughness=0.9)

    sphere(scene, "Matte Sphere", (-1.6, 0.8, 1.2), 0.8, (0.85, 0.85, 0.85), metallic=0.0, roughness=0.9)
    sphere(scene, "Chrome Sphere", (1.5, 0.8, 1.0), 0.8, (0.95, 0.95, 0.95), metallic=1.0, roughness=0.12)
    sphere(scene, "Rough Metal Sphere", (0.0, 0.5, 2.6), 0.5, (0.95, 0.75, 0.45), metallic=1.0, roughness=0.45)
    box(scene, "Pillar", (-0.2, 1.0, 3.2), (0.6, 2.0, 0.6), color=white, roughness=0.8)

    scene.add("Light Probes", (0, ROOM_HEIGHT / 2, 0), components=((
        "      - Component: LightProbeGroupComponent\n        Enabled: true\n"
        f"        Size: {v3(ROOM - 0.4, ROOM_HEIGHT - 0.4, ROOM - 0.4)}\n"
        "        DimsX: 4\n        DimsY: 3\n        DimsZ: 4\n        Intensity: 1\n        BlendDistance: 0.5\n"
        "        BakedData: Asset/Baked/Probes/LightProbes.lprobe"),))
    scene.add("Reflection Probe", (0, 1.5, 0.5), components=((
        "      - Component: ReflectionProbeComponent\n        Enabled: true\n"
        f"        BoxSize: {v3(ROOM, ROOM_HEIGHT, ROOM)}\n        BoxProjection: true\n        BlendDistance: 0.5\n"
        "        Intensity: 1\n        Resolution: 64\n"
        "        BakedData: Asset/Baked/Probes/ReflectionProbe.rprobe"),))
    return scene


VARIANTS = {
    "lod": ("Lod.scene", lambda: build_lod(False)),
    "lod-static": ("LodStatic.scene", lambda: build_lod(True)),
    "probes": ("Probes.scene", build_probes),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--variant", choices=sorted(VARIANTS), default="lod")
    parser.add_argument("--out", default=None)
    args = parser.parse_args()
    file_name, build = VARIANTS[args.variant]
    out = args.out or os.path.join(os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", file_name)
    scene = build()
    path = scene.write(out)
    print(f"Wrote {path}: {scene.next_id - 1} entities ({args.variant})")


if __name__ == "__main__":
    main()
