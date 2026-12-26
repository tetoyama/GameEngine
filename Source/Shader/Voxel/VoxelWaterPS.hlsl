// 水面: 波、屈折して見える底、深さで吸われる光、空と周りの映り込み、太陽のきらめき。
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"
#include "VoxelFar.hlsli"
#include "VoxelWater.hlsli"

Texture2D SceneColorCopy : register(t5);
Texture2D ScenePosition : register(t6);
SamplerState ClampSampler : register(s1);
SamplerState WrapSampler : register(s3);

// 向きの違う波を重ねた傾き。遠いほど細かい波を消す。
float2 WaveSlope(float2 p, float time, float distance)
{
    float2 slope = 0.0f;
    float frequency = 0.55f, amplitude = 0.034f, angle = 0.4f;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float2 direction;
        sincos(angle, direction.y, direction.x);
        float phase = dot(p, direction) * frequency + time * sqrt(9.8f * frequency) * 0.55f + VoxelNoise(p * frequency * 0.11f + i * 7.1f) * 9.0f;
        slope += direction * cos(phase) * amplitude * saturate(1.6f - distance * frequency * 0.006f);
        frequency *= 1.55f;
        amplitude *= 0.92f;
        angle += 2.21f;
    }
    return slope * VoxelWater.w;
}

// 光る液体 (溶岩): ブロックの絵がゆっくり流れ、冷えた所は黒い皮になる。透けない。
float3 Molten(WaterVertex input, VoxelSurface surface, float2 downhill)
{
    float texels = VoxelLook.x > 0.0f ? VoxelLook.x : 32.0f, time = VoxelCamera.w;
    float2 at = input.world.xz, flow = 0.0f;
    float fall = length(downhill), crust = 1.0f;
    if (input.normal.y < 0.5f) { at = float2(dot(input.world.xz, 1.0f), -input.world.y); flow = float2(0.0f, -0.55f); crust = 0.55f; }
    else if (fall > 1.0e-3f) { flow = -downhill / fall * (0.12f + 0.3f * saturate(fall * 2.0f)); crust = 0.8f; }
    float2 snapped = (floor(at * texels) + 0.5f) / texels;
    float lod = log2(max(length(fwidth(at)) * texels, 1.0f));
    float3 sum = 0.0f;
    // 流れる絵を 2 枚、半分ずらして入れ替える。
    [unroll] for (int i = 0; i < 2; ++i)
    {
        float phase = frac(time * 0.25f + i * 0.5f), weight = 1.0f - abs(phase * 2.0f - 1.0f);
        float2 place = (floor((snapped - flow * (phase - 0.5f) * 4.0f) * texels) + 0.5f) / texels + i * 5.0f;
        float3 color = VoxelToLinear(BlockColor.SampleLevel(BlockSampler, float3(place / surface.tile, surface.layer), lod).rgb) * surface.color;
        float shine = BlockDetail.SampleLevel(BlockSampler, float3(place / surface.tile, surface.layer), lod).w;
        float drift = VoxelNoise(place * 0.55f + time * 0.05f) * 0.65f + VoxelNoise(place * 1.7f - time * 0.08f) * 0.35f;
        float heat = smoothstep(0.30f, 0.68f, drift + (shine - 0.6f) * 0.35f + (1.0f - crust) * 0.35f);
        float3 cold = float3(0.055f, 0.022f, 0.016f) + color * 0.05f;
        sum += lerp(cold, color * shine * surface.light * 0.75f, heat) * weight;
    }
    return sum;
}

