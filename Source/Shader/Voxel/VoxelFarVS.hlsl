#include "VoxelFar.hlsli"
#include "VoxelWeather.hlsli"

FarVertexOut main(uint vertexId : SV_VertexID)
{
    // 格子の 1 点。外周の列は、隣の荒さが違っても すきまが見えないように下へ折る。
    int2 grid = int2(vertexId % FAR_SIDE, vertexId / FAR_SIDE), inside = clamp(grid, 1, FAR_SIDE - 2);
    bool skirt = any(grid != inside);
    FarPoint at = FarPoints[inside.y * FAR_SIDE + inside.x];
    float step = ChunkOrigin.w;
    float west = FarPoints[inside.y * FAR_SIDE + inside.x - 1].height, east = FarPoints[inside.y * FAR_SIDE + inside.x + 1].height;
    float south = FarPoints[(inside.y - 1) * FAR_SIDE + inside.x].height, north = FarPoints[(inside.y + 1) * FAR_SIDE + inside.x].height;
    FarVertexOut result;
    float y = at.height;
#ifdef VOXEL_WATER
    y = at.water;
#endif
    if (skirt) y -= step * 3.0f;
    result.world = float3(ChunkOrigin.x + (inside.x - 1) * step, y, ChunkOrigin.z + (inside.y - 1) * step);
    result.position = mul(float4(result.world, 1.0f), VoxelViewProjection);
    result.normal = normalize(float3(west - east, step * 2.0f, south - north));
    float temperature = (at.ids >> 24) / 127.5f - 1.0f;
    float3 grass = FarTint(at.ground) * SeasonTint(1, result.world.xz, temperature), foliage = FarTint(at.foliage) * SeasonTint(2, result.world.xz, temperature);
    float cover = ((at.ids >> 16) & 255) / 255.0f;
    result.color = FarBlockColor((at.ids & 255) * SURFACES + 1, grass, foliage);
    if (cover > 0.0f) result.color = lerp(result.color, FarBlockColor(((at.ids >> 8) & 255) * SURFACES + 1, grass, foliage) * 0.72f, cover);   // 葉の間の影の分だけ暗い
    result.color = lerp(result.color, float3(0.64f, 0.68f, 0.74f), WeatherSnow(WeatherTemperature(temperature)) * smoothstep(0.55f, 0.8f, result.normal.y) * (1.0f - 0.5f * cover));
    result.depth = at.water - at.height;
    return result;
}
