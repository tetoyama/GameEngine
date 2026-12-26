// 雨粒の筋。Blend は One / SrcAlpha (a = 後ろを残す割合)。
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"
#include "Voxel.hlsli"

SamplerState WrapSampler : register(s3);

float4 main(float4 position : SV_Position, float2 uv : TEXCOORD0, float fade : TEXCOORD1) : SV_Target
{
    float3 light = SampleSkyIrradiance(WrapSampler, float3(0.0f, 1.0f, 0.0f)) + SceneLookSunColor.rgb * saturate(SceneLookSunDirection.y) * 0.25f;
    float cover = (1.0f - abs(uv.x * 2.0f - 1.0f)) * smoothstep(0.0f, 0.5f, uv.y) * fade * 0.55f;
    return float4(light * float3(1.5f, 1.65f, 1.8f) * cover, 1.0f - cover);
}
