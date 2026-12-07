"""Generate the SkinnedAnimation scene (Asset/Scene/Main.scene).

Usage:  python generate_skinned_animation.py [--out <path>]

Five skinned characters on a stage, all values fixed:
  front row (left to right): Akai + Akai_Idle, Akai + Akai_Run (in place),
                             Y Bot + Akai_Idle (cross-rig clip, as in PlatformerTechDemo), Y Bot + Jumping Up
  back right: Y Bot driven by an Autopilot square (input changes direction every 0.6 s), so
              PlatformerAnimationController keeps blending between the run and idle clips.
Instances of the same FBX use different clips (clips are bound per instance), which this scene checks.
Each character uses PlatformerCharacterController + PlatformerAnimationController; a character
that stands still plays its `idleAnimation` clip, so the clip under test is set there.
Run with `--play` (lockstep: 1 frame = 1 fixed step), so the pose at a given frame is fixed.
Without `--play` the scene shows the bind pose (reference case `bind-pose`).
Camera at (0, 1.5, -6.2) looking at (0, 1.0, 0.6).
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

# ColliderComponent: type 0 box, 1 sphere, 2 capsule, 3 mesh. Sizes are in the entity's local units (scaled by Scale).
def collider(dynamic=False, shape=0, size=(1, 1, 1), offset=(0, 0, 0), rotation_offset=(0, 0, 0), radius=0.5,
             height=1.0, friction=(0.8, 0.6), layer=0, trigger=False, lock_rotation=False):
    lock = str(lock_rotation).lower()
    return ("      - Component: ColliderComponent\n"
            f"        isDynamic: {str(dynamic).lower()}\n        autoMass: true\n        Mass: 1\n"
            "        colliders:\n"
            f"          - type: {shape}\n"
            f"            size: [{', '.join(fmt(v) for v in size)}]\n"
            f"            offset: [{', '.join(fmt(v) for v in offset)}]\n"
            f"            rotationOffset: [{', '.join(fmt(v) for v in rotation_offset)}]\n"
            f"            radius: {fmt(radius)}\n            height: {fmt(height)}\n"
            f"            staticFriction: {fmt(friction[0])}\n            dynamicFriction: {fmt(friction[1])}\n"
            "            restitution: 0\n"
            f"            collisionLayer: {layer}\n"
            f"            lockRotX: {lock}\n            lockRotY: {lock}\n            lockRotZ: {lock}\n"
            f"            isTrigger: {str(trigger).lower()}\n"
            '            boneName: ""')


def script(name, fields=None, extra=None):
    """A CustomScriptComponent block. fields: {key: yaml-scalar-or-flow-text}."""
    lines = [f"      - Component: {name}"]
    for key, value in (fields or {}).items():
        lines.append(f"        {key}: {value}")
    if extra:
        lines.append(extra)
    return "\n".join(lines)


def solid_box(scene, name, position, size, color=(0.8, 0.8, 0.8), roughness=0.8, rotation=(0, 0, 0, 1),
              metallic=0.0, scripts=(), texture_path="Asset\\Texture\\white.tga", uv=1.0):
    """A cube.obj box with a matching static box collider."""
    textured = texture_path != "Asset\\Texture\\white.tga"
    return scene.add(name, position, rotation, size, components=(
        collider(),
        material(PBR, color, metallic, roughness, diffuse_texture=textured), texture(texture_path, uv),
        model("Asset\\Model\\cube.obj")) + tuple(scripts))


def character(scene, name, position, controller_fields=None, autopilot=None, animation_fields=None, yaw=0.0,
              color=(0.94, 0.96, 1.0)):
    """Y Bot (scale 0.01) with the PlatformerCharacterController capsule from PlatformerTechDemo.scene."""
    fields = {"maxGroundSpeed": 7, "killY": -14, "maxHealth": 3, "SelfLayerBit": 10,
              "Checkpoint": v3(*position)}
    fields.update(controller_fields or {})
    extra = None
    if autopilot:
        extra = "        Autopilot:\n" + "\n".join(
            f"          - [{', '.join(fmt(v) for v in key)}]" for key in autopilot)
    animation = {"idleAnimation": "Asset/Model/Akai_Idle.fbx", "runAnimation": "Asset/Model/Akai_Run.fbx",
                 "jumpUpAnimation": "Asset/Model/Jumping Up.fbx", "fallAnimation": "Asset/Model/Jumping Down.fbx",
                 "blendSpeed": 8, "runPlaybackScale": 1, "squashAmount": 0}
    animation.update(animation_fields or {})
    return scene.add(name, position, yaw_rotation(yaw), (0.01, 0.01, 0.01), components=(
        collider(dynamic=True, shape=2, offset=(0, 75, 0), rotation_offset=(0, 0, -90), radius=25, height=100,
                 friction=(0, 0), layer=1, lock_rotation=True),
        material(RIM_TOON, color, 0.05, 0.62), texture(),
        model("Asset/Model\\Y Bot.fbx"),
        script("PlatformerCharacterController", fields, extra),
        script("PlatformerAnimationController", animation)))


def moving_platform(scene, name, position, size, offset, cycle, phase=0.0, color=(0.9, 0.7, 0.3)):
    return solid_box(scene, name, position, size, color=color, roughness=0.5, scripts=(
        script("PlatformerMovingPlatform", {
            "localOffset": v3(*offset), "cycleSeconds": fmt(cycle), "phaseOffset": fmt(phase),
            "carryPlayer": "true", "interactionFeedbackEnabled": "false", "pathTelegraphEnabled": "false",
            "motionTrailEnabled": "false", "platformGlowEnabled": "false"}),))
# ---------------------------------------------------------------- scene content


def akai(scene, name, position, clip, yaw=180.0, path="Asset\\Model\\Akai.fbx"):
    return scene.add(name, position, yaw_rotation(yaw), (0.01, 0.01, 0.01), components=(
        collider(dynamic=True, shape=2, offset=(0, 75, 0), rotation_offset=(0, 0, -90), radius=25, height=100,
                 friction=(0, 0), layer=1, lock_rotation=True),
        material(PBR, (0.86, 0.8, 0.74), 0.0, 0.6), texture(),
        model(path),
        script("PlatformerCharacterController", {"SelfLayerBit": 10, "Checkpoint": v3(*position)}),
        script("PlatformerAnimationController", {"idleAnimation": clip, "runAnimation": "Asset/Model/Akai_Run.fbx",
                                                 "squashAmount": 0})))


SQUARE = [(0.0, 0, 0, 0)] + [(0.4 + 0.6 * i, dx, dz, 0) for i, (dx, dz) in
                             enumerate([(1, 0), (0, 1), (-1, 0), (0, -1)] * 6)]


def build():
    scene = Scene()
    scene.add("Camera", (0, 1.5, -6.2), components=(camera((0, 1.0, 0.6), fov=0.85, far=1024),))
    sun_dir = (0.4, -0.65, 0.65)
    scene.add("Key Light (CSM)", (0, 30, 0), look_rotation(*sun_dir), components=(
        light(4, color=(1.3, 1.25, 1.15), ambient=(0.25, 0.26, 0.3), direction=sun_dir, range_=500, bias=0.002,
              csm={"CascadeCount": 3}),))
    sky(scene)
    solid_box(scene, "Stage", (0, -0.5, 1), (12, 1, 8), color=(0.55, 0.55, 0.6), roughness=0.85,
              texture_path="Asset\\Texture\\mesh.png", uv=0.3)
    box(scene, "Backdrop", (0, 2.5, 5.2), (14, 6, 0.3), color=(0.75, 0.72, 0.68), roughness=0.9)

    akai(scene, "Akai Idle", (-2.7, 0.05, 0), "Asset/Model/Akai_Idle.fbx")
    akai(scene, "Akai Run (in place)", (-0.9, 0.05, 0), "Asset/Model/Akai_Run.fbx")
    character(scene, "YBot Idle (Akai clip)", (0.9, 0.05, 0), yaw=180,
              animation_fields={"idleAnimation": "Asset/Model/Akai_Idle.fbx"})
    character(scene, "YBot Jumping Up", (2.7, 0.05, 0), yaw=180,
              animation_fields={"idleAnimation": "Asset/Model/Jumping Up.fbx"})
    character(scene, "YBot Blend (autopilot square)", (1.8, 0.05, 2.0), yaw=180, autopilot=SQUARE,
              controller_fields={"maxGroundSpeed": 1.8}, color=(1.0, 0.85, 0.55),
              animation_fields={"idleAnimation": "Asset/Model/Akai_Idle.fbx"})
    return scene


def animated(scene, name, position, controller, timeline, color=(0.94, 0.96, 1.0), yaw=180.0):
    """Y Bot driven by an AnimatorComponent (ISSUE-060) and an AnimatorTimelineDriver (fixed parameter timeline).
    No collider / character controller: the animator alone decides the pose (and root motion moves the transform)."""
    keys = "\n".join("          - {" + ", ".join(f"{k}: {v}" for k, v in key.items()) + "}" for key in timeline)
    driver = "      - Component: AnimatorTimelineDriver\n        LogEvents: true"
    if keys:
        driver += "\n        Timeline:\n" + keys
    return scene.add(name, position, yaw_rotation(yaw), (0.01, 0.01, 0.01), components=(
        material(RIM_TOON, color, 0.05, 0.62), texture(),
        model("Asset/Model\\Y Bot.fbx"),
        script("AnimatorComponent", {"controller": controller, "playbackSpeed": 1, "logActivity": "true"}),
        driver))


def build_animator():
    """`animator` case: four Y Bots, each with an .animator controller (Asset/Animator/*.animator).
    left to right: Locomotion (1D blend tree Idle/Run + Jump trigger, footstep / apex events),
                   Directional (2D freeform directional), Layers (masked override + additive), RootMotion."""
    scene = Scene()
    scene.add("Camera", (0, 1.5, -6.2), components=(camera((0, 1.0, 0.6), fov=0.85, far=1024),))
    sun_dir = (0.4, -0.65, 0.65)
    scene.add("Key Light (CSM)", (0, 30, 0), look_rotation(*sun_dir), components=(
        light(4, color=(1.3, 1.25, 1.15), ambient=(0.25, 0.26, 0.3), direction=sun_dir, range_=500, bias=0.002,
              csm={"CascadeCount": 3}),))
    sky(scene)
    solid_box(scene, "Stage", (0, -0.5, 1), (12, 1, 8), color=(0.55, 0.55, 0.6), roughness=0.85,
              texture_path="Asset\\Texture\\mesh.png", uv=0.3)
    box(scene, "Backdrop", (0, 2.5, 5.2), (14, 6, 0.3), color=(0.75, 0.72, 0.68), roughness=0.9)

    animated(scene, "Locomotion", (-2.7, 0.0, 0), "Asset/Animator/Locomotion.animator", [
        {"Time": 0.5, "Op": "SetFloat", "Parameter": "Speed", "Value": 0.5},
        {"Time": 1.0, "Op": "SetFloat", "Parameter": "Speed", "Value": 1},
        {"Time": 1.5, "Op": "SetTrigger", "Parameter": "Jump", "Value": 0},
        {"Time": 1.6, "Op": "Snapshot"},
        {"Time": 2.0, "Op": "SetFloat", "Parameter": "Speed", "Value": 0.3},
        {"Time": 2.5, "Op": "Snapshot"},
    ])
    animated(scene, "Directional", (-0.9, 0.0, 0), "Asset/Animator/Directional.animator", [
        {"Time": 0.5, "Op": "SetFloat", "Parameter": "MoveY", "Value": 0.5},
        {"Time": 1.5, "Op": "SetFloat", "Parameter": "MoveX", "Value": 0.7},
        {"Time": 1.5, "Op": "SetFloat", "Parameter": "MoveY", "Value": 0.7},
        {"Time": 2.0, "Op": "Snapshot"},
    ], color=(0.7, 0.9, 1.0))
    animated(scene, "Layers", (0.9, 0.0, 0), "Asset/Animator/Layered.animator", [
        {"Time": 0.5, "Op": "SetLayerWeight", "Layer": 1, "Value": 1},
        {"Time": 0.5, "Op": "SetBool", "Parameter": "Wave", "Value": 1},
        {"Time": 1.0, "Op": "Snapshot"},
    ], color=(1.0, 0.85, 0.55))
    animated(scene, "RootMotion", (2.7, 0.0, 0), "Asset/Animator/RootMotion.animator", [
        {"Time": 2.0, "Op": "Snapshot"},
    ], color=(0.8, 1.0, 0.75))
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    parser.add_argument("--variant", default="main", choices=["main", "animator"],
                        help="main: Main.scene (cases play / bind-pose); animator: Animator.scene (case animator)")
    args = parser.parse_args()
    scene = build_animator() if args.variant == "animator" else build()
    path = scene.write(args.out)
    print(f"Wrote {path}: {scene.next_id - 1} entities")


if __name__ == "__main__":
    main()
