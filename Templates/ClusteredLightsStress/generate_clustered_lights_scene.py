"""Generate the clustered-lighting stress scene (Asset/Scene/Main.scene).

Usage:  python generate_clustered_lights_scene.py [--columns 32] [--rows 16]
            [--range 4] [--intensity 0.3] [--spot-every 0] [--out <path>]

Layout (the pointlightscene room, without the character):
  * a closed box room of 50-unit cubes (floor top at y = 0), a sky sphere with
    the environment map, a shadow-casting directional light (CSM, ambient 0.05),
    and one shadow-casting point light near the ceiling. These take the legacy
    CbPerFrame path (shadowed / ambient lights are never clustered).
  * COLUMNS x ROWS unshadowed, zero-ambient colored point lights in a grid just
    above the floor (x in [-23.25, 23.25], z in [-8, 37], y in [0.75, 2.25]).
    These are the clustered lights. --spot-every N turns every Nth one into a
    downward spot light.
  * the scene camera at (0, 5, -15) looking +z.
Models and textures come from the engine root (project asset fallback), so the
project needs no copied assets. Standard library only; the verifier runs it as
`python -I generate_clustered_lights_scene.py --out <path>` when the scene is missing.
"""
import argparse
import colorsys
import os

HEADER = """SceneSettings:
  Storage:
    ExpectedEntities: {cap}
    ExpectedTransforms: {cap}
    ExpectedRenderables: 64
    ExpectedCullingComponents: 64
    ExpectedStaticEntities: 64
    PreallocatedTransformPages: 0
    PreallocatedTagPages: 0
    RenderPacketReserve: 64
    VisibleEntityReserve: 64
    StaticBatchReserve: 16
    AllowRuntimeGrowth: true
    LogCapacityGrowth: false
Entities:
"""

CAMERA_AND_GLOBAL_LIGHTS = """  - Entity: 1
    Components:
      - Component: NameComponent
        Name: Camera
      - Component: TransformComponent
        Position: {x: 0, y: 5, z: -15}
        Rotation: [0, 0, 0, 1]
        Scale: {x: 1, y: 1, z: 1}
        Parent: 0
      - Component: CameraComponent
        isLock: false
        Target: {x: 0, y: 0, z: 0}
        NearClip: 0.01
        FarClip: 1024
        FOV: 1
  - Entity: 2
    Components:
      - Component: NameComponent
        Name: Directional Light (CSM)
      - Component: TransformComponent
        Position: {x: 0, y: 0, z: 0}
        Rotation: [0.321434408, 0.446109146, -0.175600424, 0.816597283]
        Scale: {x: 1, y: 1, z: 1}
        Parent: 0
      - Component: LightComponent
        Enable: 1
        LightType: 4
        CastShadow: 1
        Position: {x: 0, y: 0, z: 0, w: 0}
        Direction: {x: 0.615695, y: -0.681638837, z: 0.39533323, w: 0}
        Diffuse: {x: 1, y: 1, z: 1, w: 1}
        Ambient: {x: 0.05, y: 0.05, z: 0.05, w: 1}
        Param: {x: 500, y: 0, z: 0, w: 0.002}
  - Entity: 3
    Components:
      - Component: NameComponent
        Name: Shadowed Point Light
      - Component: TransformComponent
        Position: {x: 0, y: 21.7988129, z: 0}
        Rotation: [0, 0, 0, 1]
        Scale: {x: 1, y: 1, z: 1}
        Parent: 0
      - Component: LightComponent
        Enable: 1
        LightType: 2
        CastShadow: 1
        Position: {x: 0, y: 21.7988129, z: 0, w: 0}
        Direction: {x: 0, y: 0, z: 1, w: 0}
        Diffuse: {x: 1, y: 1, z: 1, w: 1}
        Ambient: {x: 0, y: 0, z: 0, w: 0}
        Param: {x: 34.5, y: 0, z: 0, w: 0.005}
  - Entity: 4
    Components:
      - Component: NameComponent
        Name: SkyBox
      - Component: TransformComponent
        Position: {x: 0, y: 0, z: 0}
        Rotation: [0, 0, 0, 1]
        Scale: {x: 500, y: 500, z: 500}
        Parent: 0
      - Component: MaterialComponent
        ShaderID: 0
        Material:
          BaseColor: {x: 1, y: 1, z: 1, w: 1}
          Metallic: 0
          Roughness: 0
          AO: 0
          EmissiveColor: {x: 0, y: 0, z: 0}
          EmissiveIntensity: 0
          UseDiffuseTexture: false
          UseNormalTexture: false
          UseEnvironmentMap: false
      - Component: TextureComponent
        FilePath: Asset\\Texture\\Daylight.png
        UV_Slice_X: 1
        UV_Slice_Y: 1
        AnimationNum: 0
      - Component: ModelRendererComponent
        FilePath: Asset\\Model\\sky.fbx
        isBlender: false
        AnimationTime: 0
      - Component: EnvironmentMapComponent
        enabled: true
"""

ROOM_BLOCK = """  - Entity: {id}
    Components:
      - Component: NameComponent
        Name: {name}
      - Component: TransformComponent
        Position: {{x: {px}, y: {py}, z: {pz}}}
        Rotation: [0, 0, 0, 1]
        Scale: {{x: {s}, y: {s}, z: {s}}}
        Parent: 0
      - Component: MaterialComponent
        ShaderID: 1
        Material:
          BaseColor: {{x: 1, y: 1, z: 1, w: 1}}
          Metallic: {metallic}
          Roughness: {roughness}
          AO: 0
          EmissiveColor: {{x: 0, y: 0, z: 0}}
          EmissiveIntensity: 0
          UseDiffuseTexture: {diffuse}
          UseNormalTexture: {diffuse}
          UseEnvironmentMap: true
      - Component: TextureComponent
        FilePath: {texture}
        UV_Slice_X: {uv}
        UV_Slice_Y: {uv}
        AnimationNum: 0
      - Component: ModelRendererComponent
        FilePath: Asset\\Model\\cube.obj
        isBlender: false
        AnimationTime: 0
"""

