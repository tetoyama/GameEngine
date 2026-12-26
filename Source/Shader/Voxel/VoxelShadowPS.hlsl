// 影: 葉と草花のすきまだけを抜く。
#include "Voxel.hlsli"
#include "VoxelWeather.hlsli"

void main(VoxelVertex input)
{
    VoxelSurface surface = Surfaces[input.ids.y];
    if (input.ids.w & 512) discard;                  // かぶさる縁は、下の面が影を落とす
    if (surface.tint == 2 && LeafGone(input.world, 0.0f, input.tint.w)) discard;
    uint axis = input.ids.x >> 1;
    float2 uv = any(input.uv) ? input.uv : (axis == 0 ? float2(input.world.z, -input.world.y) : axis == 1 ? input.world.xz : float2(input.world.x, -input.world.y)) / surface.tile;
    if (BlockColor.Sample(BlockSampler, float3(uv, surface.layer)).a < 0.4f) discard;
}
