#include "VoxelFar.hlsli"
#include "VoxelWater.hlsli"

WaterVertex main(uint vertexId : SV_VertexID)
{
    int2 grid = clamp(int2(vertexId % FAR_SIDE, vertexId / FAR_SIDE), 1, FAR_SIDE - 2);
    // 岸の点は、隣の水面の高さへそろえる。水面が岸の下へ傾かない。
    float water = -1.0e4f;
    float ground = FarPoints[grid.y * FAR_SIDE + grid.x].height;
    [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x)
    {
        FarPoint at = FarPoints[(grid.y + y) * FAR_SIDE + grid.x + x];
        if (at.water > at.height) water = max(water, at.water);
    }
    if (water < -9.0e3f) water = ground - 8.0f;
    WaterVertex result;
    result.world = float3(ChunkOrigin.x + (grid.x - 1) * ChunkOrigin.w, water, ChunkOrigin.z + (grid.y - 1) * ChunkOrigin.w);
    result.position = mul(float4(result.world, 1.0f), VoxelViewProjection);
    result.sky = 1.0f;
    result.normal = float3(0.0f, 1.0f, 0.0f);
    result.far = 1.0f;
    result.block = 0;
    return result;
}
