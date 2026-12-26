// カメラが水の中にある時の、全画面のかすみ。Blend は One / SrcAlpha。
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"
#include "Voxel.hlsli"

Texture2D<float> SceneDepth : register(t6);          // 水面も入っている
SamplerState WrapSampler : register(s3);

float4 main(float4 position : SV_Position) : SV_Target
{
    float depth = SceneDepth.Load(int3(position.xy, 0));
    float4 world = mul(float4(position.xy * VoxelScreen.xy * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), depth, 1.0f), VoxelInverse);
    float distance = min(length(world.xyz / world.w - VoxelCamera.xyz), 300.0f);
    if (VoxelWaterColor.w > 1.5f)      // 溶岩の中: ほとんど見えない
    {
        float thin = exp(-distance * 2.2f);
        return float4(VoxelWaterColor.rgb * (1.0f - thin), thin);
    }
    float3 light = SampleSkyIrradiance(WrapSampler, float3(0.0f, 1.0f, 0.0f)) * 0.9f + SceneLookSunColor.rgb * saturate(SceneLookSunDirection.y) * 0.3f;
    float keep = exp(-distance * VoxelWater.y * 0.35f);
    return float4(VoxelWaterColor.rgb * light * (1.0f - keep), keep);
}
