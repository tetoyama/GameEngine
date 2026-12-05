"""Generate the NIGHT APEX scene (Asset/Scene/Main.scene).

Usage:  python generate_night_apex.py [--out <path>] [--autopilot] [--laps N] [--trees N]

An original night circuit (about 650 m, a closed Catmull-Rom loop through fixed control points):
a long start straight, a fast left kink, a looping right-hander into a hairpin, an S section and a
long sweeper back onto the straight. The generator writes
  * the road (static box colliders on layer 8 so wheel rays can tell road from grass), edge lines,
    red/white kerbs on the corners, glowing barriers (static colliders) and a checkered control line,
  * 8 checkpoint trigger boxes across the road (Checkpoint 00 = the control line) and a neon gantry
    over each one,
  * about 150 trackside lamps (unshadowed point lights -> clustered lighting) on static lamp posts,
  * trees, a grandstand with a crowd and a far city skyline as static instances (GPU culling),
  * four cars (Car 0 = player) built from primitives under a dynamic chassis collider, a ghost car,
    headlight spots, Effekseer pools, audio channels and the camera,
  * the `NightApexRace` manager with the centre line (`TrackPoints`), which drives everything.
`--autopilot` makes the AI drive the player car (Verification), `--laps` sets the race length.
All placement is fixed (seeded RNG), so the scene is the same every run.
Standard library only; the verifier runs it as `python -I ... --out <path>` when the scene is missing.
"""
import argparse
import math
import os
import random

# ---------------------------------------------------------------- scene writer
# (the same small helper is inlined in every Templates/*/generate_*.py, because a
#  template must stay self-contained when the Hub copies it)


def fmt(value):
    text = f"{value:.4f}".rstrip("0").rstrip(".")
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


def yaw_rotation(radians):
    half = radians / 2
    return (0.0, math.sin(half), 0.0, math.cos(half))


class Scene:
    def __init__(self):
        self.blocks = []
        self.next_id = 1
        self.static_count = 0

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
            if component:
                lines.append(component)
        self.blocks.append("\n".join(lines) + "\n")
        return entity_id

    def write(self, path):
        cap = self.next_id + 256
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
WHITE = "Asset\\Texture\\white.tga"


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


def texture(path=WHITE, uv=1.0):
    return ("      - Component: TextureComponent\n"
            f"        FilePath: {path}\n        UV_Slice_X: {fmt(uv)}\n        UV_Slice_Y: {fmt(uv)}\n"
            "        AnimationNum: 0")


def model(path, blender=False):
    return ("      - Component: ModelRendererComponent\n"
            f"        FilePath: {path}\n        isBlender: {str(blender).lower()}\n        AnimationTime: 0")


STATIC = "      - Component: StaticEntityComponent\n      - Component: CullingComponent"


def sky(scene, tint=(1, 1, 1)):
    scene.add("Sky", scale=(600, 600, 600), components=(
        material(UNLIT, tint, roughness=0, environment=False), texture("Asset\\Texture\\Daylight.png"),
        model("Asset\\Model\\sky.fbx", blender=True),
        "      - Component: EnvironmentMapComponent\n        enabled: true"))


def collider(dynamic=False, shape=0, size=(1, 1, 1), offset=(0, 0, 0), radius=0.5, friction=(0.8, 0.6),
             restitution=0.0, layer=0, trigger=False, mass=None):
    return ("      - Component: ColliderComponent\n"
            f"        isDynamic: {str(dynamic).lower()}\n        autoMass: {'false' if mass else 'true'}\n"
            f"        Mass: {fmt(mass or 1)}\n"
            "        colliders:\n"
            f"          - type: {shape}\n"
            f"            size: [{', '.join(fmt(v) for v in size)}]\n"
            f"            offset: [{', '.join(fmt(v) for v in offset)}]\n"
            "            rotationOffset: [0, 0, 0]\n"
            f"            radius: {fmt(radius)}\n            height: 1\n"
            f"            staticFriction: {fmt(friction[0])}\n            dynamicFriction: {fmt(friction[1])}\n"
            f"            restitution: {fmt(restitution)}\n"
            f"            collisionLayer: {layer}\n"
            "            lockRotX: false\n            lockRotY: false\n            lockRotZ: false\n"
            f"            isTrigger: {str(trigger).lower()}\n"
            '            boneName: ""')


