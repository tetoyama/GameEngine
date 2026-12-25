// 環境マップの畳み込み。
//   SceneLookBloom.w == 0 : GGX Prefilter (SceneLookBloom.x = Roughness)
//   SceneLookBloom.w == 1 : 余弦畳み込み (Irradiance / π)
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"

Texture2D Radiance : register(t0);
SamplerState SkyWrapSampler : register(s3);

float2 Hammersley(uint i, uint count)
{
    return float2((float) i / (float) count, (float) reversebits(i) * 2.3283064365386963e-10f);
}

float3 main(PS_IN In) : SV_Target
{
    float3 N = SceneLookUVToDir(In.TexCoord);
    float3 up = abs(N.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 T = normalize(cross(up, N));
    float3 B = cross(N, T);

    uint w, h, levels;
    Radiance.GetDimensions(0, w, h, levels);
    const float texelSolidAngle = 4.0f * PI / ((float) w * (float) h) * 1.5f;
    const bool diffuse = SceneLookBloom.w > 0.5f;
    const float roughness = SceneLookBloom.x;
    const float a = max(roughness * roughness, 0.002f);
    const uint SAMPLE_COUNT = diffuse ? 192u : 96u;

    if (!diffuse && roughness <= 0.001f)
        return Radiance.SampleLevel(SkyWrapSampler, SceneLookClampPole(In.TexCoord, (float) h), 0).rgb;

    float3 sum = 0.0f;
    float weightSum = 0.0f;
    [loop]
    for (uint i = 0; i < SAMPLE_COUNT; ++i)
    {
        float2 xi = Hammersley(i, SAMPLE_COUNT);
        float s, c;
        sincos(xi.x * 2.0f * PI, s, c);
        float3 L;
        float weight;
        float pdf;
        if (diffuse)
        {
            float r = sqrt(xi.y);
            float z = sqrt(max(1.0f - xi.y, 0.0f));
            L = T * (r * c) + B * (r * s) + N * z;
            pdf = max(z, 1.0e-3f) / PI;
            weight = 1.0f;
        }
        else
        {
            float cosTheta = sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
            float sinTheta = sqrt(max(1.0f - cosTheta * cosTheta, 0.0f));
            float3 H = T * (sinTheta * c) + B * (sinTheta * s) + N * cosTheta;
            L = 2.0f * dot(N, H) * H - N;
            weight = dot(N, L);
            if (weight <= 0.0f)
                continue;
            float d = cosTheta * cosTheta * (a * a - 1.0f) + 1.0f;
            pdf = a * a / (PI * d * d) * 0.25f;
        }
        float mip = 0.5f * log2(1.0f / ((float) SAMPLE_COUNT * max(pdf, 1.0e-6f)) / texelSolidAngle) + 1.0f;
        mip = clamp(mip, 0.0f, (float) levels - 2.0f);
        float mipHeight = max((float) h * exp2(-ceil(mip)), 1.0f);
        float3 value = Radiance.SampleLevel(SkyWrapSampler, SceneLookClampPole(SceneLookDirToUV(L), mipHeight), mip).rgb;
        sum += min(value, 200.0f) * weight;
        weightSum += weight;
    }
    sum /= max(weightSum, 1.0e-4f);
    if (diffuse)
    {
        // 8 bit の空の写真は太陽と雲の強い光が切れていて、青だけが残る。
        // そのまま使うと日陰が真っ青になるため、拡散光は彩度を落とす。
        float luma = dot(sum, float3(0.2126f, 0.7152f, 0.0722f));
        sum = lerp(luma.xxx, sum, SceneLookBloom.y);
    }
    return sum;
}