float4 main(WaterVertex input) : SV_Target
{
    if (input.far > 0.5f && FarHidden(input.world.xz)) discard;
    float3 toCamera = VoxelCamera.xyz - input.world;
    float distance = length(toCamera);
    float3 V = toCamera / max(distance, 1.0e-3f);
    bool below = V.y < 0.0f && input.normal.y > 0.5f;     // 水の中から見上げている

    float3 N = input.normal;
    float2 downhill = 0.0f, flow = 0.0f;
    float rapid = 0.0f;                                  // 流れの速さ (0..1)
    if (input.normal.y > 0.5f && input.far < 0.5f)
    {
        downhill = -input.normal.xz / input.normal.y;    // 高さの傾き
        float fall = length(downhill);
        rapid = saturate(fall * 2.5f);
        flow = fall > 1.0e-3f ? -downhill / fall * (0.4f + rapid) : 0.0f;
    }
    VoxelSurface surface = Surfaces[input.block * SURFACES + (input.normal.y > 0.5f ? 1 : 0)];
    if (input.far < 0.5f && surface.light > 0.0f) return float4(Molten(input, surface, downhill), 1.0f);
    if (N.y > 0.5f)
    {
        float2 at = VoxelLook.y > 0.0f && distance < 40.0f ? (floor(input.world.xz * VoxelLook.y) + 0.5f) / VoxelLook.y : input.world.xz;
        float2 slope;
        if (rapid > 0.0f)
        {
            // 流れ: 模様を下流へずらす。ずらし過ぎて歪む前に、半分ずれたもう 1 枚と入れ替える。
            float phase = frac(VoxelCamera.w * 0.7f), other = frac(phase + 0.5f);
            float2 a = WaveSlope(at - flow * phase * 2.2f, VoxelCamera.w * 0.4f, distance), b = WaveSlope(at - flow * other * 2.2f + 3.7f, VoxelCamera.w * 0.4f, distance);
            slope = lerp(a, b, abs(phase * 2.0f - 1.0f)) * (1.0f + rapid * 1.5f) + downhill;
        }
        else slope = WaveSlope(at, VoxelCamera.w, distance);
        if (VoxelLook.w > 0.0f)
        {
            // 水面の雨粒の波紋。
            float2 drop = floor(input.world.xz * 1.5f), inside = frac(input.world.xz * 1.5f) - 0.5f;
            float age = frac(VoxelCamera.w * 1.3f + VoxelHash(drop) * 7.0f), ring = length(inside) - age * 0.5f;
            slope += normalize(inside + 1.0e-4f) * exp(-ring * ring * 260.0f) * (1.0f - age) * 0.3f * VoxelLook.w * input.sky * saturate(1.5f - distance * 0.03f);
        }
        N = normalize(float3(-slope.x, 1.0f, -slope.y));
    }
    else
    {
        float2 fallAt = float2(dot(input.world.xz, float2(1.0f, 1.0f)) * 1.7f, input.world.y * 0.5f + VoxelCamera.w * 2.4f);   // 滝
        N = normalize(N + float3(0.0f, VoxelNoise(fallAt) - 0.5f, VoxelNoise(fallAt + 9.0f) - 0.5f) * 0.5f);
    }
    if (below) N = -N;

    float2 uv = input.position.xy * VoxelScreen.xy;
    float4 behind = ScenePosition.Load(int3(input.position.xy, 0));
    float thickness = behind.w > 0.5f ? length(behind.xyz - input.world) : 400.0f;
    float2 bend = N.xz * saturate(thickness * 0.35f) * 0.055f / (1.0f + distance * 0.02f);
    float2 refracted = saturate(uv + bend);
    float4 bent = ScenePosition.SampleLevel(ClampSampler, refracted, 0);
    // 手前の物を拾ったら曲げない。
    if (bent.w > 0.5f && dot(bent.xyz - input.world, V) > 0.05f) refracted = uv;
    else thickness = bent.w > 0.5f ? length(bent.xyz - input.world) : 400.0f;
    float3 bottom = SceneColorCopy.SampleLevel(ClampSampler, refracted, 0).rgb;

    float sky = input.sky * input.sky;
    float3 sunDirection = SceneLookSunDirection.xyz;
    float3 ambient = SampleSkyIrradiance(WrapSampler, float3(0.0f, 1.0f, 0.0f)) * sky;
    float daylight = saturate(sunDirection.y * 1.4f + 0.1f) * sky;
    float3 scatter = VoxelWaterColor.rgb * (ambient * 0.9f + SceneLookSunColor.rgb * daylight * 0.32f);
    float3 color;
    if (below)
    {
        // 水中のかすみは画面全体の Pass が付ける。水面では外の景色だけを通す。
        color = SceneColorCopy.SampleLevel(ClampSampler, saturate(uv + N.xz * 0.06f), 0).rgb;
        float leave = saturate(1.0f - pow(saturate(1.0f - abs(dot(N, V))) * 1.35f, 4.0f));
        color = lerp(scatter, color, leave);
    }
    else
    {
        float3 absorb = exp(-VoxelWater.xyz * thickness);
        color = bottom * absorb + scatter * (1.0f - exp(-thickness * 0.16f));

        float3 R = reflect(-V, N);
        R.y = abs(R.y);
        float NdotV = saturate(dot(N, V));
        float rough = saturate(0.04f + distance * 0.00012f);
        float fresnel = 0.02f + 0.98f * pow(1.0f - NdotV, 5.0f) * (1.0f - rough * 0.6f);
        float3 mirror = SampleSkySpecular(WrapSampler, normalize(R), rough) * sky;
        // 画面に見えている岸や山を映す。
        float reach = 1.5f;
        float hit = 0.0f;
        float3 seen = 0.0f;
        [loop] for (int i = 0; i < 26; ++i)
        {
            float3 p = input.world + R * reach;
            float4 clip = mul(float4(p, 1.0f), VoxelViewProjection);
            if (clip.w <= 0.0f) break;
            float2 at = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
            if (any(at < 0.0f) || any(at > 1.0f)) break;
            float4 surface = ScenePosition.SampleLevel(ClampSampler, at, 0);
            if (surface.w > 0.5f)
            {
                float gap = length(p - VoxelCamera.xyz) - length(surface.xyz - VoxelCamera.xyz);
                if (gap > 0.0f && gap < reach * 0.32f + 0.8f && surface.y > input.world.y - 0.2f)
                {
                    float2 edge = smoothstep(0.0f, 0.08f, at) * smoothstep(1.0f, 0.92f, at);
                    seen = SceneColorCopy.SampleLevel(ClampSampler, at, 0).rgb;
                    hit = edge.x * edge.y;
                    break;
                }
            }
            reach *= 1.24f;
        }
        mirror = lerp(mirror, seen, hit);
        color = lerp(color, mirror, fresnel);

        float3 H = normalize(V + sunDirection);
        float gloss = lerp(1400.0f, 260.0f, saturate(distance / 700.0f));
        color += SceneLookSunColor.rgb * pow(saturate(dot(N, H)), gloss) * gloss * 0.012f * fresnel * daylight * (1.0f - hit);
        // 岸と段差の泡。両隣が深い物 (水面から出た草の茎) の周りには付けない。
        float wide = clamp(0.09f / max(length(ddx(input.world)), 1.0e-5f), 2.0f, 80.0f) * VoxelScreen.x;
        float4 left = ScenePosition.SampleLevel(ClampSampler, uv - float2(wide, 0.0f), 0), right = ScenePosition.SampleLevel(ClampSampler, uv + float2(wide, 0.0f), 0);
        float deep = min(left.w > 0.5f ? length(left.xyz - input.world) : 400.0f, right.w > 0.5f ? length(right.xyz - input.world) : 400.0f);
        float foam = saturate(1.0f - max(thickness, deep) * 1.7f) * smoothstep(0.35f, 0.75f, VoxelNoise(input.world.xz * 3.1f + VoxelCamera.w * 0.35f)) * (1.0f - input.far);
        // 急な流れの白い筋。
        if (rapid > 0.25f)
        {
            float2 along = normalize(flow + 1.0e-5f), p = float2(dot(input.world.xz, float2(-along.y, along.x)) * 5.0f, dot(input.world.xz, along) * 1.1f - VoxelCamera.w * 1.8f);
            foam = max(foam, smoothstep(0.55f, 0.85f, VoxelNoise(p)) * saturate(rapid * 1.4f - 0.3f));
        }
        if (input.normal.y < 0.5f)
        {
            // 滝の白い筋。ブロックの絵と同じ画素の細かさにそろえる。
            float2 fall = float2(dot(input.world.xz, 1.0f), input.world.y + VoxelCamera.w * 4.0f);
            if (VoxelLook.y > 0.0f) fall = (floor(fall * VoxelLook.y) + 0.5f) / VoxelLook.y;
            foam = smoothstep(0.5f, 0.78f, VoxelNoise(fall * float2(8.0f, 1.3f)) * 0.65f + VoxelNoise(fall * float2(3.1f, 0.5f) + 5.0f) * 0.35f) * 0.75f;
        }
        color = lerp(color, (ambient + SceneLookSunColor.rgb * daylight * 0.35f) * 0.75f, foam * 0.6f);
    }
    return float4(color, 1.0f);
}
