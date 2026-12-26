#define VOXEL_WATER_SURFACE
#include "Voxel.hlsli"
#include "VoxelWater.hlsli"

static const float3 kAxis[3] = { float3(1, 0, 0), float3(0, 1, 0), float3(0, 0, 1) };

float WaterLevel(uint code) { return code == 15 ? 1.0f : code * (0.88f / 14.0f); }

WaterVertex main(uint vertexId : SV_VertexID)
{
    uint corner = vertexId & 3;
    VoxelQuad quad = Quads[vertexId >> 2];
    float3 cell = float3(quad.a & 31, (quad.a >> 5) & 1023, (quad.a >> 15) & 31);
    uint face = (quad.a >> 20) & 7, axis = face >> 1, uAxis = axis == 0 ? 2 : 0, vAxis = axis == 1 ? 2 : 1;
    float2 start, size;
    QuadSpan(quad, start, size);
    float3 local = cell + kAxis[axis] * QuadPlane(quad, (face & 1) == 0) + kAxis[uAxis] * (start.x + ((corner & 1) ? size.x : 0.0f)) + kAxis[vAxis] * (start.y + ((corner & 2) ? size.y : 0.0f));
    // 角の水面の高さ (VoxelMesh.h の WaterHeight): 0..14 = 満ちた水面 (0.88) までの段、15 = マスの上の面。
    uint code = (quad.c >> (16 + corner * 4)) & 15;
    local.y += WaterLevel(code) - 1.0f;
    WaterVertex result;
    result.world = local + ChunkOrigin.xyz;
    result.position = mul(float4(result.world, 1.0f), VoxelViewProjection);
    result.sky = ((quad.c >> (corner * 4)) & 15) / 15.0f;
    result.normal = kAxis[axis] * ((face & 1) == 0 ? 1.0f : -1.0f);
    if (axis == 1)
    {
        // 坂の傾き。水は低い方へ流れて見える。
        float4 height = float4(WaterLevel((quad.c >> 16) & 15), WaterLevel((quad.c >> 20) & 15), WaterLevel((quad.c >> 24) & 15), WaterLevel((quad.c >> 28) & 15));
        result.normal = normalize(float3((height.x + height.z - height.y - height.w) * 0.5f / size.x, 1.0f, (height.x + height.y - height.z - height.w) * 0.5f / size.y));
    }
    result.far = 0.0f;
    result.block = quad.b & 255;
    return result;
}
