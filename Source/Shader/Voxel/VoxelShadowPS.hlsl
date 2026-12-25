// 影: 葉と草花のすきまだけを抜く。
#include "Voxel.hlsli"

void main(VoxelVertex input)
{
    VoxelSurface surface = Surfaces[input.ids.y];
    uint axis = input.ids.x >> 1;
    float2 uv = any(input.uv) ? input.uv : (axis == 0 ? float2(input.world.z, -input.world.y) : axis == 1 ? input.world.xz : float2(input.world.x, -input.world.y)) / surface.tile;
    if (BlockColor.Sample(BlockSampler, float3(uv, surface.layer)).a < 0.4f) discard;
}
