// 大気の計算で描く空。EnvironmentSourcePS (環境マップ) と SkyFogPS (背景) が共有する。
#ifndef SKY_COMMON_HLSLI
#define SKY_COMMON_HLSLI

static const float kEarthRadius = 6360.0e3f;
static const float kAtmosphereRadius = 6420.0e3f;
static const float3 kRayleigh = float3(5.8e-6f, 13.5e-6f, 33.1e-6f);
static const float kMie = 4.0e-6f;
static const float kRayleighHeight = 8000.0f;
static const float kMieHeight = 1200.0f;

float RaySphereExit(float3 origin, float3 dir, float radius)
{
    float b = dot(origin, dir);
    float c = dot(origin, origin) - radius * radius;
    float d = b * b - c;
    return d < 0.0f ? 0.0f : -b + sqrt(d);
}

// 単一散乱 (Rayleigh + Mie)。dir.y < 0 は地平線の色で返す。
float3 AtmosphereRadiance(float3 dir, float3 sunDir, float haze)
{
    dir.y = max(dir.y, 0.0f);
    dir = normalize(dir);
    const float mieBeta = kMie * lerp(0.5f, 6.0f, saturate(haze));
    const float3 origin = float3(0.0f, kEarthRadius + 200.0f, 0.0f);
    const float viewLength = RaySphereExit(origin, dir, kAtmosphereRadius);

    const int VIEW_STEPS = 20;
    const int LIGHT_STEPS = 6;
    float3 rayleighSum = 0.0f;
    float3 mieSum = 0.0f;
    float opticalR = 0.0f;
    float opticalM = 0.0f;
    float previous = 0.0f;

    [loop]
    for (int i = 0; i < VIEW_STEPS; ++i)
    {
        // 地表の近くを細かく取る。
        float t1 = (float) (i + 1) / (float) VIEW_STEPS;
        float next = viewLength * t1 * t1;
        float stepLength = next - previous;
        float3 p = origin + dir * (previous + stepLength * 0.5f);
        previous = next;
        float height = max(length(p) - kEarthRadius, 0.0f);
        float densityR = exp(-height / kRayleighHeight) * stepLength;
        float densityM = exp(-height / kMieHeight) * stepLength;
        opticalR += densityR;
        opticalM += densityM;

        float lightLength = RaySphereExit(p, sunDir, kAtmosphereRadius);
        float lightStep = lightLength / (float) LIGHT_STEPS;
        float lightR = 0.0f;
        float lightM = 0.0f;
        [loop]
        for (int j = 0; j < LIGHT_STEPS; ++j)
        {
            float3 q = p + sunDir * (lightStep * ((float) j + 0.5f));
            float h = max(length(q) - kEarthRadius, 0.0f);
            lightR += exp(-h / kRayleighHeight) * lightStep;
            lightM += exp(-h / kMieHeight) * lightStep;
        }
        // 地球の影 (日の入り後) は急に切らず薄明を残す。
        float b = dot(p, sunDir);
        float closest = sqrt(max(dot(p, p) - b * b, 0.0f));
        float shadow = b < 0.0f ? smoothstep(kEarthRadius - 12000.0f, kEarthRadius + 2000.0f, closest) : 1.0f;

        float3 tau = kRayleigh * (opticalR + lightR) + mieBeta * 1.1f * (opticalM + lightM);
        float3 attenuation = exp(-tau) * shadow;
        rayleighSum += attenuation * densityR;
        mieSum += attenuation * densityM;
    }

    float mu = dot(dir, sunDir);
    float phaseR = 0.0596831f * (1.0f + mu * mu);
    const float g = 0.76f;
    float phaseM = 0.1193662f * ((1.0f - g * g) * (1.0f + mu * mu)) /
        ((2.0f + g * g) * pow(max(1.0f + g * g - 2.0f * g * mu, 1.0e-4f), 1.5f));
    // 多重散乱の代わりに等方の項を少し足す (地平線と影側が暗く沈みすぎない)。
    float3 color = rayleighSum * kRayleigh * (phaseR + 0.035f) + mieSum * mieBeta * (phaseM + 0.02f);
    return color * 22.0f;
}

