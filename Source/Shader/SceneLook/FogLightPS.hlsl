// 霧に差す光 (半解像度)。視線に沿って霧の中を進み、影の届いていない所の光だけを足す。
// 出力: rgb = 目に届く光、a = 進んだ距離の View Z。SkyFogPS が深度を見ながら 4x4 平均して重ねる。
//
//   t6 / s1       影の Atlas (ShadowMapPass)
//   t8            SceneDepth
//   t20-t22 / b4  Clustered Light (影を持たない点光源とスポット)
#include "../common.hlsl"
#include "../Material/MaterialFunc.hlsli"

Texture2D<float> FogSceneDepth : register(t8);

static const int FogLightSteps = 20;

// Henyey-Greenstein。ライト色は「白い拡散面の明るさ」なので π 倍し、全方向へ均等 (g = 0) で 0.25 になる。
float FogPhase(float cosine, float g)
{
    float base = max(1.0f + g * g - 2.0f * g * cosine, 1.0e-3f);
    return 0.25f * (1.0f - g * g) / (base * sqrt(base));
}

float FogDensityAt(float height)
{
    float falloff = max(SceneLookFogParams.y, 0.0f);
    return SceneLookFogParams.x * exp(-clamp(falloff * (height - SceneLookFogParams.w), -4.0f, 60.0f));
}

// 太陽の影。空中の点なので、含まれる分割を 1 点ずつ調べる。
float FogCascadeShadow(float3 worldPos, int firstEntry, int cascadeCount, int atlasOffset)
{
    uint atlasWidth, atlasHeight;
    ShadowMap.GetDimensions(atlasWidth, atlasHeight);
    float grid = ceil(sqrt((float) max(ShadowAtlasCount, 1)));
    float2 margin = 0.75f / float2(atlasWidth, atlasHeight);
    float lit = 1.0f;
    [loop]
    for (int c = 0; c < cascadeCount; ++c)
    {
        LIGHT cascade = Lights[LightSlot(min(firstEntry + c, LIGHT_MAX_COUNT - 1))];
        float3 clip = mul(mul(float4(worldPos, 1.0f), cascade.LightView), cascade.LightProjection).xyz;
        float2 uv = float2(clip.x, -clip.y) * 0.5f + 0.5f;
        if (all(uv > 0.0f) && all(uv < 1.0f) && clip.z > 0.0f && clip.z < 1.0f)
        {
            float2 tile = float2((float) ((uint) (atlasOffset + c) % (uint) grid), (float) ((uint) (atlasOffset + c) / (uint) grid));
            float2 atlas = clamp((tile + uv) / grid, tile / grid + margin, (tile + 1.0f) / grid - margin);
            lit = min(lit, ShadowMap.SampleCmpLevelZero(ShadowSampler, atlas, clip.z - 0.0005f));
        }
        if (lit <= 0.0f)
            break;
    }
    return lit;
}

float3 FogPackedLights(float3 worldPos, float3 rayDir, float g)
{
    float3 sum = 0.0f;
    ShadowPCFParams pcf = { 0, 1 };
    int count = clamp(ActiveLightCount, 0, LIGHT_MAX_COUNT);
    int entry = 0;
    int atlasOffset = 0;
    [loop]
    while (entry < count)
    {
        int current = entry;
        int currentAtlas = atlasOffset;
        LIGHT light = Lights[LightSlot(current)];
        int span = ResolvePackedLightEntrySpan(light, current, count);
        entry += span;
        if (light.CastShadow != 0)
            atlasOffset += span;
        if (light.Enable == 0 ||
            (light.LightType == LIGHT_TYPE_POINT && light.Dummy < -1) ||
            (light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM && light.Dummy > 1))
            continue;

        bool directional = light.LightType == LIGHT_TYPE_DIRECTIONAL || light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM;
        float3 L;
        float amount;
        if (directional)
        {
            L = normalize(-light.Direction.xyz);
            amount = SceneLookFogLight.x;
        }
        else
        {
            float3 toLight = light.Position.xyz - worldPos;
            float distance = length(toLight);
            L = toLight / max(distance, 1.0e-3f);
            amount = saturate(1.0f - distance / max(light.Param.x, 1.0e-3f));
            amount *= amount * SceneLookFogLight.y;
            if (light.LightType == LIGHT_TYPE_SPOT)
            {
                float inner = cos(radians(light.Param.y));
                float outer = cos(radians(light.Param.z));
                amount *= saturate((dot(L, normalize(-light.Direction.xyz)) - outer) / max(inner - outer, 1.0e-3f));
            }
        }
        if (amount <= 0.0f)
            continue;
        if (ShouldEvaluateShadow(light))
        {
            if (light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM && light.Dummy == 1)
                amount *= FogCascadeShadow(worldPos, current, span, currentAtlas);
            else
                amount *= EvaluatePackedLocalShadow(worldPos, L, L, 1.0f, light, current, span, pcf);
        }
        sum += light.Diffuse.rgb * (amount * FogPhase(dot(rayDir, L), g));
    }
    return sum;
}

