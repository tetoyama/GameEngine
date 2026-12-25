// カメラのポストエフェクトグラフ: 周りの画素を読むノード。PostInfo.x が種類、値は PostOps[0].A。
#include "../common.hlsl"
#include "../postGraphDefine.h"

Texture2D Source : register(t0);
Texture2D Extra : register(t1);
Texture2D Extra2 : register(t2);
Texture2D<float> GDepth : register(t14);
SamplerState LinearClamp : register(s6);

float4 At(float2 uv)
{
    float4 color = Source.SampleLevel(LinearClamp, uv, 0);
    return (color == color) ? clamp(color, 0.0f, 2000.0f) : 0.0f;
}

float LinearDepth(float2 uv)
{
    float d = GDepth.SampleLevel(LinearClamp, uv, 0);
    if (Projection._m33 > 0.5f)
        return (d - Projection._m32) / Projection._m22;
    float denominator = d - Projection._m22;
    return abs(denominator) < 1.0e-6f ? 1.0e6f : Projection._m32 / denominator;
}

float InterleavedNoise(float2 pixel)
{
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

// 向き (A.yz) に沿ったガウスぼかし。A.w = 1 なら均等 (流し撮り)。
float4 Blur(float2 uv)
{
    float2 stepUv = PostOps[0].A.yz * PostOps[0].A.x * float2(1.0f / PostTime.z, 1.0f) / 1080.0f;
    bool flat = PostOps[0].A.w > 0.5f;
    float4 sum = 0.0f;
    float total = 0.0f;
    for (int i = -12; i <= 12; ++i)
    {
        float x = i / 12.0f;
        float weight = flat ? 1.0f : exp(-4.0f * x * x);
        sum += At(uv + stepUv * (flat ? x * 0.5f : x)) * weight;
        total += weight;
    }
    return sum / total;
}

float4 RadialBlur(float2 uv, float2 pixel)
{
    float2 toCenter = PostOps[0].A.yz - uv;
    float offset = InterleavedNoise(pixel) - 0.5f;
    float4 sum = 0.0f;
    for (int i = 0; i < 20; ++i)
        sum += At(uv + toCenter * PostOps[0].A.x * ((i + 0.5f + offset) / 20.0f));
    return sum / 20.0f;
}

float4 Chromatic(float2 uv)
{
    // 端へ行くほど強く、3 色の間もなめらかにつなぐ。
    float2 direction = (uv - 0.5f) * dot(uv - 0.5f, uv - 0.5f) * 4.0f * PostOps[0].A.x;
    float3 sum = 0.0f;
    float3 total = 0.0f;
    for (int i = 0; i < 7; ++i)
    {
        float t = i / 6.0f;
        float3 weight = saturate(1.0f - abs(t - float3(0.0f, 0.5f, 1.0f)) * 2.0f);
        sum += At(uv - direction * (t * 2.0f - 1.0f) * 2.0f).rgb * weight;
        total += weight;
    }
    return float4(sum / total, 1.0f);
}

float4 LensDistortion(float2 uv)
{
    float2 p = (uv - 0.5f) * float2(PostTime.z, 1.0f);
    float r2 = dot(p, p);
    float2 bent = p * (1.0f + PostOps[0].A.x * r2) / max(PostOps[0].A.y, 0.01f);
    float2 target = bent / float2(PostTime.z, 1.0f) + 0.5f;
    float2 inside = step(0.0f, target) * step(target, 1.0f);
    return At(target) * inside.x * inside.y;
}

float4 Sharpen(float2 uv)
{
    float2 t = PostSource.zw;
    float3 center = At(uv).rgb;
    float3 n = At(uv + float2(0, -t.y)).rgb;
    float3 s = At(uv + float2(0, t.y)).rgb;
    float3 w = At(uv + float2(-t.x, 0)).rgb;
    float3 e = At(uv + float2(t.x, 0)).rgb;
    float3 low = min(center, min(min(n, s), min(w, e)));
    float3 high = max(center, max(max(n, s), max(w, e)));
    return float4(clamp(center + (center * 4.0f - n - s - w - e) * PostOps[0].A.x * 0.35f, low, high), 1.0f);
}

float4 Pixelate(float2 uv)
{
    float2 cell = max(PostOps[0].A.x * PostTime.w, 1.0f) * PostScreen.zw;
    float2 corner = floor(uv / cell) * cell;
    // 1 点だけだとちらつくので、四角の中を 4 点で平均する。
    return 0.25f * (At(corner + cell * float2(0.25f, 0.25f)) + At(corner + cell * float2(0.75f, 0.25f)) +
        At(corner + cell * float2(0.25f, 0.75f)) + At(corner + cell * float2(0.75f, 0.75f)));
}

// ぼけの大きさ (0..1)。
float Circle(float depth)
{
    return saturate((abs(depth - PostOps[0].A.x) - PostOps[0].A.y * 0.5f) / max(PostOps[0].A.z, 0.01f));
}

float4 DepthOfField(float2 uv, float2 pixel)
{
    float centerDepth = LinearDepth(uv);
    float centerBlur = Circle(centerDepth);
    float2 radius = PostOps[0].A.w / 1080.0f * float2(1.0f / PostTime.z, 1.0f);
    float3 sum = At(uv).rgb;
    float total = 1.0f;
    float spread = centerBlur;
    float turn = InterleavedNoise(pixel) * 6.2831853f;
    // 黄金角の渦で円盤を埋める。
    for (int i = 1; i <= 40; ++i)
    {
        float r = sqrt(i / 40.0f);
        float s, c;
        sincos(turn + i * 2.39996323f, s, c);
        float2 tap = uv + float2(c, s) * r * radius;
        float depth = LinearDepth(tap);
        float blur = Circle(depth);
        // 奥の画素は、中心のぼけより広くにじまない (手前のくっきりした物の縁を守る)。
        if (depth > centerDepth)
            blur = min(blur, centerBlur * 2.0f);
        float weight = smoothstep(r - 0.15f, r + 0.15f, blur);
        sum += At(tap).rgb * weight;
        total += weight;
        spread = max(spread, depth < centerDepth ? blur * weight : 0.0f);
    }
    return float4(sum / total, spread);
}

// ---- 動きのぼかし (McGuire et al. 2012)。A.x: シャッターの開いている割合、A.y: 最長 (高さに対する割合) ----

// 1 Frame の動き (UV) → 筋の長さ。上限を超えたら向きを保って短くする。
float2 Streak(float2 velocity)
{
    velocity *= PostOps[0].A.x;
    float len = length(velocity * float2(PostTime.z, 1.0f));
    return velocity * min(1.0f, PostOps[0].A.y / max(len, 1.0e-6f));
}

float StreakPixels(float2 streak, float2 size)
{
    return length(streak * size);
}

float4 MotionTile(float2 uv)
{
    float2 best = 0.0f;
    float longest = 0.0f;
    [loop]
    for (int y = 0; y < 8; ++y)
        [loop]
        for (int x = 0; x < 8; ++x)
        {
            float2 streak = Streak(Source.SampleLevel(LinearClamp, uv + (float2(x, y) - 3.5f) * 0.125f * PostScreen.zw, 0).rg);
            float len = StreakPixels(streak, PostSource.xy);
            if (len > longest) { longest = len; best = streak; }
        }
    return float4(best, 0, 1);
}

float4 MotionSpread(float2 uv)
{
    float2 best = 0.0f;
    float longest = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 streak = Source.SampleLevel(LinearClamp, uv + float2(x, y) * PostScreen.zw, 0).rg;
            float len = StreakPixels(streak, PostScreen.xy);
            if (len > longest) { longest = len; best = streak; }
        }
    return float4(best, 0, 1);
}

