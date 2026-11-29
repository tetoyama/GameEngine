"""Generate the PostEffects scene (Asset/Scene/Main.scene).

Usage:  python generate_post_effects.py [--out <path>] [--variant NAME]

The scene content is identical in every variant; only the camera's post-effect graph differs.
The Verification case uses the default variant Main. The others are for manual A/B (the verifier
generates into a temporary file name, so a case cannot select a variant yet):
  Main    SSAO -> SSR -> Bloom -> Fog -> DOF (the full chain)
  NoPost  no post effects (reference for the others)
  SSAO / SSR / Bloom / Fog / DOF   that effect alone
Layout (fixed, no randomness): a courtyard with a glossy metallic floor strip (SSR), boxes and
columns with tight corners (SSAO), emissive spheres (bloom), objects spread from 4 to 120 units
(fog), and a focus sphere at the screen centre with near and far objects around it (DOF focuses
on the centre pixel). Camera at (0, 2.2, -9) looking at (0, 1.3, 8).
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

# ---------------------------------------------------------------- post effects
# A CameraComponent post-effect graph: effects are nodes, links go from a node (or -1 = screen input)
# to one input pin of another node (or -2 = screen output). The order of a node's InputPins is the
# texture slot (t0, t1, ...).

VS = "Asset/Shader/PostEffectVS.cso"
EFFECTS = {
    # name: (pixel shader, Param, resolution scale, number of inputs)
    "SSAO": ("SSAO", (0.6, 0.03, 1.6, 0), 0.5, 1),
    "AOBlur": ("Blur", (1.5, 0, 0, 0), 0.5, 1),
    "AOComposite": ("SSAOComposite", (0, 0, 0, 0), 1.0, 2),
    "SSR": ("SSR", (32, 0.25, 0.6, 0), 1.0, 1),
    "BrightPass": ("BrightPass", (0.9, 0.45, 0, 0), 0.25, 1),
    "BloomBlur": ("Blur", (2.0, 0, 0, 0), 0.25, 1),
    "Bloom": ("CompositeBloom", (0.2, 0, 0, 0), 1.0, 2),
    "Fog": ("DepthFog", (18, 110, 0.85, 1.3), 1.0, 1),
    "DOF": ("DepthBlur", (6, 0, 0, 0), 1.0, 1),
}
# groups that are switched on together, in chain order; each lists (node, [sources]) where a source
# is "in" (the previous stage's result) or a node name inside the group
GROUPS = {
    "SSAO": [("SSAO", ["in"]), ("AOBlur", ["SSAO"]), ("AOComposite", ["in", "AOBlur"])],
    "SSR": [("SSR", ["in"])],
    "Bloom": [("BrightPass", ["in"]), ("BloomBlur", ["BrightPass"]), ("Bloom", ["in", "BloomBlur"])],
    "Fog": [("Fog", ["in"])],
    "DOF": [("DOF", ["in"])],
}
VARIANTS = {
    "Main": ["SSAO", "SSR", "Bloom", "Fog", "DOF"],
    "NoPost": [],
    "SSAO": ["SSAO"], "SSR": ["SSR"], "Bloom": ["Bloom"], "Fog": ["Fog"], "DOF": ["DOF"],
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

# ---------------------------------------------------------------- scene content


def build(variant):
    scene = Scene()
    scene.add("Camera", (0, 2.2, -9), components=(
        camera((0, 1.3, 8), fov=0.95, far=1024, post_effects=post_effect_graph(VARIANTS[variant])),))
    sun_dir = (-0.5, -0.6, 0.62)
    scene.add("Sun (CSM)", (0, 30, 0), look_rotation(*sun_dir), components=(
        light(4, color=(1.25, 1.18, 1.05), ambient=(0.2, 0.21, 0.24), direction=sun_dir, range_=500, bias=0.002,
              csm={"CascadeCount": 4}),))
    sky(scene)

    box(scene, "Ground", (0, -0.5, 50), (80, 1, 140), color=(0.55, 0.53, 0.5), roughness=0.95,
        texture_path="Asset\\Texture\\mesh.png", uv=0.08)
    # glossy metallic strip down the middle (SSR reflects the columns and spheres)
    box(scene, "Mirror Strip", (0, 0.01, 6), (4.5, 0.04, 22), color=(0.75, 0.78, 0.82), metallic=0.9, roughness=0.08)

    # columns on both sides, receding into the fog
    for i in range(14):
        z = 2 + i * 7.5
        for side in (-1, 1):
            box(scene, f"Column {i} {'L' if side < 0 else 'R'}", (side * 5.0, 2.5, z), (0.9, 5.0, 0.9),
                color=(0.85, 0.82, 0.76), roughness=0.8)
            if i % 2 == 0:
                box(scene, f"Column Base {i} {'L' if side < 0 else 'R'}", (side * 5.0, 0.2, z), (1.4, 0.4, 1.4),
                    color=(0.7, 0.68, 0.64), roughness=0.85)

    # SSAO corners: a stack of crates against a wall on the left, a bench and step on the right
    box(scene, "Back Wall L", (-3.2, 1.5, 4.0), (0.3, 3.0, 5.0), color=(0.8, 0.78, 0.74), roughness=0.9)
    box(scene, "Crate A", (-2.5, 0.5, 3.0), (1.0, 1.0, 1.0), color=(0.62, 0.45, 0.3), roughness=0.8)
    box(scene, "Crate B", (-2.5, 0.5, 4.1), (1.0, 1.0, 1.0), color=(0.62, 0.45, 0.3), roughness=0.8)
    box(scene, "Crate C", (-2.55, 1.5, 3.55), (1.0, 1.0, 1.0), color=(0.55, 0.4, 0.27), roughness=0.8)
    box(scene, "Step 1", (3.0, 0.15, 2.0), (1.6, 0.3, 3.0), color=(0.75, 0.75, 0.78), roughness=0.85)
    box(scene, "Step 2", (3.3, 0.45, 2.0), (1.0, 0.3, 3.0), color=(0.75, 0.75, 0.78), roughness=0.85)
    box(scene, "Bench", (2.6, 0.45, 6.5), (1.8, 0.15, 0.6), color=(0.45, 0.35, 0.28), roughness=0.7)
    box(scene, "Bench Leg A", (1.9, 0.2, 6.5), (0.15, 0.4, 0.5), color=(0.3, 0.3, 0.3), roughness=0.7)
    box(scene, "Bench Leg B", (3.3, 0.2, 6.5), (0.15, 0.4, 0.5), color=(0.3, 0.3, 0.3), roughness=0.7)

    # focus object at the screen centre (DOF focuses here); near and far spheres around it
    sphere(scene, "Focus Sphere", (0, 1.3, 8), 0.9, (0.85, 0.2, 0.15), 0.0, 0.35)
    sphere(scene, "Near Sphere", (-1.1, 0.5, -4.5), 0.45, (0.2, 0.5, 0.85), 0.0, 0.4)
    sphere(scene, "Far Sphere", (1.6, 1.2, 40), 1.2, (0.3, 0.7, 0.3), 0.0, 0.4)

    # emissive spheres (bloom) along the mirror strip
    glow = [(1.0, 0.55, 0.2), (0.3, 0.7, 1.0), (1.0, 0.25, 0.6), (0.5, 1.0, 0.4)]
    for i, color in enumerate(glow):
        sphere(scene, f"Glow {i}", (-1.5 + i * 1.0, 0.35, 2.0 + i * 3.5), 0.3, color, 0.0, 0.5, shader=PBR,
               emissive=color, emissive_intensity=4.0)
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    parser.add_argument("--variant", choices=sorted(VARIANTS), default=None)
    args = parser.parse_args()
    variant = args.variant or "Main"
    scene = build(variant)
    path = scene.write(args.out)
    print(f"Wrote {path}: variant {variant}, {scene.next_id - 1} entities")


if __name__ == "__main__":
    main()
