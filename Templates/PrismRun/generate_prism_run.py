"""Generate the PRISM RUN scene (Asset/Scene/Main.scene).

Usage:  python generate_prism_run.py [--out <path>] [--autopilot] [--seconds N] [--grid N]

A dark 68 x 68 m neon arena:
  * a glossy floor with a glowing grid, walls with light strips, 12 pillars with lamps on top,
  * a grid of colored, unshadowed point lights just above the floor (default 20 x 20 = 400; clustered
    lighting) that PrismRunGame animates as waves,
  * the player sphere (dynamic, `PrismRunner` script) with its own light and an Effekseer ribbon,
  * 18 prisms (trigger volumes), 4 rotating laser bars and 6 sliding spike blocks (moving triggers),
  * Effekseer pools, audio channels, the camera with bloom and the `PrismRunGame` manager,
  * the result panel as runtime UI widgets ("Result UI": canvas scaler, images, texts, a vertical
    layout for the rows and a horizontal layout with the PLAY AGAIN / TITLE buttons).
`--autopilot` lets the built-in driver play (Verification). All placement is fixed.
Standard library only; run as `python -I ... --out <path>`.
"""
import argparse
import json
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


# ---------------------------------------------------------------- runtime UI (ISSUE-059)
# Lengths are reference pixels (1280 x 720, CanvasScaler); origin top-left, y down.


def pair(values):
    return "[" + ", ".join(fmt(v) for v in values) + "]"


def flag(value):
    return "true" if value else "false"


def ui_rect(anchor_min=(0.5, 0.5), anchor_max=None, pivot=(0.5, 0.5), pos=(0, 0), size=(100, 100),
            visible=True, raycast=True, ignore_layout=False):
    anchor_max = anchor_min if anchor_max is None else anchor_max
    return ("      - Component: UIRectComponent\n"
            f"        AnchorMin: {pair(anchor_min)}\n        AnchorMax: {pair(anchor_max)}\n"
            f"        Pivot: {pair(pivot)}\n        AnchoredPosition: {pair(pos)}\n        SizeDelta: {pair(size)}\n"
            f"        Visible: {flag(visible)}\n        RaycastTarget: {flag(raycast)}\n"
            f"        IgnoreLayout: {flag(ignore_layout)}")


def ui_image(color):
    return f"      - Component: UIImageComponent\n        Color: {pair(color)}"


# align: 0 left / top, 1 center / middle, 2 right / bottom
def ui_text(text, size, color=(0.94, 0.96, 1.0, 1.0), align_h=0, align_v=0, shadow=True):
    return ("      - Component: UITextComponent\n"
            f"        Text: {json.dumps(text)}\n        FontSize: {fmt(size)}\n        Color: {pair(color)}\n"
            f"        AlignH: {align_h}\n        AlignV: {align_v}\n        Shadow: {flag(shadow)}")


def ui_button(colors, highlight, default_selected=False):
    normal, highlighted, pressed, selected, disabled = colors
    return ("      - Component: UIButtonComponent\n"
            "        Interactable: true\n        TargetGraphic: \"\"\n"
            f"        NormalColor: {pair(normal)}\n        HighlightedColor: {pair(highlighted)}\n"
            f"        PressedColor: {pair(pressed)}\n        SelectedColor: {pair(selected)}\n"
            f"        DisabledColor: {pair(disabled)}\n"
            "        Navigation: 0\n        NavUp: \"\"\n        NavDown: \"\"\n        NavLeft: \"\"\n        NavRight: \"\"\n"
            f"        DefaultSelected: {flag(default_selected)}\n        ShowHighlight: true\n"
            f"        HighlightColor: {pair(highlight)}\n        HighlightThickness: 2")


# kind: 0 Horizontal, 1 Vertical, 2 Grid. alignment: 0 UpperLeft .. 4 MiddleCenter .. 8 LowerRight.
def ui_layout(kind, padding=(0, 0, 0, 0), spacing=(0, 0), alignment=0, control=(False, False), expand=(False, False),
              fit=False):
    return ("      - Component: UILayoutGroupComponent\n"
            f"        Kind: {kind}\n        Padding: {pair(padding)}\n        Spacing: {pair(spacing)}\n"
            f"        ChildAlignment: {alignment}\n"
            f"        ControlChildWidth: {flag(control[0])}\n        ControlChildHeight: {flag(control[1])}\n"
            f"        ForceExpandWidth: {flag(expand[0])}\n        ForceExpandHeight: {flag(expand[1])}\n"
            "        CellSize: [100, 100]\n        Constraint: 0\n        ConstraintCount: 2\n"
            f"        FitToContent: {flag(fit)}")


