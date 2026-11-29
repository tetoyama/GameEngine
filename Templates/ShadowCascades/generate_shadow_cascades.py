"""Generate the ShadowCascades scene (Asset/Scene/Main.scene).

Usage:  python generate_shadow_cascades.py [--out <path>]

Layout (all values fixed, no randomness):
  * a 14 x 220 ground strip running along +z with two rows of pillars every 8 units,
    so pillar shadows fall across the strip in every CSM cascade (4 cascades, 160 units).
  * a low sun from the left (long shadows: peter-panning and cascade seams are easy to see),
    a grazing-angle ramp and a thin wall near the camera (shadow acne / light leaking).
  * a shadow-casting point light inside a small open box on the left, with a cube and a sphere
    whose shadows fall on the box floor and walls (cube-map shadow faces).
  * a shadow-casting spot light on the right, pointing down at a sphere on a pedestal.
  * the scene camera at (0, 3.2, -7) looking down the strip (locked target).
Models and textures resolve from the engine root (project asset fallback).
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

# ---------------------------------------------------------------- scene content

STRIP_LENGTH = 220.0
PILLAR_STEP = 8.0
SHADOW_DISTANCE = 160.0


def build():
    scene = Scene()
    scene.add("Camera", (0, 3.2, -7), components=(camera((0, 1.0, 30), fov=0.95, far=1024),))
    sun_dir = (0.75, -0.55, 0.3)
    scene.add("Sun (CSM)", (0, 30, 0), look_rotation(*sun_dir), components=(
        light(4, color=(1.5, 1.42, 1.28), ambient=(0.16, 0.17, 0.2), direction=sun_dir, range_=500, bias=0.002,
              csm={"CascadeCount": 4, "ShadowDistance": fmt(SHADOW_DISTANCE), "SplitMode": 0,
                   "SplitLambda": 0.85}),))
    sky(scene)

    # ground strip (checker texture makes cascade resolution changes visible)
    box(scene, "Ground Strip", (0, -0.5, STRIP_LENGTH / 2 - 10), (14, 1, STRIP_LENGTH), color=(0.75, 0.75, 0.75),
        roughness=0.9, texture_path="Asset\\Texture\\mesh.png", uv=0.05)
    box(scene, "Outer Ground", (0, -1.2, STRIP_LENGTH / 2 - 10), (200, 1, STRIP_LENGTH + 40),
        color=(0.35, 0.4, 0.3), roughness=1.0)

    # pillars on both sides, every PILLAR_STEP along the strip
    z = 6.0
    index = 0
    while z < STRIP_LENGTH - 20:
        for side in (-1, 1):
            box(scene, f"Pillar {index} {'L' if side < 0 else 'R'}", (side * 5.5, 2.0, z), (0.6, 4.0, 0.6),
                color=(0.85, 0.82, 0.78), roughness=0.7)
        index += 1
        z += PILLAR_STEP
    # cross beams every fourth pair (thin geometry: shadow detail in far cascades)
    z = 6.0
    while z < STRIP_LENGTH - 20:
        box(scene, f"Beam {int(z)}", (0, 4.15, z), (11.6, 0.3, 0.3), color=(0.6, 0.45, 0.3), roughness=0.6)
        z += PILLAR_STEP * 4

    # near-camera acne / leaking probes
    ramp_angle = math.radians(12)
    scene.add("Grazing Ramp", (-1.5, 0.35, 4.5), (math.sin(ramp_angle / 2), 0, 0, math.cos(ramp_angle / 2)),
              (3, 0.1, 5), components=(material(PBR, (0.9, 0.9, 0.9), 0, 0.8), texture(),
                                       model("Asset\\Model\\cube.obj")))
    box(scene, "Thin Wall", (1.8, 1.0, 5.5), (0.08, 2.0, 3.0), color=(0.9, 0.9, 0.9), roughness=0.8)
    sphere(scene, "Contact Sphere", (2.6, 0.6, 3.2), 0.6, (0.8, 0.8, 0.85), 0.0, 0.4)

    # point light shadow box (left, open towards the camera and the strip centre)
    bx, bz = -9.5, 9.0
    box(scene, "PointBox Floor", (bx, 0.05, bz), (6, 0.1, 6), color=(0.8, 0.8, 0.8), roughness=0.9)
    box(scene, "PointBox Back", (bx, 1.5, bz + 3), (6, 3, 0.2), color=(0.8, 0.8, 0.8), roughness=0.9)
    box(scene, "PointBox Left", (bx - 3, 1.5, bz), (0.2, 3, 6), color=(0.8, 0.8, 0.8), roughness=0.9)
    box(scene, "PointBox Cube", (bx - 0.8, 0.5, bz + 0.6), (1, 1, 1), color=(0.3, 0.6, 0.9), roughness=0.5)
    sphere(scene, "PointBox Sphere", (bx + 1.2, 0.5, bz - 0.4), 0.5, (0.9, 0.5, 0.3), 0.0, 0.4)
    scene.add("Point Light (shadow)", (bx, 2.6, bz - 0.5), components=(
        light(2, color=(2.0, 1.7, 1.2), position=(bx, 2.6, bz - 0.5), range_=9, bias=0.005),))

    # spot light shadow (right)
    sx, sz = 8.5, 8.0
    box(scene, "Spot Pad", (sx, 0.05, sz), (6, 0.1, 6), color=(0.85, 0.85, 0.85), roughness=0.9)
    box(scene, "Spot Pedestal", (sx, 0.6, sz), (0.8, 1.2, 0.8), color=(0.5, 0.5, 0.55), roughness=0.6)
    sphere(scene, "Spot Sphere", (sx, 1.7, sz), 0.5, (0.4, 0.8, 0.4), 0.0, 0.4)
    spot_pos = (sx - 1.5, 6.0, sz - 2.0)
    spot_dir = (1.5, -6.0 + 1.0, 2.0)
    scene.add("Spot Light (shadow)", spot_pos, look_rotation(*spot_dir), components=(
        light(3, color=(1.4, 1.6, 2.0), position=spot_pos, direction=spot_dir, range_=14, inner=18, outer=30,
              bias=0.003),))
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    args = parser.parse_args()
    scene = build()
    path = scene.write(args.out)
    print(f"Wrote {path}: {scene.next_id - 1} entities")


if __name__ == "__main__":
    main()
