// Script が 1 Frame ごとに並べる箱と札: 落ちている物、手に持った物、落ちる砂、掘っているひび、動く生き物の体。
#include "Voxel.hlsli"

struct VoxelProp { float3 position; float yaw; float3 size; float pitch; uint surface; uint flags; float light; float cut; float4 color; };
StructuredBuffer<VoxelProp> Props : register(t4);
static const float3 kAxis[3] = { float3(1, 0, 0), float3(0, 1, 0), float3(0, 0, 1) };

VoxelVertex main(uint vertexId : SV_VertexID)
{
    // 1 つに 6 枚。札は 1 枚だけを使い、裏からも見える。
    VoxelProp prop = Props[vertexId / 24];
    uint face = (vertexId >> 2) % 6, corner = vertexId & 3, axis = face >> 1, uAxis = axis == 0 ? 2 : 0, vAxis = axis == 1 ? 2 : 1;
    bool positive = (face & 1) == 0, card = (prop.flags & 1) != 0;
    if ((axis == 2) != positive) corner = corner == 1 ? 2 : corner == 2 ? 1 : corner;
    float2 at = float2(corner & 1, corner >> 1);
    float3 normal = kAxis[axis] * (positive ? 1.0f : -1.0f), local = normal * 0.5f + kAxis[uAxis] * (at.x - 0.5f) + kAxis[vAxis] * (at.y - 0.5f);
    if (card) local.z = 0.0f;
    float s, c, ps, pc;
    sincos(prop.yaw, s, c);
    sincos(prop.pitch, ps, pc);
    local *= prop.size;
    local = float3(local.x, local.y * pc - local.z * ps, local.y * ps + local.z * pc);
    normal = float3(normal.x, normal.y * pc - normal.z * ps, normal.y * ps + normal.z * pc);
    local = float3(local.x * c + local.z * s, local.y, -local.x * s + local.z * c);
    normal = float3(normal.x * c + normal.z * s, normal.y, -normal.x * s + normal.z * c);
    VoxelVertex result;
    result.world = prop.position + local;
    result.position = mul(float4(result.world, 1.0f), VoxelViewProjection);
    if ((card && face != 4) || ((prop.flags & 4) && VoxelObject.z == 0))      // 4: 影を落とさない
        result.position = float4(2.0f, 2.0f, 2.0f, 1.0f);
    result.light = float4(1.0f, prop.light, prop.cut, prop.color.a);
    result.tint = float4(prop.color.rgb, 1.0f);
    result.uv = float2((axis == 0) == positive ? 1.0f - at.x : at.x, axis == 1 ? at.y : 1.0f - at.y);
    if (prop.flags & 8)
    {
        // 飛び散るかけら: 絵の 1/16。いつも上から照らされた明るさにする。
        uint piece = (prop.flags >> 8) & 15;
        result.uv = (float2(piece & 3, piece >> 2) + result.uv * 0.998f + 0.001f) * 0.25f;
        normal = float3(0, 1, 0);
    }
    result.normal = normal;
    // flags の 2: surface は画像の番号そのもの。立方体のブロックは、面ごとの画像を選ぶ。
    result.ids = uint4(face, prop.surface + ((prop.flags & 2) || card ? 0u : axis == 1 ? (positive ? 1u : 2u) : 0u), 0, prop.flags);
    return result;
}