# ScaleWithScreenSize + Expand: the uniform fit the DemoHud (rest of the HUD) uses.
def ui_scaler(reference=(1280, 720), match_mode=1):
    return ("      - Component: UICanvasScalerComponent\n"
            "        ScaleMode: 1\n        ScaleFactor: 1\n"
            f"        ReferenceResolution: {pair(reference)}\n        ScreenMatchMode: {match_mode}\n        Match: 0.5")


def result_ui(scene):
    """The TIME UP / SHIELDS DOWN card. PrismRunGame fills in tone and numbers and shows it."""
    accent = (0.2, 0.95, 1.0, 1.0)
    stretch = dict(anchor_min=(0, 0), anchor_max=(1, 1), size=(0, 0))
    root = scene.add("Result UI", components=(ui_rect(visible=False, raycast=False, **stretch), ui_scaler()))
    scene.add("Result Dim", parent=root, components=(ui_rect(**stretch), ui_image((0.0, 0.0, 0.02, 0.35))))
    card = scene.add("Result Card", parent=root, components=(
        ui_rect(size=(500, 300)), ui_image((0.015, 0.02, 0.045, 0.9))))
    scene.add("Result Card Top", parent=card, components=(
        ui_rect((0, 0), (1, 0), (0.5, 0), size=(0, 5), raycast=False), ui_image(accent)))
    scene.add("Result Card Bottom", parent=card, components=(
        ui_rect((0, 1), (1, 1), (0.5, 1), size=(0, 3), raycast=False), ui_image((0.2, 0.95, 1.0, 0.5))))
    scene.add("Result Title", parent=card, components=(
        ui_rect((0, 0), (1, 0), (0.5, 0), pos=(0, 24), size=(0, 56), raycast=False),
        ui_text("TIME UP", 46, accent, align_h=1)))
    rows = scene.add("Result Rows", parent=card, components=(
        ui_rect((0, 0), (1, 0), (0.5, 0), pos=(0, 96), size=(-120, 144), raycast=False),
        ui_layout(1, control=(True, False), expand=(True, False))))
    for k, label in enumerate(("SCORE", "PRISMS", "BEST CHAIN", "HITS / DASHES")):
        row = scene.add(f"Result Row {k}", parent=rows, components=(ui_rect(size=(0, 36), raycast=False),))
        scene.add(f"Result Row {k} Label", parent=row, components=(
            ui_rect((0, 0), (1, 0), (0, 0), pos=(0, 4), size=(0, 24), raycast=False),
            ui_text(label, 18, (0.62, 0.7, 0.85, 1.0))))
        scene.add(f"Result Row {k} Value", parent=row, components=(
            ui_rect((0, 0), (1, 0), (0, 0), size=(0, 30), raycast=False), ui_text("0", 24, align_h=2)))
    buttons = scene.add("Result Buttons", parent=card, components=(
        ui_rect((0, 1), (1, 1), (0.5, 1), pos=(0, -18), size=(-120, 36), visible=False, raycast=False),
        ui_layout(0, spacing=(16, 0), alignment=4)))
    colors = ((1, 1, 1, 0.07), (1, 1, 1, 0.16), (0.2, 0.95, 1.0, 0.35), (0.2, 0.95, 1.0, 0.16), (1, 1, 1, 0.03))
    for name, label, default in (("Result Play Again", "PLAY AGAIN", True), ("Result Title Button", "TITLE", False)):
        button = scene.add(name, parent=buttons, components=(
            ui_rect(size=(170, 34)), ui_image((1, 1, 1, 1)), ui_button(colors, accent, default)))
        scene.add(f"{name} Label", parent=button, components=(
            ui_rect(raycast=False, **stretch), ui_text(label, 17, (1, 1, 1, 0.9), align_h=1, align_v=1)))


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



# ---------------------------------------------------------------- prism run
HALF = 34.0
PALETTE = [(0.1, 0.9, 1.0), (1.0, 0.2, 0.75), (0.55, 0.3, 1.0), (0.2, 1.0, 0.45), (1.0, 0.75, 0.15),
           (0.25, 0.45, 1.0)]