def script(name, fields=None, raw=None):
    lines = [f"      - Component: {name}"]
    for key, value in (fields or {}).items():
        lines.append(f"        {key}: {value}")
    if raw:
        lines.append(raw)
    return "\n".join(lines)


def box(scene, name, position, size, color=(0.8, 0.8, 0.8), rotation=(0, 0, 0, 1), metallic=0.0, roughness=0.8,
        emissive=(0, 0, 0), emissive_intensity=0.0, shader=PBR, static=False, parent=0, extra=(),
        texture_path=WHITE, uv=1.0):
    """cube.obj is a unit cube (-0.5..0.5), so scale == size."""
    if static:
        scene.static_count += 1
    return scene.add(name, position, rotation, size, parent=parent, components=(
        STATIC if static else None,
        material(shader, color, metallic, roughness, emissive, emissive_intensity,
                 diffuse_texture=texture_path != WHITE),
        texture(texture_path, uv), model("Asset\\Model\\cube.obj")) + tuple(extra))


BALL_RADIUS = 0.2


def ball(scene, name, position, scale, color, parent=0, emissive=(0, 0, 0), emissive_intensity=0.0, roughness=0.5,
         metallic=0.0, rotation=(0, 0, 0, 1)):
    return scene.add(name, position, rotation, scale, parent=parent, components=(
        material(PBR, color, metallic, roughness, emissive, emissive_intensity),
        texture(), model("Asset\\Model\\ball.fbx")))


def audio_channel(scene, name, path="", loop=False, volume=1.0):
    return scene.add(name, components=(
        "      - Component: AudioComponent\n"
        f"        FilePath: {path}\n        Loop: {str(loop).lower()}\n        Volume: {fmt(volume)}\n"
        "        Pitch: 1\n        PlayOnStart: false",))


def effect_entity(scene, name, file_name, position=(0, -200, 0), scale=1.0, loop=False, play=False):
    return scene.add(name, position, (0, 0, 0, 1), (scale, scale, scale), components=(
        "      - Component: EffectComponent\n"
        f"        FilePath: Asset/Effect/{file_name}\n        Loop: {str(loop).lower()}\n        Volume: 1\n"
        f"        PlayOnStart: {str(play).lower()}\n        TimeScale: 1\n        MaxPlayTime: 0\n"
        "        CullRadius: 30\n        PauseWhenOffscreen: false",))


# ---------------------------------------------------------------- post effects
# Same graph writer as Templates/PostEffects (nodes in chain order; "in" = the previous stage's result).
VS = "Asset/Shader/PostEffectVS.cso"
EFFECTS = {
    # name: (pixel shader, Param, resolution scale, number of inputs)
    "SSAO": ("SSAO", (0.6, 0.03, 1.6, 0), 0.5, 1),
    "AOBlur": ("Blur", (1.5, 0, 0, 0), 0.5, 1),
    "AOComposite": ("SSAOComposite", (0, 0, 0, 0), 1.0, 2),
    "BrightPass": ("BrightPass", (0.85, 0.45, 0, 0), 0.25, 1),
    "BloomBlur": ("Blur", (2.0, 0, 0, 0), 0.25, 1),
    "Bloom": ("CompositeBloom", (0.32, 0, 0, 0), 1.0, 2),
}
GROUPS = {
    "SSAO": [("SSAO", ["in"]), ("AOBlur", ["SSAO"]), ("AOComposite", ["in", "AOBlur"])],
    "Bloom": [("BrightPass", ["in"]), ("BloomBlur", ["BrightPass"]), ("Bloom", ["in", "BloomBlur"])],
}


