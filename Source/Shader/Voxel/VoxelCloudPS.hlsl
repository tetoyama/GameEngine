// 立体の雲と、遠くに見える雨の幕。空と霧の後に、全画面で 1 回描く。Blend は One / SrcAlpha (a = 後ろを残す割合)。
// 雲はマスごとの塊 (VoxelCloudMapPS) の角を丸めた形で、中を進みながら、光がどれだけ通るかを足していく。
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"
#include "Voxel.hlsli"
#include "VoxelWeather.hlsli"
#include "VoxelCloud.hlsli"

Texture2D<float> SceneDepth : register(t6);
Texture2D<float> CloudMap : register(t8);
SamplerState ClampSampler : register(s1);
SamplerState WrapSampler : register(s3);

// その点の雲の濃さ (0..1)。y は雲の底から測った高さ (厚さを 1 とする)。
float CloudDensity(float2 at, float y, float detail)
{
    if (y <= 0.0f || y >= 1.0f) return 0.0f;
    // マスの間を、角だけ丸くなるように混ぜる。混ぜ方をぼかしの位置で作り、1 回で読む。
    float2 place = (at - VoxelDrift.zw) / VoxelCloud.z - 0.5f, cell = floor(place), inside = smoothstep(0.12f, 0.88f, place - cell);
    float height = CloudMap.SampleLevel(ClampSampler, (cell - CloudMapCorner() + 0.5f + inside) / CLOUD_MAP, 0.0f);
    if (height <= 0.02f) return 0.0f;
    height -= (VoxelNoise(at * 0.16f + y * 5.0f) * 0.6f + VoxelNoise(at.yx * 0.37f - y * 9.0f) * 0.4f) * 0.16f * detail;
    float foot = 0.22f * saturate(1.0f - height * 2.2f);
    return smoothstep(0.0f, 0.14f, height - y) * smoothstep(0.0f, 0.10f, y - foot);
}

float4 main(float4 position : SV_Position) : SV_Target
{
    float depth = SceneDepth.Load(int3(position.xy, 0));
    float4 world = mul(float4(position.xy * VoxelScreen.xy * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), min(depth, 0.99999f), 1.0f), VoxelInverse);
    float3 ray = world.xyz / world.w - VoxelCamera.xyz;
    float reach = length(ray);
    ray /= reach;
    if (depth >= 0.99999f) reach = 1.0e6f;

    float3 sky = SampleSkyIrradiance(WrapSampler, float3(0.0f, 1.0f, 0.0f)), sun = SceneLookSunColor.rgb, toSun = normalize(SceneLookSunDirection.xyz);
    float storm = saturate(VoxelSeason.y);
    float4 result = float4(0.0f, 0.0f, 0.0f, 1.0f);

    // ---- 雲。高さ VoxelCloud.x から VoxelCloud.y の厚さの層を、マスを順にたどる。
    float base = VoxelCloud.x, thick = VoxelCloud.y, size = VoxelCloud.z;
    float near_ = 0.0f, far_ = min(reach, 3200.0f);
    if (abs(ray.y) > 1.0e-4f)
    {
        float a = (base - VoxelCamera.y) / ray.y, b = (base + thick - VoxelCamera.y) / ray.y;
        near_ = max(near_, min(a, b));
        far_ = min(far_, max(a, b));
    }
    else if (VoxelCamera.y < base || VoxelCamera.y > base + thick) far_ = -1.0f;
    if (VoxelCloud.w > 0.0f && near_ < far_)
    {
        // 層の中を進む。遠いほど大またで、雲の中では細かく。
        float span = far_ - near_, big = max(span / 56.0f, 5.0f), noise = frac(52.9829189f * frac(dot(position.xy, float2(0.06711056f, 0.00583715f))));
        float at = near_ + big * noise, left = 1.0f, front = 0.0f, weight = 0.0f;
        float3 light = 0.0f;
        float up = saturate(toSun.y * 4.0f + 0.2f), facing = saturate(dot(ray, toSun));
        float3 toLight = normalize(float3(toSun.x, max(toSun.y, 0.25f), toSun.z)) * 9.0f;
        [loop] for (int n = 0; n < 72 && at < far_; ++n)
        {
            float3 p = VoxelCamera.xyz + ray * at;
            float y = (p.y - base) / thick, detail = saturate(1.4f - at * 0.0012f);
            float density = CloudDensity(p.xz, y, detail), stride = density > 0.0f ? min(big, 7.0f + at * 0.006f) : big;
            if (density > 0.0f)
            {
                float shade = 0.0f;
                [unroll] for (int k = 1; k <= 3; ++k) { float3 q = p + toLight * k; shade += CloudDensity(q.xz, (q.y - base) / thick, 0.0f); }
                float direct = exp(-shade * 0.75f), high = saturate(y * 1.25f);
                float3 color = sky * (0.62f + 0.62f * high) + sun * up * (direct * (0.42f + 0.20f * high) + direct * pow(facing, 8.0f) * 0.6f + 0.06f);
                float gone = 1.0f - exp(-density * stride * 0.085f);
                light += color * gone * left;
                front += at * gone * left;
                weight += gone * left;
                left *= 1.0f - gone;
                if (left < 0.02f) break;
            }
            at += stride;
        }
        if (weight > 0.0f)
        {
            float away = front / weight, cover = smoothstep(3200.0f, 1300.0f, away);
            light *= lerp(1.0f, 0.5f, storm * storm) / max(weight, 1.0e-3f);
            cover *= saturate(weight * 1.02f);
            result = float4(light * cover, 1.0f - cover);
        }

    }

    // ---- 遠くの雨の幕: 雲の下を通る間に、降っている所をどれだけ抜けるか。
    if (storm > 0.0f && VoxelWaterColor.w <= 0.0f)
    {
        float end = min(reach, 1900.0f), jitter = VoxelHash(position.xy * 0.71f), rain = 0.0f, last = 90.0f;
        if (ray.y > 1.0e-3f) end = min(end, max(base - VoxelCamera.y, 0.0f) / ray.y);
        [loop] for (int n = 0; n < 12; ++n)
        {
            float t = 90.0f + (end - 90.0f) * pow((n + jitter) / 12.0f, 1.6f);
            if (end <= 90.0f) break;
            rain += WeatherRain(WeatherField(VoxelCamera.xz + ray.xz * t), VoxelHere.x) * max(t - last, 0.0f);
            last = t;
        }
        float veil = 1.0f - exp(-rain * 0.002f);
        float3 color = sky * (VoxelHere.y < -0.1f ? 0.95f : 0.62f) + sun * 0.03f;
        result.rgb = result.rgb * (1.0f - veil) + color * veil;
        result.a *= 1.0f - veil;
    }
    return result;
}