def build(args):
    rng = random.Random(7741)
    scene = Scene()

    scene.add("Camera", (0, 26, -40), components=(
        camera((0, 0, 0), fov=0.92, far=400, post_effects=post_effect_graph(["Bloom"])),))
    moon = (0.3, -0.8, 0.5)
    scene.add("Moon (CSM)", (0, 50, 0), look_rotation(*moon), components=(
        light(4, color=(0.09, 0.09, 0.16), ambient=(0.02, 0.02, 0.04), direction=moon, range_=200, bias=0.002,
              csm={"CascadeCount": 2}),))
    sky(scene, tint=(0.03, 0.02, 0.07))

    # floor, grid, walls
    box(scene, "Floor", (0, -0.5, 0), (HALF * 2 + 2, 1.0, HALF * 2 + 2), (0.02, 0.02, 0.035), metallic=0.85,
        roughness=0.18, static=True, extra=(collider(friction=(0.3, 0.25)),))
    lines = int(HALF * 2 / 4)
    for i in range(lines + 1):
        c = -HALF + i * 4
        box(scene, "Grid X", (c, 0.005, 0), (0.06, 0.02, HALF * 2), (0.02, 0.05, 0.08), emissive=(0.1, 0.45, 0.9),
            emissive_intensity=0.7, static=True)
        box(scene, "Grid Z", (0, 0.005, c), (HALF * 2, 0.02, 0.06), (0.02, 0.05, 0.08), emissive=(0.1, 0.45, 0.9),
            emissive_intensity=0.7, static=True)
    wall = (0.03, 0.03, 0.05)
    for name, pos, size in (("Wall N", (0, 1.25, HALF + 0.5), (HALF * 2 + 2, 2.5, 1)),
                            ("Wall S", (0, 1.25, -HALF - 0.5), (HALF * 2 + 2, 2.5, 1)),
                            ("Wall E", (HALF + 0.5, 1.25, 0), (1, 2.5, HALF * 2 + 2)),
                            ("Wall W", (-HALF - 0.5, 1.25, 0), (1, 2.5, HALF * 2 + 2))):
        box(scene, name, pos, size, wall, metallic=0.6, roughness=0.35, static=True, extra=(collider(),))
        box(scene, name + " Strip", (pos[0], 2.55, pos[2]), (size[0] * 1.001, 0.1, size[2] * 1.001), (0.3, 0.05, 0.2),
            emissive=(1.0, 0.2, 0.75), emissive_intensity=2.2, static=True)
        box(scene, name + " Base", (pos[0], 0.12, pos[2]), (size[0] * 1.002, 0.06, size[2] * 1.002), (0.05, 0.2, 0.3),
            emissive=(0.1, 0.9, 1.0), emissive_intensity=1.6, static=True)

    # pillars with lamps
    pillars = [(20, 0), (-20, 0), (0, 20), (0, -12)]
    pillars += [(19.8, 19.8), (-19.8, 19.8), (19.8, -19.8), (-19.8, -19.8)]
    pillars += [(28, 9), (-28, -9), (9, -28), (-9, 28)]
    for k, (x, z) in enumerate(pillars):
        c = PALETTE[k % 6]
        box(scene, f"Column {k:02d}", (x, 3, z), (2.4, 6, 2.4), (0.035, 0.035, 0.05), metallic=0.7, roughness=0.3,
            static=True, extra=(collider(),))
        for y in (0.6, 3.0, 5.4):
            box(scene, "Column Trim", (x, y, z), (2.5, 0.12, 2.5), (c[0] * 0.3, c[1] * 0.3, c[2] * 0.3), emissive=c,
                emissive_intensity=2.0, static=True)
        scene.add(f"Column Light {k:02d}", (x, 6.8, z), components=(
            light(2, color=c, position=(x, 6.8, z), range_=10, shadow=False),))

    # the light grid (unshadowed, zero ambient -> clustered) with small glowing studs under each light
    n = args.grid
    spacing = (HALF * 2 - 2) / n
    count = 0
    for i in range(n):
        for j in range(n):
            x = -HALF + 1 + spacing * (i + 0.5)
            z = -HALF + 1 + spacing * (j + 0.5)
            c = PALETTE[(i + j) % 6]
            scene.add(f"Floor Light {count:03d}", (x, 0.45, z), components=(
                light(2, color=c, position=(x, 0.45, z), range_=spacing * 1.05, shadow=False),))
            box(scene, "Stud", (x, 0.03, z), (0.22, 0.05, 0.22), (0.3, 0.3, 0.35), emissive=(0.8, 0.85, 1.0),
                emissive_intensity=1.2, static=True)
            count += 1

    # player
    start = (0, 0.62, -26)
    scene.add("Player", start, scale=(3, 3, 3), components=(
        material(PBR, (0.4, 0.85, 1.0), 0.3, 0.15, (0.55, 0.95, 1.0), 2.2), texture(),
        model("Asset\\Model\\ball.fbx"),
        collider(dynamic=True, shape=1, radius=BALL_RADIUS, friction=(0.2, 0.15), restitution=0.1),
        script("PrismRunner")))
    scene.add("Player Light", (start[0], 1.2, start[2]), components=(
        light(2, color=(0.6, 0.95, 1.0), position=(start[0], 1.2, start[2]), range_=7, shadow=False),))
    effect_entity(scene, "Fx Trail", "Simple_Ribbon_Parent.efkefc", position=start, scale=0.8, loop=True)

    # prisms (static triggers that PrismRunGame moves)
    for k in range(18):
        c = PALETTE[k % 6]
        box(scene, f"Prism {k:02d}", (0, -40, 0), (0.75, 0.75, 0.75), (c[0] * 0.4, c[1] * 0.4, c[2] * 0.4),
            rotation=(0.3, 0.0, 0.0, 0.954), metallic=0.6, roughness=0.1, emissive=c, emissive_intensity=2.4,
            extra=(collider(size=(2.0, 2.0, 2.0), trigger=True),))

    # hazards: laser bars on hubs, sliding spike blocks
    hubs = [(12, 12), (-12, 12), (12, -12), (-12, -12)]
    for k, (x, z) in enumerate(hubs):
        box(scene, "Hub", (x, 0.6, z), (1.2, 1.2, 1.2), (0.08, 0.02, 0.03), metallic=0.8, roughness=0.3,
            static=True)
        box(scene, f"Laser {k:02d}", (x, 0.8, z), (14, 0.3, 0.3), (0.6, 0.02, 0.05), emissive=(1.0, 0.08, 0.12),
            emissive_intensity=3.0, extra=(collider(size=(1.0, 3.5, 3.5), trigger=True),))
    spikes = [(-24, 6), (24, -6), (6, 26), (-6, -20), (0, 8), (-25, -26)]
    for k, (x, z) in enumerate(spikes):
        box(scene, f"Spike {k:02d}", (x, 0.7, z), (1.4, 1.4, 1.4), (0.5, 0.12, 0.02), metallic=0.5, roughness=0.3,
            emissive=(1.0, 0.35, 0.05), emissive_intensity=2.5, extra=(collider(size=(0.95, 0.95, 0.95), trigger=True),))

    # Effekseer pools, audio
    for k in range(4):
        effect_entity(scene, f"Fx Collect {k:02d}", "Simple_Ring_Shape2.efkefc", scale=0.8)
    for k in range(2):
        effect_entity(scene, f"Fx Hit {k:02d}", "Simple_Turbulence_Particles.efkefc", scale=0.8)
    for k in range(2):
        effect_entity(scene, f"Fx Dash {k:02d}", "Simple_Ring_Shape1.efkefc", scale=0.7)
    for k in range(8):
        audio_channel(scene, f"Sfx {k:02d}")
    audio_channel(scene, "Music", "Asset/Audio/BGM.wav")

    result_ui(scene)
    scene.add("Run Manager", components=(script("PrismRunGame", {
        "Autopilot": str(args.autopilot).lower(), "RoundSeconds": fmt(args.seconds), "Shields": 3,
        "ArenaHalf": fmt(HALF), "Seed": 7741}),))
    print(f"{count} floor lights + {len(pillars)} pillar lights + 1 player light")
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    parser.add_argument("--autopilot", action="store_true", help="the built-in driver plays (Verification)")
    parser.add_argument("--seconds", type=float, default=60.0)
    parser.add_argument("--grid", type=int, default=20, help="floor lights per side (N x N)")
    args = parser.parse_args()
    scene = build(args)
    path = scene.write(args.out)
    print(f"Wrote {path}: {scene.next_id - 1} entities, {scene.static_count} static")


if __name__ == "__main__":
    main()