def post_effect_graph(groups):
    nodes, links = [], []
    pin = [1]

    def new_pin():
        pin[0] += 1
        return pin[0]

    output_pin = new_pin()
    previous = -1                      # screen input
    for group in groups:
        local = {}
        last = previous
        for name, sources in GROUPS[group]:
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

    if not nodes:
        return ""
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


# ---------------------------------------------------------------- track
CONTROL_POINTS = [(-10, 0), (45, 0), (105, 0), (140, 10), (158, 38), (150, 70), (122, 84), (96, 74), (82, 54),
                  (62, 44), (42, 52), (30, 74), (4, 92), (-34, 96), (-70, 86), (-92, 62), (-96, 30), (-80, 8),
                  (-48, -1)]
STEP = 2.5           # centre-line sample spacing (m)
ROAD_WIDTH = 14.0
BARRIER_OFFSET = ROAD_WIDTH / 2 + 3.0
CHECKPOINTS = 8


def catmull_rom(p0, p1, p2, p3, t, alpha=0.5):
    def tj(ti, a, b):
        return ti + max(math.dist(a, b), 1e-6) ** alpha
    t0 = 0.0
    t1 = tj(t0, p0, p1)
    t2 = tj(t1, p1, p2)
    t3 = tj(t2, p2, p3)
    tt = t1 + (t2 - t1) * t

    def lerp(a, b, ta, tb):
        return tuple(((tb - tt) / (tb - ta)) * a[i] + ((tt - ta) / (tb - ta)) * b[i] for i in range(2))
    a1, a2, a3 = lerp(p0, p1, t0, t1), lerp(p1, p2, t1, t2), lerp(p2, p3, t2, t3)
    b1, b2 = lerp(a1, a2, t0, t2), lerp(a2, a3, t1, t3)
    return lerp(b1, b2, t1, t2)


