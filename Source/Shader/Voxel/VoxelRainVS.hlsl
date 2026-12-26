// 雨: カメラの周りの箱の中を落ち続ける、細い板。箱はカメラと一緒に動き、粒は世界に留まって見える。屋根の下には降らない。
#include "Voxel.hlsli"

Texture2D<float> RainFloor : register(t4);           // 1 m ごとの、空から見て最初に当たる高さ (64 m 四方で繰り返す)
struct RainVertex { float4 position : SV_Position; float2 uv : TEXCOORD0; float fade : TEXCOORD1; };

RainVertex main(uint vertexId : SV_VertexID)
{
    uint corner = vertexId & 3;
    float id = (float)(vertexId >> 2);
    float3 seed = float3(VoxelHash(float2(id, 1.3f)), VoxelHash(float2(id, 7.9f)), VoxelHash(float2(id, 3.1f)));
    const float3 box = float3(36.0f, 22.0f, 36.0f);
    float speed = 15.0f + seed.y * 6.0f;
    float3 fall = float3(VoxelWind.x * VoxelWind.z * 2.6f, -speed, VoxelWind.y * VoxelWind.z * 2.6f);
    float3 at = seed * box + fall * VoxelCamera.w;
    at = VoxelCamera.xyz + (frac((at - VoxelCamera.xyz) / box) - 0.5f) * box;
    float3 along = normalize(fall), side = normalize(cross(along, at - VoxelCamera.xyz) + float3(1.0e-4f, 0.0f, 0.0f));
    float distance = length(at - VoxelCamera.xyz), longer = 0.55f + 0.35f * seed.x;
    float3 world = at + side * ((corner & 1) ? 0.5f : -0.5f) * (0.012f + distance * 0.0013f) + along * ((corner & 2) ? 0.5f : -0.5f) * longer;
    RainVertex result;
    result.position = mul(float4(world, 1.0f), VoxelViewProjection);
    float ground = RainFloor.Load(int3((int2)floor(at.xz) & 63, 0));
    if (at.y - longer * 0.5f < ground || at.y > ground + 120.0f && ground < -9000.0f) result.position = float4(2.0f, 2.0f, 2.0f, 1.0f);
    result.uv = float2(corner & 1, corner >> 1);
    result.fade = saturate((distance - 0.8f) * 0.7f) * saturate((17.5f - distance) * 0.3f);
    return result;
}
