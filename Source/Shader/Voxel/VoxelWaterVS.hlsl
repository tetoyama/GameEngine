#define VOXEL_WATER_SURFACE
#include "Voxel.hlsli"
#include "VoxelWater.hlsli"

static const float3 kAxis[3] = { float3(1, 0, 0), float3(0, 1, 0), float3(0, 0, 1) };

WaterVertex main(uint vertexId : SV_VertexID)
{
    uint corner = vertexId & 3;
    VoxelQuad quad = Quads[vertexId >> 2];
    float3 cell = float3(quad.a & 31, (quad.a >> 5) & 1023, (quad.a >> 15) & 31);
    uint face = (quad.a >> 20) & 7, axis = face >> 1, uAxis = axis == 0 ? 2 : 0, vAxis = axis == 1 ? 2 : 1;
    float2 start, size;
    QuadSpan(quad, start, size);
    float3 local = cell + kAxis[axis] * QuadPlane(quad, (face & 1) == 0) + kAxis[uAxis] * (start.x + ((corner & 1) ? size.x : 0.0f)) + kAxis[vAxis] * (start.y + ((corner & 2) ? size.y : 0.0f));
    if ((quad.b & QUAD_MARK) && (axis == 1 || (corner & 2))) local.y -= 0.12f;      // 上に水が続く所は下げない
    if ((quad.a >> 31) && !(corner & 2)) local.y -= 0.12f;                          // 段差の下の、低い水面まで延ばす
    WaterVertex result;
    result.world = local + ChunkOrigin.xyz;
    result.position = mul(float4(result.world, 1.0f), VoxelViewProjection);
    result.sky = ((quad.c >> (corner * 4)) & 15) / 15.0f;
    result.normal = kAxis[axis] * ((face & 1) == 0 ? 1.0f : -1.0f);
    result.far = 0.0f;
    return result;
}
