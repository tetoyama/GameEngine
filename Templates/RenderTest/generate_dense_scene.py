"""Generate the dense StaticBatch culling test scene (Asset/Scene/Main.scene).

Usage:  python generate_dense_scene.py [--grid 64] [--out Asset/Scene/Main.scene]

Layout (scene camera and the default editor camera both at (0, 5, -20)
looking +z, so the editor view and the player view see the same occlusion):
  * a grid of GRID x GRID small static cubes (two textures -> two StaticBatch
    groups) on z in [0, 2*GRID); the grid is wider than the view, so the
    sides are frustum-culled;
  * three large static occluder walls between the camera and the grid; most
    of the grid is hidden behind them (HZB occlusion);
  * a static ground slab and a shadow-casting directional light (CSM).
All cubes use Asset/Model/cube.obj from the engine root (project asset
fallback), so the project needs no copied assets.
"""
import argparse
import math
import os

HEADER = """SceneSettings:
  Storage:
    ExpectedEntities: {cap}
    ExpectedTransforms: {cap}
    ExpectedRenderables: {cap}
    ExpectedCullingComponents: {cap}
    ExpectedStaticEntities: {cap}
    PreallocatedTransformPages: 0
    PreallocatedTagPages: 0
    RenderPacketReserve: {cap}
    VisibleEntityReserve: {cap}
    StaticBatchReserve: {cap}
    AllowRuntimeGrowth: true
    LogCapacityGrowth: false
Entities:
"""

CAMERA = """  - Entity: 1
    Components:
      - Component: NameComponent
        Name: Main Camera
      - Component: TransformComponent
        Position: {{x: 0, y: 5, z: -20}}
        Rotation: [0, 0, 0, 1]
        Scale: {{x: 1, y: 1, z: 1}}
        Parent: 0
      - Component: CameraComponent
        isLock: true
        Target: {{x: 0, y: 5, z: 0}}
        NearClip: 0.1
        FarClip: 400
        FOV: 1.0
  - Entity: 2
    Components:
      - Component: NameComponent
        Name: Directional Light
      - Component: TransformComponent
        Position: {{x: -20, y: 50, z: 0}}
        Rotation: [0.520562232, 0.385971934, -0.284384429, 0.706516862]
        Scale: {{x: 1, y: 1, z: 1}}
        Parent: 0
      - Component: LightComponent
        Enable: 1
        LightType: 4
        CastShadow: 1
        Position: {{x: -20, y: 50, z: 0, w: 0}}
        Direction: {{x: 0.249311805, y: -0.955100775, z: 0.160081208, w: 0}}
        Diffuse: {{x: 1, y: 1, z: 1, w: 1}}
        Ambient: {{x: 0.15, y: 0.15, z: 0.15, w: 1}}
        Param: {{x: 500, y: 0, z: 0, w: 0.005}}
"""

STATIC_CUBE = """  - Entity: {id}
    Components:
      - Component: NameComponent
        Name: {name}
      - Component: TransformComponent
        Position: {{x: {px}, y: {py}, z: {pz}}}
        Rotation: [0, 0, 0, 1]
        Scale: {{x: {sx}, y: {sy}, z: {sz}}}
        Parent: 0
      - Component: StaticEntityComponent
      - Component: CullingComponent
      - Component: MaterialComponent
        ShaderID: 1
        Material:
          BaseColor: {{x: {r}, y: {g}, z: {b}, w: 1}}
          Metallic: 0.1
          Roughness: 0.6
          AO: 0
          EmissiveColor: {{x: 0, y: 0, z: 0}}
          EmissiveIntensity: 0
          UseDiffuseTexture: true
          UseNormalTexture: false
          UseEnvironmentMap: false
      - Component: TextureComponent
        FilePath: {texture}
        UV_Slice_X: 1
        UV_Slice_Y: 1
        AnimationNum: 0
      - Component: ModelRendererComponent
        FilePath: Asset\\Model\\cube.obj
        isBlender: false
        AnimationTime: 0
"""

TEXTURE_A = "Asset\\Texture\\mesh.png"
TEXTURE_B = "Asset\\Texture\\Daylight.png"


def fmt(value):
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return text if text not in ("-0", "") else "0"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--grid", type=int, default=64)
    parser.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "Asset", "Scene", "Main.scene"))
    args = parser.parse_args()

    grid = args.grid
    entities = []
    next_id = 3

    def cube(name, pos, scale, color, texture):
        nonlocal next_id
        entities.append(STATIC_CUBE.format(
            id=next_id, name=name,
            px=fmt(pos[0]), py=fmt(pos[1]), pz=fmt(pos[2]),
            sx=fmt(scale[0]), sy=fmt(scale[1]), sz=fmt(scale[2]),
            r=fmt(color[0]), g=fmt(color[1]), b=fmt(color[2]),
            texture=texture))
        next_id += 1

    # Ground (single instance -> ordinary packet path).
    cube("Ground", (0, -0.5, grid), (400, 1, 400), (0.5, 0.5, 0.5), TEXTURE_A)
    # Occluder walls (3 instances of one group). Positioned so the grid
    # centre is hidden while the outer columns stay visible.
    walls = [((0, 6, -4), (14, 12, 1)), ((-22, 5, 10), (16, 10, 1)), ((22, 5, 10), (16, 10, 1))]
    for index, (pos, scale) in enumerate(walls):
        cube(f"Occluder {index}", pos, scale, (0.8, 0.75, 0.7), TEXTURE_B)
    # Dense grid: two groups (texture alternates in a checkerboard).
    half = grid  # x spans [-grid, grid)
    for row in range(grid):
        for column in range(grid):
            x = -half + column * 2 + 1
            z = row * 2 + 1
            height = 0.6 + 0.4 * (0.5 + 0.5 * math.sin(column * 0.7 + row * 0.3))
            checker = (row + column) % 2 == 0
            cube(
                f"Grid {row}_{column}",
                (x, height * 0.5, z),
                (0.8, height, 0.8),
                (0.9, 0.4, 0.3) if checker else (0.3, 0.6, 0.9),
                TEXTURE_A if checker else TEXTURE_B,
            )

    capacity = len(entities) + 64
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", encoding="utf-8", newline="\n") as stream:
        stream.write(HEADER.format(cap=capacity))
        stream.write(CAMERA.format())
        for entity in entities:
            stream.write(entity)
    print(f"wrote {args.out}: {len(entities)} static entities")


if __name__ == "__main__":
    main()
