#ifndef MATERIAL_FUNC_HLSLI
#include "MaterialFunc.hlsli"
#endif

// VRM の MToon と同じ考え方の、2 色のトゥーン。人物用。
//   Metallic  = 影の色の濃さ (影の色 = 元の色 × (1 - Metallic))。VRM の標準は 0.36
//   Roughness = 明暗の境目のぼかし (0 でくっきり)。VRM の標準は 0.1
// 落ち影は黒を掛けずに「影の色」を選ぶので、顔や服の色が濁らない。環境光は向きで変えず、のっぺりと当てる。
float4 ShadeMaterial_MToon(MaterialInput materialInput)
{
    ShadowPCFParams pcf;
    pcf.KernelRadius = 2;
    pcf.StepTexel = 1;

    const bool linearScene = SceneLookHas(SCENE_LOOK_FLAG_LINEAR);
    gToonShade = 1.0f - saturate(materialInput.Metallic);
    gToonSoftness = max(saturate(materialInput.Roughness), 0.005f);
    gPhysicalLighting = linearScene;
    materialInput.Metallic = 0.0f;
    materialInput.Roughness = 1.0f;
    LightingResult lighting = ComputeLightingFromMaterialInput(materialInput, pcf);

    float3 ambient = lighting.ambient;
    if (linearScene && SceneLookHas(SCENE_LOOK_FLAG_ENVIRONMENT) &&
        (LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_ENVIRONMENT) == 0u)
    {
        const float3 even = 0.5f * SceneLookAmbient * (
            SampleSkyIrradiance(EnvSampler, float3(0.0f, 1.0f, 0.0f)) +
            SampleSkyIrradiance(EnvSampler, float3(0.0f, -1.0f, 0.0f)));
        ambient = lerp(ambient, even, 0.9f);
    }

    const float3 baseColor = linearScene ? SRGBToLinear(materialInput.baseColor.rgb) : materialInput.baseColor.rgb;
    // 明るい側は面の傾きで暗くならないので、斜めの日差しを受けた床と釣り合う明るさまで下げる (白飛びを防ぐ)。
    const float3 light = lighting.diffuse * (linearScene ? 0.6f : 1.0f) + ambient * (linearScene ? 0.8f : 1.0f);
    float3 color = baseColor * light;
    if (!linearScene)
        color = saturate(color);
    const float3 emissive = (linearScene ? SRGBToLinear(materialInput.Emissive.rgb) : materialInput.Emissive.rgb) * materialInput.Emissive.a;
    return float4(color + emissive, materialInput.baseColor.a);
}
