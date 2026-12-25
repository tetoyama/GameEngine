// 遠景: 高さと色だけの格子 (VoxelMesh.h の FarVertex)。64 x 64 マス + 外側 1 列。
#define VOXEL_FAR
#include "Voxel.hlsli"

struct FarPoint { float height; float water; uint ground; uint foliage; uint ids; };
#ifndef VOXEL_FAR_TREES
StructuredBuffer<FarPoint> FarPoints : register(t0);
#endif
Texture2D<float> FarMask : register(t4);        // 1 = 近くのチャンクが描いている (256 x 256 チャンクで一周)

#define FAR_SIDE (67)

struct FarVertexOut
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : NORMAL0;
    float3 color : COLOR0;
    float depth : TEXCOORD1;                    // 水の深さ
};

float3 FarTint(uint packed) { return float3(packed & 255, (packed >> 8) & 255, (packed >> 16) & 255) / 127.5f; }

// 近くと同じ画像の、平均の色。
float3 FarBlockColor(uint surfaceIndex, float3 grass, float3 foliage)
{
    VoxelSurface surface = Surfaces[surfaceIndex];
    float3 color = VoxelToLinear(BlockColor.SampleLevel(BlockSampler, float3(0.5f, 0.5f, surface.layer), 9.0f).rgb) * surface.color;
    return color * (surface.tint == 2 ? foliage : surface.tint == 0 ? 1.0f : grass);
}

bool FarCovered(float2 xz)
{
    int2 chunk = int2(floor(xz / 16.0f)) - int2(VoxelScreen.zw);
    if (any(abs(chunk) > 120)) return false;
    return FarMask.Load(int3(int2(floor(xz / 16.0f)) & 255, 0)) > 0.5f;
}

// 近くのチャンクの縁の内側へ 1.5 m だけ入り込ませて、すきまを見せない。
bool FarHidden(float2 xz)
{
    return FarCovered(xz + float2(1.5f, 1.5f)) && FarCovered(xz + float2(-1.5f, 1.5f)) && FarCovered(xz + float2(1.5f, -1.5f)) && FarCovered(xz + float2(-1.5f, -1.5f));
}