# (name, position, scale, metallic, roughness, use textures, texture, uv slice)
ROOM = [
    ("Floor", (0, -25, 0), 50, 0.25, 0.5, "false", "Asset\\Texture\\mesh.png", 0.04),
    ("Wall +X", (48.4136086, 23.7067299, 0), 50, 0.25, 0.5, "true", "Asset\\Texture\\mesh.png", 0.04),
    ("Wall -X", (-47.6438179, 23.7067299, 0), 50, 0.25, 0.5, "true", "Asset\\Texture\\mesh.png", 0.04),
    ("Ceiling", (0.12202692, 71.3436279, 0), 50, 0.25, 0.5, "true", "Asset\\Texture\\mesh.png", 0.04),
    ("Wall +Z", (0.122027449, 24.6675262, 46.6085815), 50, 0.25, 0.5, "true", "Asset\\Texture\\mesh.png", 0.04),
    ("Wall -Z", (0.122027449, 24.6675262, -47.4870605), 50, 0.25, 0.5, "true", "Asset\\Texture\\mesh.png", 0.04),
    ("Shadow Caster Cube", (-5.6054945, 21.7084255, 6.60669279), 1, 0, 0, "true", "Asset\\Texture\\white.tga", 1),
]

STRESS_LIGHT = """  - Entity: {id}
    Components:
      - Component: NameComponent
        Name: StressLight_{index}
      - Component: TransformComponent
        Position: {{x: {x}, y: {y}, z: {z}}}
        Rotation: {rotation}
        Scale: {{x: 1, y: 1, z: 1}}
        Parent: 0
      - Component: LightComponent
        Enable: 1
        LightType: {light_type}
        CastShadow: 0
        Position: {{x: {x}, y: {y}, z: {z}, w: 0}}
        Direction: {{x: 0, y: {dir_y}, z: {dir_z}, w: 0}}
        Diffuse: {{x: {r}, y: {g}, z: {b}, w: 1}}
        Ambient: {{x: 0, y: 0, z: 0, w: 0}}
        Param: {{x: {range}, y: {inner}, z: {outer}, w: 0.005}}
"""

# Transform rotation that makes front() point down (-y): 90 degrees about +x.
DOWN_ROTATION = "[0.707106781, 0, 0, 0.707106781]"


def fmt(value):
    text = f"{value:.6f}".rstrip("0").rstrip(".")
    return text if text not in ("-0", "") else "0"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--columns", type=int, default=32)
    parser.add_argument("--rows", type=int, default=16)
    parser.add_argument("--range", type=float, default=4.0)
    parser.add_argument("--intensity", type=float, default=0.3)
    parser.add_argument("--spot-every", type=int, default=0,
                        help="make every Nth stress light a downward spot light (0 = none)")
    parser.add_argument("--out", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "Asset", "Scene", "Main.scene"))
    args = parser.parse_args()

    columns = max(args.columns, 1)
    rows = max(args.rows, 1)
    count = columns * rows
    parts = [HEADER.format(cap=count + 64), CAMERA_AND_GLOBAL_LIGHTS]

    next_id = 5
    for name, (px, py, pz), scale, metallic, roughness, diffuse, texture, uv in ROOM:
        parts.append(ROOM_BLOCK.format(
            id=next_id, name=name, px=fmt(px), py=fmt(py), pz=fmt(pz), s=fmt(scale),
            metallic=fmt(metallic), roughness=fmt(roughness), diffuse=diffuse,
            texture=texture, uv=fmt(uv)))
        next_id += 1

    index = 0
    for row in range(rows):
        for column in range(columns):
            x = -23.25 + 46.5 * column / max(columns - 1, 1)
            z = -8.0 + 45.0 * row / max(rows - 1, 1)
            y = 0.75 + 1.5 * (((row * 7 + column * 3) % 5) / 4.0)
            hue = (column * 0.61803398875 + row * 0.1) % 1.0
            r, g, b = colorsys.hsv_to_rgb(hue, 0.75, 1.0)
            spot = args.spot_every > 0 and (index % args.spot_every) == args.spot_every - 1
            parts.append(STRESS_LIGHT.format(
                id=next_id, index=index,
                x=fmt(x), y=fmt(y + (2.0 if spot else 0.0)), z=fmt(z),
                rotation=DOWN_ROTATION if spot else "[0, 0, 0, 1]",
                light_type=3 if spot else 2,
                dir_y="-1" if spot else "0", dir_z="0" if spot else "1",
                r=fmt(r * args.intensity), g=fmt(g * args.intensity), b=fmt(b * args.intensity),
                range=fmt(args.range * (1.5 if spot else 1.0)),
                inner=fmt(20.0 if spot else 0.0), outer=fmt(35.0 if spot else 0.0)))
            next_id += 1
            index += 1

    out = os.path.abspath(args.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("".join(parts))
    print(f"Wrote {out}: {count} stress lights ({'spot every ' + str(args.spot_every) if args.spot_every else 'all point'}), entities 1..{next_id - 1}")


if __name__ == "__main__":
    main()
