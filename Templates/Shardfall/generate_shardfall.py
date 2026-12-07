"""Generate the SHARDFALL scene (Asset/Scene/Main.scene).

Usage:  python generate_shardfall.py [--out <path>] [--autopilot] [--goal N] [--level N] [--seed N] [--debris cpu]

A 10x20 well of crystal blocks in front of a dark glass backdrop:
  * 200 board cells, 4 active-piece cubes and 4 ghost plates (pooled; ShardfallGame positions and tints them),
  * 48 debris cubes: dynamic PhysX bodies parked on a hidden shelf, or with `--debris cpu` plain cubes that
    the CPU debris simulation moves (builds without PhysX),
  * a framed well with glowing edges, a backdrop grid, a glossy stage floor,
  * 40 floating crystal shards and 10 colored unshadowed point lights (clustered) behind the well,
  * Effekseer pools for clears / bursts / drops, audio channels, the camera with bloom,
  * the `ShardfallGame` manager.
`--autopilot` lets the planner play (Verification), `--goal` sets the line goal (0 = endless).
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



# ---------------------------------------------------------------- shardfall
PALETTE = [(0.35, 0.85, 1.0), (1.0, 0.78, 0.25), (0.78, 0.36, 1.0), (0.35, 1.0, 0.55), (1.0, 0.32, 0.42),
           (0.32, 0.45, 1.0), (1.0, 0.52, 0.2)]


def cube(scene, name, position, size, color, emissive=(0, 0, 0), emissive_intensity=0.0, metallic=0.35,
         roughness=0.25, static=False, rotation=(0, 0, 0, 1), extra=()):
    return box(scene, name, position, size, color, rotation=rotation, metallic=metallic, roughness=roughness,
               emissive=emissive, emissive_intensity=emissive_intensity, static=static, extra=extra)


def build(args):
    rng = random.Random(2049)
    scene = Scene()

    scene.add("Camera", (0, 12, -26.5), components=(
        camera((0, 10, 0), fov=0.85, far=400, post_effects=post_effect_graph(["Bloom"])),))
    key_dir = (0.35, -0.55, 0.75)
    scene.add("Key Light (CSM)", (0, 40, -20), look_rotation(*key_dir), components=(
        light(4, color=(0.5, 0.55, 0.72), ambient=(0.07, 0.07, 0.11), direction=key_dir, range_=200, bias=0.002,
              csm={"CascadeCount": 2}),))
    sky(scene, tint=(0.05, 0.035, 0.1))

    # stage, well frame, backdrop with a faint grid
    cube(scene, "Stage", (0, -1.0, 2), (80, 1.0, 50), (0.035, 0.035, 0.06), metallic=0.65, roughness=0.22,
         extra=(collider(friction=(0.6, 0.5), restitution=0.2),))
    cube(scene, "Backdrop", (0, 10, 1.2), (10.6, 20.6, 0.4), (0.025, 0.03, 0.055), metallic=0.4, roughness=0.3,
         static=True)
    for i in range(11):
        cube(scene, "Grid V", (-5 + i, 10, 0.98), (0.035, 20, 0.03), (0.1, 0.14, 0.25), emissive=(0.25, 0.4, 0.8),
             emissive_intensity=0.35, static=True)
    for i in range(21):
        cube(scene, "Grid H", (0, i, 0.98), (10, 0.035, 0.03), (0.1, 0.14, 0.25), emissive=(0.25, 0.4, 0.8),
             emissive_intensity=0.35, static=True)
    frame = (0.06, 0.065, 0.09)
    for side in (-1, 1):
        cube(scene, "Frame Pillar", (side * 5.45, 10.1, 0.2), (0.5, 20.8, 1.6), frame, metallic=0.8, roughness=0.3,
             static=True)
        cube(scene, "Frame Cap", (side * 5.45, 20.6, 0.2), (0.9, 0.35, 1.9), frame, metallic=0.8, roughness=0.3,
             static=True)
        cube(scene, f"Frame Glow {'L' if side < 0 else 'R'}", (side * 5.18, 10.1, -0.62), (0.07, 20.6, 0.07),
             (0.3, 0.8, 1.0), emissive=(0.3, 0.8, 1.0), emissive_intensity=1.6)
    cube(scene, "Frame Base", (0, -0.3, 0.2), (11.4, 0.6, 1.6), frame, metallic=0.8, roughness=0.3, static=True)
    cube(scene, "Frame Glow B", (0, -0.02, -0.62), (10.4, 0.07, 0.07), (0.3, 0.8, 1.0), emissive=(0.3, 0.8, 1.0),
         emissive_intensity=1.6)

    # floor rings: thin emissive bars radiating from the well (static)
    for k in range(48):
        a = k / 48 * math.tau
        r = 16 + (k % 3) * 5
        x, z = math.cos(a) * r, 6 + math.sin(a) * r * 0.7
        if z < -6:
            continue
        c = PALETTE[k % 7]
        cube(scene, "Floor Rune", (x, -0.48, z), (2.6, 0.03, 0.18), (0.05, 0.05, 0.08), emissive=c,
             emissive_intensity=0.9, rotation=yaw_rotation(-a), static=True)

    # board cells, active piece, ghost (pooled; parked below the stage)
    def hidden(i):
        return ((i % 20) * 1.2 - 12, -80, 40)
    for i in range(200):
        cube(scene, f"Cell {i:03d}", hidden(i), (0.92, 0.92, 0.92), (0.6, 0.6, 0.65), emissive=(0.6, 0.6, 0.65),
             emissive_intensity=0.3)
    for k in range(4):
        cube(scene, f"Active {k}", hidden(200 + k), (0.92, 0.92, 0.92), (1, 1, 1), emissive=(1, 1, 1),
             emissive_intensity=0.6)
        cube(scene, f"Ghost {k}", hidden(210 + k), (0.9, 0.9, 0.12), (0.2, 0.2, 0.2), emissive=(1, 1, 1),
             emissive_intensity=0.5, metallic=0.0, roughness=0.6)

    # debris: dynamic cubes resting on a hidden shelf until a clear throws them
    # (--debris cpu: plain cubes without colliders; ShardfallGame then simulates them on the CPU)
    physics_debris = args.debris != "cpu"
    if physics_debris:
        cube(scene, "Shelf", (0, -81, 60), (110, 1.0, 4), (0.1, 0.1, 0.1), extra=(collider(),))
    for k in range(48):
        extra = (collider(dynamic=True, friction=(0.5, 0.4), restitution=0.25),) if physics_debris else ()
        cube(scene, f"Debris {k:02d}", (-47 + k * 2, -80.05, 60), (0.88, 0.88, 0.88), PALETTE[k % 7],
             emissive=PALETTE[k % 7], emissive_intensity=0.5, extra=extra)

    # floating crystal shards and colored point lights behind the well
    for k in range(40):
        while True:
            x = rng.uniform(-42, 42)
            z = rng.uniform(3, 42)
            if abs(x) > 15 or z > 9:
                break
        y = rng.uniform(-1, 26)
        c = PALETTE[k % 7]
        w = rng.uniform(0.6, 1.5)
        cube(scene, f"Shard {k:02d}", (x, y, z), (w, rng.uniform(2.5, 6.5), w * rng.uniform(0.6, 1.0)),
             (c[0] * 0.4, c[1] * 0.4, c[2] * 0.4), emissive=c, emissive_intensity=rng.uniform(0.6, 1.4),
             metallic=0.7, roughness=0.15, rotation=yaw_rotation(rng.uniform(0, math.tau)))
    spots = [(-9, 3, -2), (9, 3, -2), (-10, 14, 2), (10, 14, 2), (0, 23, -1), (-18, 6, 8), (18, 6, 8),
             (-6, 1, -6), (6, 1, -6), (0, 8, 10)]
    for k, p in enumerate(spots):
        c = PALETTE[k % 7]
        scene.add(f"Glow Light {k:02d}", p, components=(
            light(2, color=c, position=p, range_=14 if k < 8 else 20, shadow=False),))

    # Effekseer pools, audio channels
    for k in range(6):
        effect_entity(scene, f"Fx Clear {k:02d}", "Simple_Turbulence_Particles.efkefc", scale=0.6)
    for k in range(3):
        effect_entity(scene, f"Fx Burst {k:02d}", "Simple_Turbulence_Fireworks.efkefc", scale=1.2)
    for k in range(3):
        effect_entity(scene, f"Fx Drop {k:02d}", "Simple_Ring_Shape1.efkefc", scale=0.5)
    for k in range(8):
        audio_channel(scene, f"Sfx {k:02d}")
    audio_channel(scene, "Music", "Asset/Audio/BGM.wav")

    scene.add("Shardfall", components=(script("ShardfallGame", {
        "Autopilot": str(args.autopilot).lower(), "GoalLines": args.goal, "StartLevel": args.level,
        "Seed": args.seed, "DebrisMode": "cpu" if args.debris == "cpu" else "auto"}),))
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    parser.add_argument("--autopilot", action="store_true", help="the planner plays (Verification)")
    parser.add_argument("--goal", type=int, default=150, help="lines to clear (0 = endless)")
    parser.add_argument("--level", type=int, default=1)
    parser.add_argument("--seed", type=int, default=20491)
    parser.add_argument("--debris", choices=["physics", "cpu"], default="physics",
                        help="line-clear shards as PhysX bodies (falls back to CPU without PhysX) or CPU only")
    args = parser.parse_args()
    scene = build(args)
    path = scene.write(args.out)
    print(f"Wrote {path}: {scene.next_id - 1} entities, {scene.static_count} static")


if __name__ == "__main__":
    main()