def centre_line():
    cps = CONTROL_POINTS
    n = len(cps)
    dense = []
    for i in range(n):
        for k in range(200):
            dense.append(catmull_rom(cps[i - 1], cps[i], cps[(i + 1) % n], cps[(i + 2) % n], k / 200))
    seg = [math.dist(dense[i], dense[(i + 1) % len(dense)]) for i in range(len(dense))]
    total = sum(seg)
    count = int(total // STEP)
    step = total / count
    cum = [0.0]
    for s in seg:
        cum.append(cum[-1] + s)
    points, j = [], 0
    for k in range(count):
        t = k * step
        while cum[j + 1] < t:
            j += 1
        f = (t - cum[j]) / seg[j]
        a, b = dense[j], dense[(j + 1) % len(dense)]
        points.append((a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f))
    return points, total


def frames(points):
    """Per point: unit tangent (x, z) and right normal (x, z) (LH: right of +z is +x)."""
    n = len(points)
    out = []
    for i in range(n):
        a, b = points[i - 1], points[(i + 1) % n]
        tx, tz = b[0] - a[0], b[1] - a[1]
        length = math.hypot(tx, tz)
        tx, tz = tx / length, tz / length
        out.append(((tx, tz), (tz, -tx)))
    return out


def curvature(points, i, span=3):
    n = len(points)
    a, b, c = points[i - span], points[i], points[(i + span) % n]
    h1 = math.atan2(b[1] - a[1], b[0] - a[0])
    h2 = math.atan2(c[1] - b[1], c[0] - b[0])
    d = (h2 - h1 + math.pi) % (2 * math.pi) - math.pi
    return d / (span * STEP)


def segment_box(scene, name, a, b, y, height, width, color, overlap=0.6, **kwargs):
    """A box from a to b (x, z) with its top at y + height / 2."""
    dx, dz = b[0] - a[0], b[1] - a[1]
    length = math.hypot(dx, dz) + overlap
    yaw = math.atan2(dx, dz)
    mid = ((a[0] + b[0]) / 2, y, (a[1] + b[1]) / 2)
    return box(scene, name, mid, (width, height, length), color, rotation=yaw_rotation(yaw), **kwargs)


def offset(point, frame, d):
    return (point[0] + frame[1][0] * d, point[1] + frame[1][1] * d)


# ---------------------------------------------------------------- cars
CAR_COLORS = [(0.86, 0.05, 0.08), (0.05, 0.62, 0.85), (0.95, 0.62, 0.05), (0.55, 0.18, 0.9)]
CAR_GLOW = [(1.0, 0.15, 0.2), (0.1, 0.9, 1.0), (1.0, 0.7, 0.1), (0.75, 0.3, 1.0)]


def car_parts(scene, root, name, color, glow, ghost=False):
    body = color
    glass = (0.03, 0.04, 0.06)
    dark = (0.035, 0.035, 0.04)
    ems = 0.0
    if ghost:
        body, glass, dark, ems = (0.05, 0.25, 0.3), (0.05, 0.25, 0.3), (0.05, 0.25, 0.3), 1.6

    def part(label, pos, size, col, metallic=0.5, roughness=0.3, emissive=None, intensity=0.0):
        e = emissive if emissive else ((0.2, 0.9, 1.0) if ghost else (0, 0, 0))
        k = intensity if emissive else ems
        return box(scene, f"{name} {label}", pos, size, col, metallic=metallic, roughness=roughness,
                   emissive=e, emissive_intensity=k, parent=root)
    part("Body", (0, -0.12, 0), (1.96, 0.40, 4.3), body, 0.55, 0.28)
    part("Nose", (0, -0.18, 2.35), (1.7, 0.22, 0.5), body, 0.55, 0.28)
    part("Cabin", (0, 0.26, -0.35), (1.36, 0.36, 1.75), glass, 0.7, 0.12)
    part("Stripe", (0, 0.085, 1.15), (0.42, 0.02, 2.0), (0.95, 0.95, 0.95) if not ghost else body, 0.2, 0.4)
    part("Wing", (0, 0.56, -1.98), (2.02, 0.07, 0.46), dark, 0.3, 0.5)
    part("Strut L", (-0.6, 0.3, -1.98), (0.08, 0.42, 0.2), dark, 0.3, 0.5)
    part("Strut R", (0.6, 0.3, -1.98), (0.08, 0.42, 0.2), dark, 0.3, 0.5)
    part("Headlamp L", (-0.62, -0.03, 2.17), (0.5, 0.12, 0.06), (1, 1, 1), 0, 0.2, (1.0, 0.95, 0.85), 7.0)
    part("Headlamp R", (0.62, -0.03, 2.17), (0.5, 0.12, 0.06), (1, 1, 1), 0, 0.2, (1.0, 0.95, 0.85), 7.0)
    part("Tail L", (-0.6, 0.02, -2.17), (0.62, 0.1, 0.06), (0.4, 0, 0), 0, 0.3, (1.0, 0.05, 0.03), 6.0)
    part("Tail R", (0.6, 0.02, -2.17), (0.62, 0.1, 0.06), (0.4, 0, 0), 0, 0.3, (1.0, 0.05, 0.03), 6.0)
    part("Glow L", (-0.99, -0.33, 0), (0.05, 0.05, 3.5), glow, 0, 0.3, glow, 4.0)
    part("Glow R", (0.99, -0.33, 0), (0.05, 0.05, 3.5), glow, 0, 0.3, glow, 4.0)
    wheel_scale = (0.26 / BALL_RADIUS, 0.34 / BALL_RADIUS, 0.34 / BALL_RADIUS)
    for label, x, z in (("FL", -0.93, 1.38), ("FR", 0.93, 1.38), ("RL", -0.93, -1.38), ("RR", 0.93, -1.38)):
        ball(scene, f"{name} Wheel {label}", (x, -0.37, z), wheel_scale,
             dark if not ghost else body, parent=root, roughness=0.8,
             emissive=(0.2, 0.9, 1.0) if ghost else (0, 0, 0), emissive_intensity=ems)


def car(scene, index, position, yaw, driver, skill, lane):
    name = f"Car {index}"
    root = scene.add(name, position, yaw_rotation(yaw), (1, 1, 1), components=(
        collider(dynamic=True, size=(1.9, 0.7, 4.2), friction=(0.05, 0.05), restitution=0.15),
        script("NightApexCar", {"Driver": driver, "Skill": fmt(skill), "Lane": fmt(lane)})))
    car_parts(scene, root, name, CAR_COLORS[index], CAR_GLOW[index])
    # headlight spot + tail glow (positions are driven by NightApexRace every frame)
    scene.add(f"{name} Headlight", (position[0], 1.0, position[2]), components=(
        light(3, color=(2.6, 2.4, 2.0), position=(position[0], 1.0, position[2]), direction=(0, -0.15, 1),
              range_=42, inner=14, outer=30, shadow=False),))
    scene.add(f"{name} Tail Light", (position[0], 0.6, position[2]), components=(
        light(2, color=tuple(c * 1.5 for c in CAR_GLOW[index]), position=(position[0], 0.6, position[2]),
              range_=6, shadow=False),))
    return root


# ---------------------------------------------------------------- build
def build(args):
    rng = random.Random(4049)
    scene = Scene()
    points, length = centre_line()
    frs = frames(points)
    n = len(points)

    # camera (driven by NightApexRace)
    scene.add("Camera", (-40, 6, -14), components=(camera((-20, 1, 0), fov=1.05, far=900, post_effects=post_effect_graph(["Bloom"])),))
    moon_dir = (-0.35, -0.75, 0.55)
    scene.add("Moon (CSM)", (0, 60, 0), look_rotation(*moon_dir), components=(
        light(4, color=(0.22, 0.27, 0.42), ambient=(0.045, 0.05, 0.08), direction=moon_dir, range_=600, bias=0.002,
              csm={"CascadeCount": 3}),))
    sky(scene, tint=(0.05, 0.06, 0.13))

    # ground (grass, layer 0) and road (layer 8)
    box(scene, "Ground", (30, -0.52, 45), (700, 1.0, 600), (0.06, 0.12, 0.06), roughness=1.0,
        texture_path="Asset\\Texture\\grass.jpg", uv=0.02, extra=(collider(),))
    road = (0.075, 0.078, 0.09)
    for i in range(n):
        a, b = points[i], points[(i + 1) % n]
        segment_box(scene, f"Road {i:03d}", a, b, -0.15, 0.3, ROAD_WIDTH, road, overlap=0.9,
                    metallic=0.15, roughness=0.42, extra=(collider(layer=8, friction=(0.9, 0.8)),))

    # edge lines, kerbs on corners, barriers with a glowing top strip
    for i in range(0, n):
        j = (i + 1) % n
        k = abs(curvature(points, i))
        for side in (-1, 1):
            if i % 2 == 0:
                j2 = (i + 2) % n
                a = offset(points[i], frs[i], side * (ROAD_WIDTH / 2 - 0.35))
                b = offset(points[j2], frs[j2], side * (ROAD_WIDTH / 2 - 0.35))
                segment_box(scene, "Edge Line", a, b, 0.006, 0.02, 0.25, (0.8, 0.8, 0.82), overlap=0.15,
                            roughness=0.6, static=True)
            if k > 1 / 70.0:
                a = offset(points[i], frs[i], side * (ROAD_WIDTH / 2 + 0.6))
                b = offset(points[j], frs[j], side * (ROAD_WIDTH / 2 + 0.6))
                red = (i // 1) % 2 == 0
                segment_box(scene, "Kerb Red" if red else "Kerb White", a, b, 0.02, 0.08, 1.2,
                            (0.75, 0.06, 0.05) if red else (0.85, 0.85, 0.85), overlap=0.0, roughness=0.55,
                            static=True)
    for i in range(0, n, 2):
        j = (i + 2) % n
        for side in (-1, 1):
            a = offset(points[i], frs[i], side * BARRIER_OFFSET)
            b = offset(points[j], frs[j], side * BARRIER_OFFSET)
            segment_box(scene, f"Barrier {i:03d} {'L' if side < 0 else 'R'}", a, b, 0.45, 0.9, 0.8,
                        (0.55, 0.56, 0.6), overlap=0.9, roughness=0.7,
                        extra=(collider(friction=(0.05, 0.05), restitution=0.2),))
            glow = (0.1, 0.85, 1.0) if side > 0 else (1.0, 0.18, 0.55)
            segment_box(scene, "Barrier Strip", a, b, 0.93, 0.06, 0.84, glow, overlap=0.9,
                        emissive=glow, emissive_intensity=3.0, static=True)

    # control line (checkered) and the dashed centre line on straights
    p0, f0 = points[0], frs[0]
    yaw0 = math.atan2(f0[0][0], f0[0][1])
    cells = 14
    for row in range(2):
        for col in range(cells):
            d = -ROAD_WIDTH / 2 + (col + 0.5) * ROAD_WIDTH / cells
            c = offset(p0, f0, d)
            along = (row - 0.5) * 1.0
            pos = (c[0] + f0[0][0] * along, 0.012, c[1] + f0[0][1] * along)
            white = (row + col) % 2 == 0
            box(scene, "Control Line", pos, (ROAD_WIDTH / cells, 0.02, 1.0),
                (0.9, 0.9, 0.9) if white else (0.02, 0.02, 0.02), rotation=yaw_rotation(yaw0), roughness=0.5,
                static=True)
    for i in range(0, n, 4):
        if abs(curvature(points, i)) < 1 / 120.0:
            j = (i + 1) % n
            segment_box(scene, "Centre Dash", points[i], points[j], 0.006, 0.02, 0.22, (0.75, 0.7, 0.3),
                        overlap=0.0, roughness=0.6, static=True)

    # checkpoints (triggers) + neon gantries
    gantry_colors = [(1.0, 0.2, 0.55), (0.1, 0.85, 1.0), (0.6, 0.3, 1.0), (1.0, 0.55, 0.1)]
    lights = 0
    for c in range(CHECKPOINTS):
        i = (c * n) // CHECKPOINTS
        p, f = points[i], frs[i]
        yaw = math.atan2(f[0][0], f[0][1])
        scene.add(f"Checkpoint {c:02d}", (p[0], 2.0, p[1]), yaw_rotation(yaw), (ROAD_WIDTH + 6, 4.0, 2.0),
                  components=(collider(trigger=True, layer=8),))
        color = (1.0, 1.0, 1.0) if c == 0 else gantry_colors[c % len(gantry_colors)]
        for side in (-1, 1):
            q = offset(p, f, side * (BARRIER_OFFSET + 0.9))
            box(scene, "Gantry Pillar", (q[0], 3.6, q[1]), (0.7, 7.2, 0.7), (0.15, 0.15, 0.18),
                rotation=yaw_rotation(yaw), metallic=0.6, roughness=0.4, static=True)
        box(scene, "Gantry Beam", (p[0], 7.0, p[1]), (2 * BARRIER_OFFSET + 2.5, 0.8, 0.8), (0.12, 0.12, 0.14),
            rotation=yaw_rotation(yaw), metallic=0.6, roughness=0.4, static=True)
        box(scene, f"Gantry Neon {c}", (p[0], 6.45, p[1]), (2 * BARRIER_OFFSET + 1.5, 0.18, 0.86), color,
            rotation=yaw_rotation(yaw), emissive=color, emissive_intensity=5.0, static=True)
        for side in (-1, 1):
            q = offset(p, f, side * ROAD_WIDTH * 0.3)
            scene.add("Gantry Light", (q[0], 6.0, q[1]), components=(
                light(2, color=tuple(v * 2.2 for v in color), position=(q[0], 6.0, q[1]), range_=18, shadow=False),))
            lights += 1

    # trackside lamps: every 4th point on both sides, sodium warm with a few cool ones
    for i in range(2, n, 4):
        for side in (-1, 1):
            if (i // 4) % 2 == (0 if side < 0 else 1):
                pass
            p, f = points[i], frs[i]
            q = offset(p, f, side * (BARRIER_OFFSET + 1.4))
            head = offset(p, f, side * (BARRIER_OFFSET - 0.4))
            yaw = math.atan2(f[0][0], f[0][1])
            box(scene, "Lamp Pole", (q[0], 3.2, q[1]), (0.18, 6.4, 0.18), (0.2, 0.2, 0.22), metallic=0.7,
                roughness=0.4, static=True)
            box(scene, "Lamp Arm", ((q[0] + head[0]) / 2, 6.35, (q[1] + head[1]) / 2), (0.12, 0.12, 2.0),
                (0.2, 0.2, 0.22), rotation=yaw_rotation(yaw + math.pi / 2), metallic=0.7, roughness=0.4, static=True)
            cool = (i // 4) % 5 == 0
            col = (0.75, 0.88, 1.0) if cool else (1.0, 0.68, 0.32)
            box(scene, "Lamp Head Cool" if cool else "Lamp Head Warm", (head[0], 6.25, head[1]), (0.55, 0.14, 0.9),
                col, rotation=yaw_rotation(yaw), emissive=col, emissive_intensity=6.0, static=True)
            scene.add("Lamp Light", (head[0], 5.6, head[1]), components=(
                light(2, color=tuple(v * 2.4 for v in col), position=(head[0], 5.6, head[1]), range_=17,
                      shadow=False),))
            lights += 1

    # grandstand + crowd outside the start straight (right side, -z)
    stand_points = range(n - 10, n + 14, 2)
    for idx in stand_points:
        i = idx % n
        p, f = points[i], frs[i]
        yaw = math.atan2(f[0][0], f[0][1])
        for row in range(6):
            d = BARRIER_OFFSET + 6 + row * 1.6
            q = offset(p, f, d)
            box(scene, "Stand Step", (q[0], 0.5 + row * 0.7, q[1]), (1.6, 1.0 + row * 1.4, 5.2), (0.18, 0.19, 0.22),
                rotation=yaw_rotation(yaw), roughness=0.85, static=True)
            for seat in range(-2, 3):
                along = seat * 1.0
                s = (q[0] + f[0][0] * along, q[1] + f[0][1] * along)
                tone = rng.choice([(0.8, 0.2, 0.2), (0.2, 0.4, 0.85), (0.9, 0.8, 0.3), (0.85, 0.85, 0.85),
                                   (0.25, 0.7, 0.35)])
                box(scene, "Crowd", (s[0], 1.25 + row * 1.4, s[1]), (0.42, 0.55, 0.36), tone, roughness=0.8,
                    static=True)
    for k, idx in enumerate((n - 8, n + 10)):
        i = idx % n
        q = offset(points[i], frs[i], BARRIER_OFFSET + 18)
        box(scene, "Flood Tower", (q[0], 9, q[1]), (0.8, 18, 0.8), (0.2, 0.2, 0.22), metallic=0.6, static=True)
        box(scene, "Flood Head", (q[0], 18.2, q[1]), (3.5, 1.2, 0.6), (1, 1, 1), emissive=(1, 0.95, 0.85),
            emissive_intensity=8.0, static=True)
        scene.add("Flood Light", (q[0], 16, q[1]), components=(
            light(2, color=(3.0, 2.9, 2.6), position=(q[0], 16, q[1]), range_=40, shadow=False),))
        lights += 1

    # trees outside the barriers (GPU-culled static instances)
    def distance_to_track(x, z):
        return min(math.hypot(x - p[0], z - p[1]) for p in points[::3])
    placed = 0
    attempts = 0
    while placed < args.trees and attempts < args.trees * 20:
        attempts += 1
        x = rng.uniform(-180, 250)
        z = rng.uniform(-110, 200)
        d = distance_to_track(x, z)
        if d < BARRIER_OFFSET + 7 or (-60 < x < 40 and -45 < z < -10):
            continue
        s = rng.uniform(0.16, 0.3)
        scene.static_count += 1
        scene.add("Tree", (x, -0.05, z), yaw_rotation(rng.uniform(0, math.tau)), (s, s * rng.uniform(0.9, 1.3), s),
                  components=(STATIC, material(PBR, (0.05, 0.14, 0.07), 0, 0.85), texture(),
                              model("Asset\\Model\\Lowpoly_tree_sample.obj")))
        placed += 1

    # far city skyline with lit windows
    for k in range(args.skyline):
        angle = k / args.skyline * math.tau + rng.uniform(-0.01, 0.01)
        r = rng.uniform(300, 380)
        x, z = 30 + math.cos(angle) * r, 45 + math.sin(angle) * r * 0.9
        h = rng.uniform(18, 80)
        w = rng.uniform(10, 22)
        tone = rng.choice([(0.05, 0.06, 0.09), (0.07, 0.07, 0.1), (0.04, 0.05, 0.07)])
        box(scene, "Skyline", (x, h / 2, z), (w, h, w * rng.uniform(0.6, 1.2)), tone, rotation=yaw_rotation(angle),
            roughness=0.9, static=True)
        win = rng.choice([(1.0, 0.75, 0.4), (0.5, 0.75, 1.0), (1.0, 0.3, 0.6)])
        box(scene, "Skyline Lights", (x, h * rng.uniform(0.3, 0.85), z), (w * 1.02, h * 0.08, w * 0.4), win,
            rotation=yaw_rotation(angle), emissive=win, emissive_intensity=2.5, static=True)

    # cars on the grid behind the control line, staggered: player starts last
    grid = []
    for slot in range(4):
        back = 10.0 + slot * 7.0
        side = -3.2 if slot % 2 == 0 else 3.2
        i = (-int(back / STEP)) % n
        p, f = points[i], frs[i]
        q = offset(p, f, side)
        grid.append(((q[0], 0.75, q[1]), math.atan2(f[0][0], f[0][1])))
    order = [3, 0, 1, 2]  # Car 0 (player) takes the last slot, rivals ahead
    skills = [1.0, 0.95, 0.97, 0.93]
    lanes = [0.0, -2.2, 2.4, 0.6]
    for car_index, slot in enumerate(order):
        pos, yaw = grid[slot]
        driver = "player" if car_index == 0 else "ai"
        car(scene, car_index, pos, yaw, driver, skills[car_index], lanes[car_index])
    lights += 8

    # ghost car (no collider; NightApexRace poses it)
    ghost = scene.add("Ghost", (0, -50, 0), components=())
    car_parts(scene, ghost, "Ghost", (0.05, 0.25, 0.3), (0.2, 0.9, 1.0), ghost=True)

    # Effekseer pools and audio channels
    for k in range(4):
        effect_entity(scene, f"Fx Spark {k:02d}", "Simple_Turbulence_Particles.efkefc", scale=0.4)
    for k in range(2):
        effect_entity(scene, f"Fx Boost {k:02d}", "Simple_Ring_Shape1.efkefc", scale=0.6)
    for k in range(3):
        effect_entity(scene, f"Fx Firework {k:02d}", "Simple_Turbulence_Fireworks.efkefc", scale=1.4)
    for k in range(6):
        audio_channel(scene, f"Sfx {k:02d}")
    audio_channel(scene, "Engine Loop")
    audio_channel(scene, "Screech Loop")
    audio_channel(scene, "Music", "Asset/Audio/BGM.wav")

    # manager with the centre line
    track = "        TrackPoints:\n" + "\n".join(f"          - [{fmt(p[0])}, {fmt(p[1])}]" for p in points)
    scene.add("Race Manager", components=(script("NightApexRace", {
        "Laps": args.laps, "Autopilot": str(args.autopilot).lower(), "TrackWidth": fmt(ROAD_WIDTH),
        "Checkpoints": CHECKPOINTS}, track),))
    print(f"track {length:.1f} m, {n} points, {lights} lights, {scene.static_count} static instances")
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    parser.add_argument("--autopilot", action="store_true", help="the AI drives the player car (Verification)")
    parser.add_argument("--laps", type=int, default=3)
    parser.add_argument("--trees", type=int, default=520)
    parser.add_argument("--skyline", type=int, default=140)
    args = parser.parse_args()
    scene = build(args)
    path = scene.write(args.out)
    print(f"Wrote {path}: {scene.next_id - 1} entities")


if __name__ == "__main__":
    main()
