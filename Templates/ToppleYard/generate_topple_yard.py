"""Generate the TOPPLE YARD scene (Asset/Scene/Main.scene).

Usage:  python generate_topple_yard.py [--out <path>] [--autopilot] [--city N] [--shots N]

A quarry at dusk:
  * 12 towers of cross-stacked bricks (4 per layer), two brick walls and two cube pyramids: about 2100
    dynamic rigid bodies in total,
  * a cannon on a platform (ToppleYardGame aims it), 12 heavy cannon balls (`ToppleBall` script) parked on a
    hidden shelf, aim-preview dots, `Target NN` markers (autopilot aim points),
  * quarry cliffs and a city ring of a few thousand static instances (GPU culling),
  * a low warm sun (CSM), a few warm lamps, SSAO + bloom, Effekseer pools, audio channels and the
    `ToppleYardGame` manager.
`--autopilot` fires a fixed plan (Verification); `--city` sets the number of city buildings.
All placement is fixed (seeded RNG). Standard library only; run as `python -I ... --out <path>`.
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
        f"        FilePath: {path or chr(34) * 2}\n        Loop: {str(loop).lower()}\n        Volume: {fmt(volume)}\n"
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



# ---------------------------------------------------------------- topple yard
WOOD = [(0.62, 0.42, 0.24), (0.7, 0.5, 0.3), (0.55, 0.36, 0.2), (0.75, 0.58, 0.36)]
BRICK = [(0.55, 0.2, 0.14), (0.62, 0.26, 0.17), (0.5, 0.18, 0.13)]
STONE = [(0.55, 0.55, 0.52), (0.62, 0.6, 0.56), (0.48, 0.48, 0.46)]


def block(scene, counter, position, size, color, rotation=(0, 0, 0, 1)):
    name = f"Block {counter[0]:04d}"
    counter[0] += 1
    return box(scene, name, position, size, color, rotation=rotation, roughness=0.75,
               extra=(collider(dynamic=True, friction=(0.75, 0.65)),))


def tower(scene, counter, x, z, layers, rng):
    """Cross-stacked beams, 2 per layer, alternate layers turned 90 degrees (large pieces keep the count low)."""
    length, height, width = 2.4, 0.9, 1.2
    tone = rng.randrange(len(WOOD))
    for layer in range(layers):
        y = height / 2 + layer * (height + 0.002)
        turned = layer % 2 == 1
        c = WOOD[(tone + layer // 2) % len(WOOD)]
        for k in range(2):
            off = -0.6 + k * width
            if turned:
                block(scene, counter, (x + off, y, z), (width - 0.02, height, length), c)
            else:
                block(scene, counter, (x, y, z + off), (length, height, width - 0.02), c)
    return layers * (height + 0.002)


def wall(scene, counter, x0, x1, z, rows, rng):
    """Running-bond brick wall between x0 and x1."""
    length, height, depth = 2.4, 1.2, 0.9
    count = int(round((x1 - x0) / length))
    for row in range(rows):
        y = height / 2 + row * (height + 0.002)
        shift = (length / 2) if row % 2 else 0.0
        for k in range(count):
            x = x0 + length / 2 + k * length + shift
            if x + length / 2 > x1 + 0.01:
                continue
            block(scene, counter, (x, y, z), (length - 0.01, height, depth), BRICK[rng.randrange(len(BRICK))])
    return rows * (height + 0.002)


def pyramid(scene, counter, x, z, base, rng):
    size = 1.4
    for level in range(base):
        n = base - level
        y = size / 2 + level * (size + 0.002)
        for i in range(n):
            for j in range(n):
                px = x + (i - (n - 1) / 2) * (size + 0.01)
                pz = z + (j - (n - 1) / 2) * (size + 0.01)
                block(scene, counter, (px, y, pz), (size, size, size), STONE[rng.randrange(len(STONE))])
    return base * size


def build(args):
    rng = random.Random(1107)
    scene = Scene()

    scene.add("Camera", (0, 30, -40), components=(
        camera((0, 6, 48), fov=0.85, far=900, post_effects=post_effect_graph(["SSAO", "Bloom"])),))
    sun = (-0.62, -0.32, 0.72)
    scene.add("Sun (CSM)", (0, 80, 0), look_rotation(*sun), components=(
        light(4, color=(1.25, 0.78, 0.45), ambient=(0.2, 0.16, 0.18), direction=sun, range_=320, bias=0.0015,
              csm={"CascadeCount": 3}),))
    sky(scene, tint=(1.0, 0.62, 0.45))

    box(scene, "Ground", (0, -0.5, 40), (420, 1.0, 420), (0.46, 0.38, 0.3), roughness=0.95, static=True,
        extra=(collider(friction=(0.8, 0.7)),))

    # quarry cliffs (static) around the yard
    for k in range(40):
        a = k / 40 * math.tau
        r = rng.uniform(92, 110)
        x, z = math.cos(a) * r, 40 + math.sin(a) * r
        h = rng.uniform(10, 28)
        c = rng.choice([(0.5, 0.4, 0.32), (0.56, 0.45, 0.35), (0.44, 0.35, 0.28)])
        box(scene, "Cliff", (x, h / 2 - 1, z), (rng.uniform(22, 36), h, rng.uniform(10, 18)), c,
            rotation=yaw_rotation(-a + rng.uniform(-0.3, 0.3)), roughness=1.0, static=True)
    # scattered rubble and crates (static)
    for k in range(80):
        x, z = rng.uniform(-70, 70), rng.uniform(-30, 100)
        if abs(x) < 34 and 20 < z < 84:
            continue
        if abs(x) < 8 and z < 0:
            continue
        s = rng.uniform(0.5, 2.2)
        c = rng.choice(STONE + WOOD[:2])
        box(scene, "Rubble", (x, s / 2 - 0.05, z), (s, s * rng.uniform(0.5, 1.0), s * rng.uniform(0.7, 1.3)), c,
            rotation=yaw_rotation(rng.uniform(0, math.tau)), roughness=0.9, static=True)

    # city ring (static instances, GPU culled)
    for k in range(args.city):
        a = rng.uniform(0, math.tau)
        r = rng.uniform(140, 300)
        x, z = math.cos(a) * r, 40 + math.sin(a) * r
        w = rng.uniform(8, 20)
        h = rng.uniform(12, 70)
        tone = rng.choice([(0.32, 0.3, 0.33), (0.4, 0.36, 0.36), (0.26, 0.26, 0.3), (0.45, 0.4, 0.36)])
        rot = yaw_rotation(-a)
        box(scene, "Building", (x, h / 2, z), (w, h, w * rng.uniform(0.7, 1.3)), tone, rotation=rot, roughness=0.85,
            static=True)
        glow = rng.choice([(1.0, 0.75, 0.45), (1.0, 0.85, 0.6), (0.7, 0.8, 1.0)])
        box(scene, "Windows", (x, h * rng.uniform(0.35, 0.8), z), (w * 1.02, h * 0.1, w * 0.5), glow, rotation=rot,
            emissive=glow, emissive_intensity=1.4, static=True)

    # cannon platform
    pivot = (0, 2.4, -6)
    box(scene, "Platform", (0, 0.6, -6), (8, 1.2, 8), (0.3, 0.3, 0.32), metallic=0.3, roughness=0.6, static=True,
        extra=(collider(),))
    scene.add("Cannon Pivot", pivot)
    box(scene, "Cannon Turret", (0, 1.7, -6), (2.4, 1.0, 2.4), (0.18, 0.2, 0.22), metallic=0.8, roughness=0.35)
    box(scene, "Cannon Barrel", (0, 2.4, -4.4), (0.75, 0.75, 3.2), (0.08, 0.08, 0.09), metallic=0.9, roughness=0.3)
    for k, (x, z) in enumerate([(-3.6, -9.6), (3.6, -9.6), (-3.6, -2.4), (3.6, -2.4)]):
        box(scene, "Lamp Post", (x, 2.4, z), (0.2, 2.4, 0.2), (0.15, 0.15, 0.15), metallic=0.6, static=True)
        box(scene, "Lamp", (x, 3.7, z), (0.45, 0.3, 0.45), (1.0, 0.8, 0.5), emissive=(1.0, 0.75, 0.4),
            emissive_intensity=3.0, static=True)
        scene.add(f"Lamp Light {k}", (x, 3.6, z), components=(
            light(2, color=(1.0, 0.7, 0.4), position=(x, 3.6, z), range_=9, shadow=False),))

    # structures (dynamic bricks) and autopilot targets, in firing order
    counter = [0]
    targets = []
    row1 = [(-18, 32), (-6, 32), (6, 32), (18, 32)]
    for x, z in row1:
        h = tower(scene, counter, x, z, 10, rng)
        targets.append(((x, h * 0.32, z - 0.6), h))
    for x0, x1 in ((-15, -3), (3, 15)):
        h = wall(scene, counter, x0, x1, 44, 6, rng)
        targets.append((((x0 + x1) / 2, h * 0.45, 44), h))
    for x in (-30, 30):
        pyramid(scene, counter, x, 44, 4, rng)
    row3 = [(-21, 58), (-7, 58), (7, 58), (21, 58)]
    for x, z in row3:
        h = tower(scene, counter, x, z, 12, rng)
        targets.append(((x, h * 0.38, z - 0.6), h))
    row4 = [(-14, 74), (-4.7, 74), (4.7, 74), (14, 74)]
    for i, (x, z) in enumerate(row4):
        h = tower(scene, counter, x, z, 14, rng)
        if i in (1, 2):
            targets.append(((x, h * 0.45, z - 0.6), h))
    for k, (p, h) in enumerate(targets):
        scene.add(f"Target {k:02d}", p, scale=(1, h, 1))

    # cannon balls on a hidden shelf, aim dots
    box(scene, "Shelf", (0, -81, 120), (60, 1.0, 4), (0.1, 0.1, 0.1), extra=(collider(),))
    for k in range(args.shots):
        scene.add(f"Ball {k:02d}", (-22 + k * 4, -79.9, 120), scale=(3, 3, 3), components=(
            material(PBR, (0.12, 0.12, 0.13), 0.9, 0.25), texture(), model("Asset\\Model\\ball.fbx"),
            collider(dynamic=True, shape=1, radius=BALL_RADIUS, friction=(0.6, 0.5), mass=40),
            script("ToppleBall")))
    for k in range(26):
        box(scene, f"Aim Dot {k:02d}", (0, -50, 0), (0.18, 0.18, 0.18), (1.0, 0.8, 0.3), emissive=(1.0, 0.8, 0.3),
            emissive_intensity=1.5, roughness=0.4)

    # Effekseer pools, audio
    for k in range(6):
        effect_entity(scene, f"Fx Dust {k:02d}", "Simple_Turbulence_Particles.efkefc", scale=1.0)
    for k in range(2):
        effect_entity(scene, f"Fx Muzzle {k:02d}", "Simple_Ring_Shape1.efkefc", scale=0.8)
    for k in range(2):
        effect_entity(scene, f"Fx Big {k:02d}", "Simple_Turbulence_Fireworks.efkefc", scale=1.6)
    for k in range(8):
        audio_channel(scene, f"Sfx {k:02d}")
    audio_channel(scene, "Music", "Asset/Audio/BGM.wav")

    scene.add("Yard Manager", components=(script("ToppleYardGame", {
        "Autopilot": str(args.autopilot).lower(), "Shots": args.shots, "LaunchSpeed": 36}),))
    print(f"{counter[0]} dynamic blocks, {len(targets)} targets")
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    parser.add_argument("--autopilot", action="store_true", help="fire a fixed plan (Verification)")
    parser.add_argument("--city", type=int, default=220, help="city buildings (2 static instances each)")
    parser.add_argument("--shots", type=int, default=12)
    args = parser.parse_args()
    scene = build(args)
    path = scene.write(args.out)
    print(f"Wrote {path}: {scene.next_id - 1} entities, {scene.static_count} static")


if __name__ == "__main__":
    main()