float SkyHash(float2 p)
{
    float3 q = frac(float3(p.xyx) * 0.1031f);
    q += dot(q, q.yzx + 33.33f);
    return frac((q.x + q.y) * q.z);
}

float SkyNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = p - i;
    f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    return lerp(
        lerp(SkyHash(i), SkyHash(i + float2(1, 0)), f.x),
        lerp(SkyHash(i + float2(0, 1)), SkyHash(i + float2(1, 1)), f.x), f.y);
}

float SkyFbm(float2 p, int octaves)
{
    float sum = 0.0f;
    float amplitude = 0.5f;
    [loop]
    for (int i = 0; i < octaves; ++i)
    {
        sum += SkyNoise(p) * amplitude;
        p = float2(p.x * 1.6f - p.y * 1.2f, p.x * 1.2f + p.y * 1.6f) + 17.3f;
        amplitude *= 0.5f;
    }
    return sum;
}

float CloudDensity(float2 p, float coverage, int octaves)
{
    float base = SkyFbm(p + SkyFbm(p * 0.7f + 3.1f, 3) * 0.6f, octaves);
    return smoothstep(0.72f - coverage * 0.5f, 0.98f - coverage * 0.42f, base);
}

// 平らな層に雲を置き、太陽側の密度との差で陰影を付ける。rgb: 色、a: 不透明度。
float4 SkyClouds(float3 dir, float3 sunDir, float3 sunLight, float3 skyAmbient, int octaves)
{
    float coverage = saturate(SceneLookGroundColor.a);
    if (coverage <= 0.0f || dir.y <= 0.015f)
        return 0.0f;
    float2 plane = dir.xz / (dir.y + 0.08f);
    float2 p = plane * 0.85f + float2(SceneLookSkyParams.y * 0.004f, SceneLookSkyParams.y * 0.0015f);
    float density = CloudDensity(p, coverage, octaves);
    if (density <= 0.0f)
        return 0.0f;
    float2 toSun = sunDir.xz / max(length(sunDir.xz) + sunDir.y, 0.2f);
    float shade = CloudDensity(p + toSun * 0.10f, coverage, max(octaves - 1, 2)) * 0.6f +
        CloudDensity(p + toSun * 0.24f, coverage, max(octaves - 2, 2)) * 0.4f;
    float light = exp(-shade * 1.7f * SceneLookSkyParams.w);
    float forward = pow(saturate(dot(dir, sunDir)), 12.0f);
    float3 color = skyAmbient * 1.15f + sunLight * light * (0.30f + 0.55f * forward);
    float fade = smoothstep(0.015f, 0.16f, dir.y);
    return float4(color, saturate(density * SceneLookSkyParams.w) * fade);
}

// 大気 + 雲 + 地平線より下。太陽の円盤は含めない。
float3 ProceduralSky(float3 dir, int cloudOctaves, out float cloudAlpha)
{
    float3 sunDir = SceneLookSunDirection.xyz;
    float3 sky = AtmosphereRadiance(dir, sunDir, SceneLookSkyParams.z);
    float3 tint = SceneLookSkyTint.rgb * SceneLookSkyTint.a;
    // 夜に真っ黒にならない下限。
    sky += float3(0.0012f, 0.0018f, 0.0036f);

    float dayLight = smoothstep(-0.08f, 0.25f, sunDir.y);
    float3 sunLight = lerp(float3(1.0f, 0.42f, 0.18f), float3(1.0f, 0.95f, 0.88f), saturate(sunDir.y * 2.5f)) * dayLight * 1.6f;
    float3 ambient = lerp(sky, float3(0.35f, 0.45f, 0.62f) * dayLight, 0.55f);
    float4 clouds = SkyClouds(dir, sunDir, sunLight, ambient, cloudOctaves);
    cloudAlpha = clouds.a;
    float3 color = lerp(sky, clouds.rgb, clouds.a) * tint;

    // 地平線より下は地面の色 (照り返しの近似) へなめらかに変える。
    float below = smoothstep(0.0f, 0.10f, -dir.y);
    float3 ground = SceneLookGroundColor.rgb * (0.08f + 0.9f * dayLight * saturate(sunDir.y + 0.15f)) * SceneLookSkyTint.a;
    return lerp(color, ground, below);
}

#endif // SKY_COMMON_HLSLI