float4 MotionBlur(float2 uv, float2 pixel)
{
    float4 center = At(uv);
    float noise = InterleavedNoise(pixel) - 0.5f;
    uint w, h;
    Extra.GetDimensions(w, h);
    // 四角の境目が見えないよう、読む位置を少し散らす。
    float2 tile = uv + float2(noise, InterleavedNoise(pixel + 41.0f) - 0.5f) * 0.5f / float2(w, h);
    int2 cell = clamp(int2(tile * float2(w, h)), int2(0, 0), int2(w, h) - 1);
    float2 direction = Extra.Load(int3(cell, 0)).rg;
    float reach = StreakPixels(direction, PostScreen.xy) * 0.5f;
    if (reach < 0.5f)
        return center;

    float centerDepth = LinearDepth(uv);
    float centerLength = max(StreakPixels(Streak(Extra2.SampleLevel(LinearClamp, uv, 0).rg), PostScreen.xy) * 0.5f, 0.5f);
    float soft = centerDepth * 0.03f + 0.05f;
    float total = 1.0f / centerLength;
    float3 sum = center.rgb * total;
    [loop]
    for (int i = 0; i < 16; ++i)
    {
        float t = (i + 0.5f + noise) / 8.0f - 1.0f;
        float2 tap = uv + direction * (t * 0.5f);
        float away = abs(t) * reach;
        float depth = LinearDepth(tap);
        float tapLength = max(StreakPixels(Streak(Extra2.SampleLevel(LinearClamp, tap, 0).rg), PostScreen.xy) * 0.5f, 0.5f);
        float inFront = saturate(1.0f - (depth - centerDepth) / soft);
        float behind = saturate(1.0f - (centerDepth - depth) / soft);
        // 手前の物は自分の筋の分だけ中心へかぶり、奥は中心が動いた分だけ見える。両方速ければ全部混ざる。
        float weight = inFront * saturate(1.0f - away / tapLength) + behind * saturate(1.0f - away / centerLength) +
            2.0f * smoothstep(1.05f, 0.95f, away / min(tapLength, centerLength));
        weight /= tapLength;
        sum += At(tap).rgb * weight;
        total += weight;
    }
    return float4(sum / total, center.a);
}

