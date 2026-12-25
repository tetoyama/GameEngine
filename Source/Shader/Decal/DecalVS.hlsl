// 箱を 36 頂点で描く。頂点バッファは使わない。
#include "Decal.hlsli"

float4 main(uint id : SV_VertexID) : SV_Position
{
    // 6 面 × 2 三角形。角の番号の bit 0, 1, 2 が x, y, z。外から見て時計回り。
    static const uint corners[36] =
    {
        0, 2, 1, 1, 2, 3,   5, 7, 4, 4, 7, 6,
        4, 6, 0, 0, 6, 2,   1, 3, 5, 5, 3, 7,
        2, 6, 3, 3, 6, 7,   4, 0, 5, 5, 0, 1
    };
    uint corner = corners[id];
    float3 local = float3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1) - 0.5f;
    return mul(mul(float4(local, 1.0f), DecalWorld), DecalViewProjection);
}
