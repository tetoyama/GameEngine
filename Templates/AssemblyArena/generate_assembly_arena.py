"""Generate the Assembly Arena scenes.

Usage:  python generate_assembly_arena.py [--out <path>] [--variant Main|Drive|Build]

All variants share the same night arena; they differ only in the AssemblyArenaGame component:
  Main   (Asset/Scene/Main.scene)   keyboard play, starts in the garage (build mode)
  Drive  (Asset/Scene/Drive.scene)  verification autopilot: test drive, firing range, hazards
  Build  (Asset/Scene/Build.scene)  verification autopilot: build-mode edits, undo / redo, save / load

Layout (z is the course direction, fixed values, no randomness):
  z = 0          garage lift (build mode), the vehicle faces +z
  z = 12 .. 40   slalom with checkpoint gates at z = 20 and 40
  z = 50 .. 85   firing range; target dummy "Bulwark" at (0, 0, 70) facing the player
  z = 98         laser gate (two emitters, beam at 1.0 m)
  z = 109 .. 111 ground cutter strip in the left lane (x = -4 .. -2)
  z = 125        finish arch
Stands with thousands of GPU-culled static blocks line both sides; a few hundred neon point
lights use clustered lighting. Everything the game spawns at runtime (vehicle bodies, part
pieces, projectiles, effects, light flashes, build ghosts) is authored here as named pools
("AA.Body.N", "AA.Cube.N", ...) parked below the floor, so the runtime never loads resources.
Only engine assets (cube.obj, ball.fbx, white.tga, Effekseer samples) are referenced.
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
                  f"    StaticBatchReserve: {cap}\n    AllowRuntimeGrowth: true\n    LogCapacityGrowth: false\n"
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
          range_=0.0, inner=0.0, outer=0.0, bias=0.002, shadow=True, csm=None, enable=True):
    text = ("      - Component: LightComponent\n"
            f"        Enable: {1 if enable else 0}\n"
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
             environment=False):
    return ("      - Component: MaterialComponent\n"
            f"        ShaderID: {shader}\n        Material:\n"
            f"          BaseColor: {v4(*color, 1)}\n          Metallic: {fmt(metallic)}\n"
            f"          Roughness: {fmt(roughness)}\n          AO: 0\n"
            f"          EmissiveColor: {v3(*emissive)}\n          EmissiveIntensity: {fmt(emissive_intensity)}\n"
            "          UseDiffuseTexture: false\n"
            "          UseNormalTexture: false\n"
            f"          UseEnvironmentMap: {str(environment).lower()}")


def texture(path="Asset\\Texture\\white.tga", uv=1.0):
    return ("      - Component: TextureComponent\n"
            f"        FilePath: {path}\n        UV_Slice_X: {fmt(uv)}\n        UV_Slice_Y: {fmt(uv)}\n"
            "        AnimationNum: 0")


def model(path):
    return ("      - Component: ModelRendererComponent\n"
            f"        FilePath: {path}\n        isBlender: false\n        AnimationTime: 0")


CUBE = "Asset\\Model\\cube.obj"
BALL = "Asset\\Model\\ball.fbx"
BALL_RADIUS = 0.2
STATIC = ("      - Component: StaticEntityComponent", "      - Component: CullingComponent")


def collider(dynamic=False, size=(1, 1, 1), friction=(0.8, 0.7)):
    return ("      - Component: ColliderComponent\n"
            f"        isDynamic: {str(dynamic).lower()}\n        autoMass: true\n        Mass: 1\n"
            "        colliders:\n"
            "          - type: 0\n"
            f"            size: [{', '.join(fmt(v) for v in size)}]\n"
            "            offset: [0, 0, 0]\n            rotationOffset: [0, 0, 0]\n"
            "            radius: 0.5\n            height: 1\n"
            f"            staticFriction: {fmt(friction[0])}\n            dynamicFriction: {fmt(friction[1])}\n"
            "            restitution: 0\n            collisionLayer: 0\n"
            "            lockRotX: false\n            lockRotY: false\n            lockRotZ: false\n"
            "            isTrigger: false\n"
            '            boneName: ""')


def deco(scene, name, position, size, color, metallic=0.2, roughness=0.6, emissive=(0, 0, 0), intensity=0.0,
         rotation=(0, 0, 0, 1)):
    """A GPU-culled static cube (StaticBatch). cube.obj is a unit cube, so scale == size."""
    return scene.add(name, position, rotation, size, components=STATIC + (
        material(PBR, color, metallic, roughness, emissive, intensity), texture(), model(CUBE)))


def solid(scene, name, position, size, color, metallic=0.3, roughness=0.5, emissive=(0, 0, 0), intensity=0.0):
    """A static cube with a matching box collider (course geometry)."""
    return scene.add(name, position, (0, 0, 0, 1), size, components=(
        collider(size=(1, 1, 1)), material(PBR, color, metallic, roughness, emissive, intensity), texture(),
        model(CUBE)))


def point_light(scene, name, position, color, intensity, range_):
    c = tuple(channel * intensity for channel in color)
    return scene.add(name, position, components=(
        light(2, color=c, position=position, range_=range_, bias=0.002, shadow=False),))


# ---------------------------------------------------------------- post effects
VS = "Asset/Shader/PostEffectVS.cso"
EFFECTS = {
    # name: (pixel shader, Param, resolution scale, number of inputs)
    "SSAO": ("SSAO", (0.6, 0.03, 1.6, 0), 0.5, 1),
    "AOBlur": ("Blur", (1.5, 0, 0, 0), 0.5, 1),
    "AOComposite": ("SSAOComposite", (0, 0, 0, 0), 1.0, 2),
    "SSR": ("SSR", (32, 0.25, 0.6, 0), 1.0, 1),
    "BrightPass": ("BrightPass", (1.0, 0.5, 0, 0), 0.25, 1),
    "BloomBlur": ("Blur", (2.4, 0, 0, 0), 0.25, 1),
    "Bloom": ("CompositeBloom", (0.32, 0, 0, 0), 1.0, 2),
    "Fog": ("DepthFog", (35, 190, 0.7, 1.2), 1.0, 1),
}
GROUPS = [
    [("SSAO", ["in"]), ("AOBlur", ["SSAO"]), ("AOComposite", ["in", "AOBlur"])],
    [("SSR", ["in"])],
    [("BrightPass", ["in"]), ("BloomBlur", ["BrightPass"]), ("Bloom", ["in", "BloomBlur"])],
    [("Fog", ["in"])],
]


def post_effect_graph():
    nodes, links = [], []
    pin = [1]

    def new_pin():
        pin[0] += 1
        return pin[0]

    output_pin = new_pin()
    previous = -1
    for group in GROUPS:
        local = {}
        last = previous
        for name, sources in group:
            shader, param, scale, inputs = EFFECTS[name]
            index = len(nodes)
            in_pins = [new_pin() for _ in range(inputs)]
            out_pin = new_pin()
            nodes.append((name, shader, param, scale, in_pins, out_pin))
            for slot, source in enumerate(sources):
                start = previous if source == "in" else local[source]
                links.append((start, index, in_pins[slot]))
            local[name] = index
            last = index
        previous = last
    links.append((previous, -2, output_pin))

    lines = [f"        nextLinkId: {len(links) + 1}", f"        nextPinId: {pin[0] + 1}", "        PostEffects:"]
    for i, (name, shader, param, scale, in_pins, out_pin) in enumerate(nodes):
        lines += [f"          - Name: {name}", "            Enabled: true", f"            VS: {VS}",
                  f"            PS: Asset/Shader/{shader}.cso",
                  f"            NodePos: {{x: {fmt(-1600 + 260 * i)}, y: {fmt(60 * (i % 3))}}}",
                  f"            InputPins: [{', '.join(str(p) for p in in_pins)}]",
                  f"            OutputPin: {out_pin}", f"            Param: {v4(*param)}",
                  f"            ResolutionScale: {fmt(scale)}", "            MipLevels: 1"]
    lines.append("        PostEffectLinks:")
    for link_id, (start, end, end_pin) in enumerate(links, 1):
        start_attr = -1 if start < 0 else nodes[start][5]
        lines += [f"          - ID: {link_id}", f"            StartNode: {start}", f"            EndNode: {end}",
                  f"            StartAttr: {start_attr}", f"            EndAttr: {end_pin}"]
    lines += ["        ScreenInput:", '          Name: ""', "          NodePos: {x: -1900, y: 0}",
              "          OutputPin: 1",
              "        ScreenOutput:", '          Name: ""', "          NodePos: {x: 900, y: 0}",
              f"          InputPins: [{output_pin}]"]
    return "\n".join(lines)


# ---------------------------------------------------------------- palette
CYAN = (0.15, 0.85, 1.0)
MAGENTA = (1.0, 0.18, 0.75)
AMBER = (1.0, 0.55, 0.12)
VIOLET = (0.55, 0.3, 1.0)
RED = (1.0, 0.1, 0.18)
WHITE = (0.9, 0.95, 1.0)
STEEL = (0.16, 0.17, 0.2)
DARK = (0.035, 0.04, 0.05)

COURSE_HALF_WIDTH = 8.0
COURSE_START, COURSE_END = -8.0, 132.0


# ---------------------------------------------------------------- arena
def environment(scene):
    moon_dir = (0.35, -0.75, 0.55)
    scene.add("Moon (CSM)", (0, 40, 0), look_rotation(*moon_dir), components=(
        light(4, color=(0.32, 0.38, 0.55), ambient=(0.045, 0.05, 0.075), direction=moon_dir, range_=500,
              bias=0.002, csm={"CascadeCount": 4}),))
    # Floor: dark, semi-gloss (SSR picks up the neon; glossier floors turn point-light highlights into white blobs).
    solid(scene, "Floor", (0, -0.5, 60), (80, 1, 200), DARK, metallic=0.2, roughness=0.5)


def course(scene):
    # Lane markings: thin emissive strips on the floor (no colliders).
    for z in range(int(COURSE_START) + 4, int(COURSE_END), 8):
        deco(scene, f"Lane Tick {z} L", (-COURSE_HALF_WIDTH + 0.6, 0.006, z), (0.8, 0.012, 0.08), DARK,
             emissive=CYAN, intensity=1.2)
        deco(scene, f"Lane Tick {z} R", (COURSE_HALF_WIDTH - 0.6, 0.006, z), (0.8, 0.012, 0.08), DARK,
             emissive=CYAN, intensity=1.2)
    length = COURSE_END - COURSE_START
    mid = (COURSE_START + COURSE_END) * 0.5
    for side, color in ((-1, MAGENTA), (1, CYAN)):
        x = side * (COURSE_HALF_WIDTH + 0.3)
        solid(scene, f"Barrier {'L' if side < 0 else 'R'}", (x, 0.6, mid), (0.6, 1.2, length), STEEL,
              metallic=0.7, roughness=0.35)
        deco(scene, f"Barrier Neon {'L' if side < 0 else 'R'}", (x - side * 0.31, 0.9, mid), (0.04, 0.08, length),
             DARK, emissive=color, intensity=3.5)
        deco(scene, f"Barrier Cap {'L' if side < 0 else 'R'}", (x, 1.23, mid), (0.7, 0.06, length), DARK,
             emissive=color, intensity=1.2)
    # Back wall behind the garage and the end wall.
    solid(scene, "Garage Wall", (0, 2.5, COURSE_START - 0.5), (2 * COURSE_HALF_WIDTH + 1.2, 5, 1), STEEL)
    solid(scene, "End Wall", (0, 2.5, COURSE_END + 0.5), (2 * COURSE_HALF_WIDTH + 1.2, 5, 1), STEEL)


def garage(scene):
    deco(scene, "Garage Lift", (0, 0.004, 0), (6.5, 0.008, 6.5), (0.06, 0.07, 0.09), metallic=0.5, roughness=0.45)
    for i, (x, z, w, d) in enumerate(((0, 3.3, 6.6, 0.08), (0, -3.3, 6.6, 0.08), (3.3, 0, 0.08, 6.6),
                                      (-3.3, 0, 0.08, 6.6))):
        deco(scene, f"Garage Lift Edge {i}", (x, 0.012, z), (w, 0.02, d), DARK, emissive=CYAN, intensity=3.0)
    # Grid on the lift: 0.5 m cells around the vehicle origin.
    for i in range(-6, 7):
        deco(scene, f"Garage Grid X {i}", (i * 0.5, 0.009, 0), (0.015, 0.006, 6.4), DARK, emissive=CYAN,
             intensity=0.35)
        deco(scene, f"Garage Grid Z {i}", (0, 0.009, i * 0.5), (6.4, 0.006, 0.015), DARK, emissive=CYAN,
             intensity=0.35)
    # Portal frame over the lift.
    for side in (-1, 1):
        deco(scene, f"Garage Pillar {side}", (side * 4.2, 2.6, -3.6), (0.5, 5.2, 0.5), STEEL, metallic=0.7,
             roughness=0.3)
        deco(scene, f"Garage Pillar Neon {side}", (side * 3.93, 2.6, -3.6), (0.04, 4.8, 0.08), DARK,
             emissive=CYAN, intensity=4.0)
        point_light(scene, f"Garage Light {side}", (side * 3.0, 4.2, -1.5), (0.55, 0.85, 1.0), 1.4, 10)
    deco(scene, "Garage Beam", (0, 5.3, -3.6), (8.9, 0.4, 0.5), STEEL, metallic=0.7, roughness=0.3)
    deco(scene, "Garage Beam Neon", (0, 5.06, -3.6), (8.2, 0.06, 0.08), DARK, emissive=CYAN, intensity=4.0)
    point_light(scene, "Garage Light Top", (0, 5.0, 2.0), (0.9, 0.95, 1.0), 1.5, 11)
    point_light(scene, "Garage Light Front", (0, 2.2, 5.0), (0.6, 0.8, 1.0), 0.9, 8)


def gate(scene, name, z, color):
    for side in (-1, 1):
        deco(scene, f"{name} Post {side}", (side * 7.2, 2.4, z), (0.45, 4.8, 0.45), STEEL, metallic=0.7,
             roughness=0.3)
        deco(scene, f"{name} Post Neon {side}", (side * 6.95, 2.4, z), (0.04, 4.4, 0.06), DARK, emissive=color,
             intensity=4.0)
    deco(scene, f"{name} Arch", (0, 4.95, z), (14.9, 0.3, 0.45), STEEL, metallic=0.7, roughness=0.3)
    deco(scene, f"{name} Arch Neon", (0, 4.77, z), (14.2, 0.06, 0.06), DARK, emissive=color, intensity=5.0)
    point_light(scene, f"{name} Light", (0, 4.2, z), color, 2.5, 11)


def slalom(scene):
    gate(scene, "Checkpoint 1", 20, CYAN)
    gate(scene, "Checkpoint 2", 40, CYAN)
    # Bollards the route weaves around (the autopilot passes x = 3 at z = 20 and x = -3 at z = 30).
    for i, (x, z) in enumerate(((-1.2, 20), (1.2, 30), (-5.5, 25), (5.5, 35), (-3.4, 13.0))):
        solid(scene, f"Bollard {i}", (x, 0.5, z), (0.6, 1.0, 0.6), STEEL, metallic=0.6, roughness=0.35)
        deco(scene, f"Bollard Cap {i}", (x, 1.04, z), (0.62, 0.08, 0.62), DARK, emissive=AMBER, intensity=4.0)
        point_light(scene, f"Bollard Light {i}", (x, 1.6, z), AMBER, 1.6, 5)


def firing_range(scene):
    # Floor markings around the dummy pad and the firing line.
    deco(scene, "Range Pad", (0, 0.005, 70), (6.0, 0.01, 4.0), (0.05, 0.05, 0.06), metallic=0.6, roughness=0.3)
    for i, (x, z, w, d) in enumerate(((0, 72, 6.1, 0.06), (0, 68, 6.1, 0.06), (3.03, 70, 0.06, 4.0),
                                      (-3.03, 70, 0.06, 4.0))):
        deco(scene, f"Range Pad Edge {i}", (x, 0.012, z), (w, 0.02, d), DARK, emissive=RED, intensity=2.5)
    deco(scene, "Firing Line", (0, 0.008, 54), (10, 0.012, 0.1), DARK, emissive=AMBER, intensity=1.3)
    # Target board raised on two posts: vehicles drive underneath (clearance 2.5 m).
    solid(scene, "Target Board", (0, 4.25, 86), (7, 3.5, 0.6), STEEL, metallic=0.5, roughness=0.4)
    for side in (-1, 1):
        solid(scene, f"Target Post {side}", (side * 3.7, 3.0, 86), (0.4, 6.0, 0.4), STEEL, metallic=0.7, roughness=0.3)
    for i, size in enumerate((3.0, 2.2, 1.4, 0.55)):
        color = RED if i % 2 == 0 else WHITE
        deco(scene, f"Target Ring {i}", (0, 4.25, 85.68 - i * 0.02), (size, size, 0.04), DARK, emissive=color,
             intensity=0.7 + i * 0.25)
    for x in (-6, -3, 3, 6):
        point_light(scene, f"Range Light {x}", (x, 3.8, 66), (1.0, 0.8, 0.7), 1.3, 10)


def laser_gate(scene):
    for side, name in ((-1, "BeamLeft"), (1, "BeamRight")):
        deco(scene, f"Laser Emitter {side}", (side * 6.45, 1.2, 98), (0.5, 2.4, 0.5), STEEL, metallic=0.7,
             roughness=0.3)
        deco(scene, f"Laser Lens {side}", (side * 6.18, 1.0, 98), (0.06, 0.22, 0.22), DARK, emissive=RED,
             intensity=8.0)
        # Beam: emissive, no collider; the game drives its brightness (armed / recharging).
        scene.add(f"AA.Gate.{name}", (side * 3.1, 1.0, 98), (0, 0, 0, 1), (6.2, 0.035, 0.035), components=(
            material(PBR, (0.4, 0.02, 0.05), 0.0, 0.2, RED, 8.0), texture(), model(CUBE)))
        point_light(scene, f"Laser Light {side}", (side * 5.6, 1.4, 98), RED, 2.6, 6)
    deco(scene, "Laser Warning L", (0, 0.008, 96.5), (12, 0.012, 0.12), DARK, emissive=RED, intensity=2.0)
    deco(scene, "Laser Warning R", (0, 0.008, 99.5), (12, 0.012, 0.12), DARK, emissive=RED, intensity=2.0)


def ground_cutter(scene):
    scene.add("AA.Cutter.Strip", (-3.0, 0.012, 110), (0, 0, 0, 1), (2.0, 0.02, 2.0), components=(
        material(PBR, (0.3, 0.12, 0.02), 0.0, 0.3, AMBER, 5.0), texture(), model(CUBE)))
    for i in range(5):
        deco(scene, f"Cutter Chevron {i}", (-3.0, 0.01, 107.6 - i * 0.5), (1.6, 0.01, 0.12), DARK, emissive=AMBER,
             intensity=1.5, rotation=yaw_rotation(0))
    point_light(scene, "Cutter Light", (-3.0, 1.2, 110), AMBER, 2.5, 6)


def finish(scene):
    for side in (-1, 1):
        deco(scene, f"Finish Post {side}", (side * 7.2, 2.6, 125), (0.5, 5.2, 0.5), STEEL, metallic=0.7,
             roughness=0.3)
    for i in range(16):
        color = WHITE if i % 2 == 0 else MAGENTA
        deco(scene, f"Finish Check {i}", (-7.0 + i * 0.94, 5.2, 125), (0.9, 0.45, 0.3), DARK, emissive=color,
             intensity=1.3)
    deco(scene, "Finish Line", (0, 0.008, 125), (16, 0.012, 0.3), DARK, emissive=WHITE, intensity=1.2)
    point_light(scene, "Finish Light", (0, 4.4, 124), (1.0, 0.85, 1.0), 2.6, 12)


def stands(scene):
    """Tiered grandstands outside both barriers: thousands of static, GPU-culled blocks."""
    lights = 0
    for side in (-1, 1):
        tag = "L" if side < 0 else "R"
        accent = MAGENTA if side < 0 else CYAN
        for tier in range(5):
            x = side * (11.0 + tier * 1.5)
            y = 0.35 + tier * 0.75
            deco(scene, f"Stand {tag} Tier {tier}", (x, y * 0.5, 62), (1.5, y, 150), (0.07, 0.075, 0.09),
                 metallic=0.4, roughness=0.6)
            # Seat blocks (6 m sections with aisles). Every entity costs editor/scene time in Debug
            # (~0.15 ms each), so sections rather than single seats keep the arena near 1000 entities.
            for block in range(22):
                z = 1.0 + block * 6.0
                shade = 0.12 + 0.05 * ((block + tier) % 3)
                deco(scene, f"Seats {tag} {tier} {block}", (x, y + 0.16, z), (1.1, 0.32, 5.4),
                     (shade, shade * 1.05, shade * 1.25), metallic=0.3, roughness=0.55)
            deco(scene, f"Stand Neon {tag} {tier}", (x - side * 0.76, y - 0.02, 62), (0.03, 0.05, 150), DARK,
                 emissive=accent, intensity=1.6)
        # Light masts with lamps every 8 m, and stand edge lights every 4 m.
        for i, z in enumerate(range(-4, 132, 8)):
            mx = side * 9.6
            deco(scene, f"Mast {tag} {i}", (mx, 3.5, z), (0.22, 7.0, 0.22), STEEL, metallic=0.7, roughness=0.3)
            deco(scene, f"Mast Lamp {tag} {i}", (mx - side * 0.35, 6.9, z), (0.8, 0.12, 0.35), DARK,
                 emissive=WHITE, intensity=2.0)
            point_light(scene, f"Mast Light {tag} {i}", (mx - side * 1.2, 6.2, z), (0.75, 0.85, 1.0), 1.3, 13)
            lights += 1
        for i, z in enumerate(range(-6, 132, 8)):
            point_light(scene, f"Stand Light {tag} {i}", (side * 10.4, 0.6, z), accent, 1.5, 4.5)
            lights += 1
        # Upper stand glow: rows of small lights along the back of the stands.
        for i, z in enumerate(range(-4, 130, 6)):
            point_light(scene, f"Crowd Light {tag} {i}", (side * 17.2, 4.4, z), VIOLET if i % 2 else accent, 1.2, 4)
            lights += 1
        # Floor lane lights near the barriers.
        for i, z in enumerate(range(-2, 130, 10)):
            point_light(scene, f"Lane Light {tag} {i}", (side * 7.2, 0.25, z), accent, 1.1, 3.5)
            lights += 1
    # Skyline panels beyond the stands: big abstract light boards.
    palette = [CYAN, MAGENTA, AMBER, VIOLET]
    for side in (-1, 1):
        for i in range(7):
            z = 5 + i * 19
            color = palette[(i + (0 if side < 0 else 2)) % len(palette)]
            deco(scene, f"Board {side} {i}", (side * 24.5, 9.0 + (i % 3) * 1.6, z), (0.4, 4.2, 9.0), DARK,
                 emissive=color, intensity=1.4)
            deco(scene, f"Board Frame {side} {i}", (side * 24.8, 9.0 + (i % 3) * 1.6, z), (0.3, 4.8, 9.6), STEEL,
                 metallic=0.6, roughness=0.4)
    return lights


# ---------------------------------------------------------------- runtime pools
def pools(scene):
    # Vehicle bodies: a ColliderComponent without shapes; the game builds the compound shape.
    for i in range(14):
        scene.add(f"AA.Body.{i}", (i * 2.0, -420, 0), components=(
            "      - Component: ColliderComponent\n        isDynamic: false\n        autoMass: true\n        Mass: 1",))
    for i in range(240):
        scene.add(f"AA.Cube.{i}", ((i % 32) * 2.0, -400, 128 + (i // 32) * 2.0), (0, 0, 0, 1), (0.5, 0.5, 0.5),
                  components=(material(PBR, (0.3, 0.32, 0.36), 0.6, 0.4), texture(), model(CUBE)))
    for i in range(40):
        scene.add(f"AA.Ball.{i}", ((i % 32) * 2.0, -400, 896 + (i // 32) * 2.0), (0, 0, 0, 1), (1, 1, 1),
                  components=(material(PBR, (0.05, 0.05, 0.06), 0.0, 0.8), texture(), model(BALL)))
    # Projectiles: elongated emissive pulses (scale z along the flight direction).
    s = 0.12 / BALL_RADIUS
    for i in range(28):
        scene.add(f"AA.Shot.{i}", ((i % 32) * 2.0, -400, 1024 + (i // 32) * 2.0), (0, 0, 0, 1), (s, s, s * 3.2),
                  components=(material(PBR, (1.0, 0.3, 0.35), 0.0, 0.3, (1.0, 0.25, 0.35), 9.0), texture(),
                              model(BALL)))
    effects = (("AA.FxMuzzle.", "Simple_Sprite_BillBoard.efkefc", 6),
               ("AA.FxHit.", "Simple_Turbulence_Particles.efkefc", 8),
               ("AA.FxBoom.", "Simple_Turbulence_Fireworks.efkefc", 6))
    for prefix, file_name, count in effects:
        for i in range(count):
            scene.add(f"{prefix}{i}", (0, -400, 0), components=(
                "      - Component: EffectComponent\n"
                f"        FilePath: Asset/Effect/{file_name}\n        Loop: false\n        Volume: 1\n"
                "        PlayOnStart: false\n        TimeScale: 1\n        MaxPlayTime: 2.5\n"
                "        CullRadius: 4\n        PauseWhenOffscreen: true",))
    for i in range(12):
        scene.add(f"AA.Flash.{i}", (0, -400, 0), components=(
            light(2, color=(0, 0, 0), position=(0, -400, 0), range_=0.1, shadow=False, enable=False),))
    # Build-mode ghost preview (placement and its mirror) and the centre-of-mass marker.
    for i in range(2):
        scene.add(f"AA.Ghost.{i}", (0, -400, 0), (0, 0, 0, 1), (0.53, 0.53, 0.53), components=(
            material(PBR, (0.05, 0.2, 0.08), 0.0, 0.5, (0.2, 1.0, 0.45), 1.4), texture(), model(CUBE)))
        scene.add(f"AA.GhostArrow.{i}", (0, -400, 0), (0, 0, 0, 1), (0.14, 0.14, 0.2), components=(
            material(PBR, (0.2, 1.0, 0.45), 0.0, 0.5, (0.2, 1.0, 0.45), 3.0), texture(), model(CUBE)))
    scene.add("AA.ComMarker", (0, -400, 0), (0, 0, 0, 1), (0.55, 0.55, 0.55), components=(
        material(PBR, (1.0, 0.85, 0.2), 0.0, 0.4, (1.0, 0.8, 0.15), 6.0), texture(), model(BALL)))


# ---------------------------------------------------------------- autopilot scripts
DRIVE_SCRIPT = [
    "{Op: wait, Seconds: 0.5}",
    "{Op: play}",
    "{Op: wait, Seconds: 0.6}",
    "{Op: drive, X: 0, Z: 12, Speed: 10}",
    "{Op: drive, X: 3, Z: 20, Speed: 9}",
    "{Op: drive, X: -3, Z: 30, Speed: 9}",
    "{Op: drive, X: 0, Z: 40, Speed: 10}",
    "{Op: stop, X: 0, Z: 56, Speed: 8}",
    "{Op: camera, X: 5.0, Y: 3.6, Z: 49.5, TX: -1.0, TY: 1.0, TZ: 64.0}",
    "{Op: attack, Target: Bulwark, Cells: [[0, 2, 0], [-1, 2, 0], [1, 2, 0]], Timeout: 12}",
    "{Op: wait, Seconds: 1.0}",
    "{Op: chase}",
    "{Op: drive, X: 5, Z: 62, Speed: 6}",
    "{Op: drive, X: 5, Z: 76, Speed: 9}",
    "{Op: drive, X: 0, Z: 86, Speed: 8}",
    "{Op: drive, X: 0, Z: 101, Speed: 9}",
    "{Op: drive, X: -2.5, Z: 107, Speed: 9}",
    "{Op: drive, X: -2.5, Z: 118, Speed: 9}",
    "{Op: stop, X: -1, Z: 127, Speed: 8}",
    "{Op: camera, X: -5.6, Y: 2.0, Z: 130.4, TX: -1.2, TY: 0.7, TZ: 126.0}",
    "{Op: fire, Seconds: 0.6}",
    "{Op: done}",
]

BUILD_SCRIPT = [
    "{Op: wait, Seconds: 0.5}",
    "{Op: symmetry, On: true}",
    "{Op: select, Part: armor}",
    "{Op: cursor, X: 2, Y: 1, Z: 3}",
    "{Op: place}",
    "{Op: select, Part: frame}",
    "{Op: cursor, X: 0, Y: 5, Z: 0}",
    "{Op: place}",
    "{Op: select, Part: wheel}",
    "{Op: cursor, X: 0, Y: 2, Z: -1}",
    "{Op: rotate, Rot: 0}",
    "{Op: place}",
    "{Op: select, Part: frame}",
    "{Op: cursor, X: -1, Y: 2, Z: 2}",
    "{Op: place}",
    "{Op: select, Part: cannon}",
    "{Op: cursor, X: 0, Y: 2, Z: -1}",
    "{Op: place}",
    "{Op: undo}",
    "{Op: redo}",
    "{Op: cursor, X: 2, Y: 1, Z: 3}",
    "{Op: remove}",
    "{Op: undo}",
    "{Op: cursor, X: 0, Y: 1, Z: 0}",
    "{Op: remove}",
    "{Op: save, Path: Asset/Blueprint/Custom.blueprint.yaml}",
    "{Op: load, Path: Asset/Blueprint/Custom.blueprint.yaml}",
    "{Op: play}",
    "{Op: wait, Seconds: 1.5}",
    "{Op: build}",
    "{Op: select, Part: wheel}",
    "{Op: rotate, Rot: 3}",
    "{Op: cursor, X: -2, Y: 1, Z: 0}",
    "{Op: wait, Seconds: 1.0}",
    "{Op: done}",
]


def game(scene, script=None):
    lines = ["      - Component: AssemblyArenaGame",
             "        playerBlueprint: Asset/Blueprint/Scout.blueprint.yaml",
             "        dummyBlueprint: Asset/Blueprint/Bulwark.blueprint.yaml",
             "        customBlueprint: Asset/Blueprint/Custom.blueprint.yaml",
             f"        garagePosition: {v3(0, 0, 0)}",
             f"        dummyPosition: {v3(0, 0, 70)}",
             "        dummyYawDegrees: 180",
             "        startInBuildMode: true",
             "        debrisLifetime: 20"]
    if script:
        lines.append("        Autopilot:")
        lines += [f"          - {op}" for op in script]
    scene.add("AA.Game", components=("\n".join(lines),))


def build(variant):
    scene = Scene()
    scene.add("AA.Camera", (6.0, 4.3, 5.4), components=(
        camera((0, 0.7, 0), fov=1.0, near=0.1, far=600, post_effects=post_effect_graph()),))
    environment(scene)
    course(scene)
    garage(scene)
    slalom(scene)
    firing_range(scene)
    laser_gate(scene)
    ground_cutter(scene)
    finish(scene)
    stands(scene)
    pools(scene)
    game(scene, {"Main": None, "Drive": DRIVE_SCRIPT, "Build": BUILD_SCRIPT}[variant])
    return scene


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--variant", default="Main", choices=["Main", "Drive", "Build"])
    parser.add_argument("--out", default=None)
    args = parser.parse_args()
    out = args.out or os.path.join(os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", f"{args.variant}.scene")
    scene = build(args.variant)
    path = scene.write(out)
    print(f"wrote {path}: {scene.next_id - 1} entities")


if __name__ == "__main__":
    main()