float4 main(PS_IN In) : SV_Target
{
    float2 uv = In.TexCoord;
    [branch] switch ((int) PostInfo.x)
    {
    case POST_FILTER_BLUR: return Blur(uv);
    case POST_FILTER_RADIAL_BLUR: return RadialBlur(uv, In.Position.xy);
    case POST_FILTER_CHROMATIC: return Chromatic(uv);
    case POST_FILTER_LENS_DISTORTION: return LensDistortion(uv);
    case POST_FILTER_SHARPEN: return Sharpen(uv);
    case POST_FILTER_PIXELATE: return Pixelate(uv);
    case POST_FILTER_DEPTH_OF_FIELD: return DepthOfField(uv, In.Position.xy);
    case POST_FILTER_MOTION_TILE: return MotionTile(uv);
    case POST_FILTER_MOTION_SPREAD: return MotionSpread(uv);
    case POST_FILTER_MOTION_BLUR: return MotionBlur(uv, In.Position.xy);
    case POST_FILTER_LUMINANCE:
    {
        float sum = 0.0f;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                sum += log2(max(dot(At(uv + (float2(x, y) - 1.5f) * 0.25f * PostScreen.zw).rgb, float3(0.2126f, 0.7152f, 0.0722f)), 1.0e-4f));
        return float4(sum / 16.0f, 0, 0, 1);
    }
    case POST_FILTER_REDUCE:
    {
        float sum = 0.0f;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                sum += Source.SampleLevel(LinearClamp, uv + (float2(x, y) - 1.5f) * 0.25f * PostScreen.zw, 0).r;
        return float4(sum / 16.0f, 0, 0, 1);
    }
    case POST_FILTER_ADAPT:
    {
        // 平均の明るさを中間グレーに近づける倍率。Extra は前の Frame の値、B.x は今回進む割合。
        float metered = Source.SampleLevel(LinearClamp, 0.5f, 0).r;
        float wanted = clamp(log2(0.18f) - metered, PostOps[0].A.y, max(PostOps[0].A.z, PostOps[0].A.y));
        float stops = lerp(Extra.SampleLevel(LinearClamp, 0.5f, 0).g, wanted, saturate(PostOps[0].B.x));
        return float4(exp2(stops + PostOps[0].A.x), stops, 0, 1);
    }
    default: return At(uv);
    }
}