float3 FogClusteredLight(CLUSTER_LIGHT light, float3 worldPos, float3 rayDir, float g)
{
    float3 toLight = light.PositionWS - worldPos;
    float distance = length(toLight);
    float3 L = toLight / max(distance, 1.0e-3f);
    float amount = saturate(1.0f - distance / max(light.Range, 1.0e-3f));
    amount *= amount * SceneLookFogLight.y;
    if (light.LightType == LIGHT_TYPE_SPOT)
        amount *= saturate((dot(L, -light.DirectionWS) - light.SpotCosOuter) / max(light.SpotCosInner - light.SpotCosOuter, 1.0e-3f));
    return light.Color * (amount * FogPhase(dot(rayDir, L), g));
}

float3 FogClusteredLights(float3 worldPos, float3 rayDir, float g)
{
    float3 sum = 0.0f;
    if (ClusterMode == CLUSTER_MODE_OFF)
        return sum;
    uint2 range = uint2(0u, min(ClusterLightCount, (uint) CLUSTER_LIGHT_MAX_COUNT));
    bool listed = ClusterMode != CLUSTER_MODE_BRUTE_FORCE;
    if (listed)
        range = ClusterGrid[ResolveClusterIndex(worldPos)];
    [loop]
    for (uint i = 0; i < range.y; ++i)
    {
        uint index = i;
        if (listed)
            index = ClusterLightIndices[range.x + i];
        sum += FogClusteredLight(ClusterLights[index], worldPos, rayDir, g);
    }
    return sum;
}

float4 main(PS_IN In) : SV_Target
{
    int2 cell = int2(In.Position.xy);
    int2 pixel = min(cell * 2, int2(SceneLookScreen.xy) - 1);
    float depth = FogSceneDepth.Load(int3(pixel, 0));
    float2 uv = (float2(pixel) + 0.5f) * SceneLookScreen.zw;
    float4 relative = mul(float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, min(depth, 0.99999f), 1.0f), SceneLookInvViewProj);
    float3 offset = relative.xyz / relative.w;
    float surface = length(offset);
    float3 dir = offset / max(surface, 1.0e-4f);
    float travel = min(surface, SceneLookFogLight.w);
    float viewZ = travel * abs(mul(float4(dir, 0.0f), View).z);

    // 4x4 で 16 通りにずらし、後段の平均で 320 段相当にする。近くほど細かく刻む。
    static const float Order[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    float jitter = (Order[(cell.y & 3) * 4 + (cell.x & 3)] + 0.5f) / 16.0f;

    float g = clamp(SceneLookFogLight.z, -0.95f, 0.95f);
    float3 light = 0.0f;
    float transmittance = 1.0f;
    [loop]
    for (int step = 0; step < FogLightSteps; ++step)
    {
        float a = (float) step / (float) FogLightSteps;
        float b = (float) (step + 1) / (float) FogLightSteps;
        float t = lerp(a, b, jitter);
        // 距離 = travel * (0.3 t + 0.7 t^2)
        float span = travel * (0.3f + 1.4f * t) / (float) FogLightSteps;
        float3 worldPos = CameraPosition.xyz + dir * (travel * t * (0.3f + 0.7f * t));
        float density = FogDensityAt(worldPos.y);
        float passed = exp(-density * span);
        float3 radiance = FogPackedLights(worldPos, dir, g) + FogClusteredLights(worldPos, dir, g);
        light += radiance * (transmittance * (1.0f - passed));
        transmittance *= passed;
    }
    return float4(min(light, 64.0f), min(viewZ, 60000.0f));
}
