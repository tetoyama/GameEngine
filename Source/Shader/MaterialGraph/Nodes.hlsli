// =======================================================================
//
// Nodes.hlsli
//
// 材質グラフのノードの計算。1 ノード = 1 関数。
// 名前と引数の並びは Engine/Scene/MaterialGraph/MaterialNodeTypes.h の code と合わせる。
//
// =======================================================================
#ifndef MATERIAL_GRAPH_NODES_HLSLI
#define MATERIAL_GRAPH_NODES_HLSLI

float3 MG_SafeNormalize(float3 v)
{
    return v * rsqrt(max(dot(v, v), 1.0e-12f));
}

float MG_Divide(float a, float b) { return abs(b) < 1.0e-6f ? 0.0f : a / b; }
float2 MG_Divide(float2 a, float2 b) { return float2(MG_Divide(a.x, b.x), MG_Divide(a.y, b.y)); }
float3 MG_Divide(float3 a, float3 b) { return float3(MG_Divide(a.xy, b.xy), MG_Divide(a.z, b.z)); }
float4 MG_Divide(float4 a, float4 b) { return float4(MG_Divide(a.xy, b.xy), MG_Divide(a.zw, b.zw)); }

// ---- 画像 ----
void MG_Image(Texture2D image, SamplerState s, float2 uv, out float3 rgb, out float r, out float gr, out float b, out float a)
{
    float4 color = image.Sample(s, uv);
    rgb = color.rgb;
    r = color.r;
    gr = color.g;
    b = color.b;
    a = color.a;
}

void MG_NormalMap(Texture2D image, SamplerState s, float2 uv, float strength, out float3 normal)
{
    float2 xy = image.Sample(s, uv).xy * 2.0f - 1.0f;
    normal = normalize(float3(xy * strength, sqrt(saturate(1.0f - dot(xy, xy)))));
}

void MG_Triplanar(Texture2D image, SamplerState s, float3 position, float3 worldNormal, float tiling, float sharpness,
    out float3 rgb, out float r, out float gr, out float b, out float a)
{
    float3 weight = pow(max(abs(worldNormal), 1.0e-4f), max(sharpness, 0.01f));
    weight /= weight.x + weight.y + weight.z;
    float3 at = position * tiling;
    // 横の面は画像の上を +Y にそろえる。
    float4 color = image.Sample(s, float2(at.z, -at.y)) * weight.x
        + image.Sample(s, at.xz) * weight.y
        + image.Sample(s, float2(at.x, -at.y)) * weight.z;
    rgb = color.rgb;
    r = color.r;
    gr = color.g;
    b = color.b;
    a = color.a;
}

// 後ろに描かれた画面。offset と blur は画面の高さに対する割合。返すのは Emissive と同じ「表示の色 x 明るさ」。
float3 MG_SceneColor(SamplerState s, float2 offset, float blur)
{
#ifdef MATERIAL_GRAPH_SCENE_COLOR
    float width, height, levels;
    MG_SceneCopy.GetDimensions(0, width, height, levels);
    if (width < 1.0f)
        return 0.0f;
    float2 size = float2(width, height);
    float2 center = MG_PixelPosition + offset * height;
    float radius = clamp(blur, 0.0f, 0.5f) * height;
    // 点の間隔に合わせて縮小した段を読み、少ない点でもむらを出さない。
    float level = clamp(log2(max(radius * 0.35f, 1.0f)), 0.0f, levels - 1.0f);
    float2 inset = exp2(ceil(level)) * 0.5f;   // 材質の Sampler は繰り返すので、画面の端は自分で止める
    float3 sum = 0.0f;
    float total = 0.0f;
    int count = radius < 0.5f ? 1 : 24;
    [loop]
    for (int i = 0; i < count; ++i)
    {
        float along = count == 1 ? 0.0f : sqrt((i + 0.5f) / count);
        float sine, cosine;
        sincos(i * 2.3999632f, sine, cosine);
        float weight = exp(-2.0f * along * along);
        float2 at = clamp(center + float2(cosine, sine) * along * radius, inset, size - inset);
        sum += MG_SceneCopy.SampleLevel(s, at / size, level).rgb * weight;
        total += weight;
    }
    float3 color = max(sum / total, 0.0f);
    float strength = max(max(color.r, max(color.g, color.b)), 1.0f);
    return SceneLookHas(SCENE_LOOK_FLAG_LINEAR) ? LinearToSRGB(color / strength) * strength : color;
#else
    return 0.0f;
#endif
}

float2 MG_Flipbook(float2 uv, float columns, float rows, float frame)
{
    columns = max(floor(columns), 1.0f);
    rows = max(floor(rows), 1.0f);
    float index = floor(frame);
    index -= floor(index / (columns * rows)) * columns * rows;
    return (saturate(uv) + float2(index - floor(index / columns) * columns, floor(index / columns))) / float2(columns, rows);
}

// ---- UV ----
float2 MG_Rotate(float2 uv, float degrees, float2 center)
{
    float s, c;
    sincos(radians(degrees), s, c);
    float2 p = uv - center;
    return float2(p.x * c - p.y * s, p.x * s + p.y * c) + center;
}

void MG_Polar(float2 uv, float2 center, out float2 polar, out float radius, out float angle)
{
    float2 p = uv - center;
    radius = length(p) * 2.0f;
    angle = atan2(p.y, p.x + (abs(p.x) + abs(p.y) < 1.0e-6f ? 1.0e-6f : 0.0f)) / 6.2831853f + 0.5f;
    polar = float2(radius, angle);
}

float2 MG_Twirl(float2 uv, float strength, float2 center)
{
    float2 p = uv - center;
    float s, c;
    sincos(strength * length(p), s, c);
    return float2(p.x * c - p.y * s, p.x * s + p.y * c) + center;
}

float2 MG_Parallax(GraphInput g, float2 uv, float height, float depth)
{
    // 位置と UV の微分から、見る向きを UV の向きへ直す。
    float3 dp1 = ddx(g.worldPosition);
    float3 dp2 = ddy(g.worldPosition);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);
    float3 p1 = cross(g.worldNormal, dp1);
    float3 p2 = cross(dp2, g.worldNormal);
    float det = dot(dp1, p2);
    if (abs(det) < 1.0e-20f)
        return uv;
    float3 gradU = (p2 * duv1.x + p1 * duv2.x) / det;
    float3 gradV = (p2 * duv1.y + p1 * duv2.y) / det;
    float facing = max(dot(g.viewDirection, g.worldNormal), 0.25f);
    float3 along = g.viewDirection - g.worldNormal * dot(g.viewDirection, g.worldNormal);
    return uv + float2(dot(gradU, along), dot(gradV, along)) * ((height - 0.5f) * depth / facing);
}

// ---- 色 ----
float3 MG_ColorAdjust(float3 color, float hue, float saturation, float contrast, float brightness)
{
    // 灰色の軸のまわりに回す。
    float s, c;
    sincos(radians(hue), s, c);
    const float3 axis = 0.57735027f;
    color = color * c + cross(axis, color) * s + axis * dot(axis, color) * (1.0f - c);
    float gray = dot(color, float3(0.299f, 0.587f, 0.114f));
    color = lerp(gray.xxx, color, saturation);
    return max((color - 0.5f) * contrast + 0.5f, 0.0f) * brightness;
}

float3 MG_Blend(float3 base, float3 top, uint mode)
{
    if (mode == 1) return base * top;
    if (mode == 2) return base + top;
    if (mode == 3) return 1.0f - (1.0f - base) * (1.0f - top);
    if (mode == 4) return base < 0.5f ? 2.0f * base * top : 1.0f - 2.0f * (1.0f - base) * (1.0f - top);
    if (mode == 5) return min(base, top);
    if (mode == 6) return max(base, top);
    if (mode == 7) return abs(base - top);
    return top;
}

float3 MG_Gradient(float t, float3 low, float3 middle, float3 high, float center)
{
    center = clamp(center, 0.001f, 0.999f);
    t = saturate(t);
    return t < center ? lerp(low, middle, t / center) : lerp(middle, high, (t - center) / (1.0f - center));
}

// ---- 模様 ----
float MG_Hash(float2 p)
{
    uint2 q = uint2(int2(p)) * uint2(1597334673u, 3812015801u);
    uint n = (q.x ^ q.y) * 1597334673u;
    n ^= n >> 15;
    return (float)(n & 0xffffffu) / 16777215.0f;
}

float MG_Hash(float3 p)
{
    uint3 q = uint3(int3(p)) * uint3(1597334673u, 3812015801u, 2798796415u);
    uint n = (q.x ^ q.y ^ q.z) * 1597334673u;
    n ^= n >> 15;
    return (float)(n & 0xffffffu) / 16777215.0f;
}

float MG_ValueNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = p - i;
    f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    return lerp(
        lerp(MG_Hash(i), MG_Hash(i + float2(1, 0)), f.x),
        lerp(MG_Hash(i + float2(0, 1)), MG_Hash(i + float2(1, 1)), f.x), f.y);
}

float MG_ValueNoise(float3 p)
{
    float3 i = floor(p);
    float3 f = p - i;
    f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float4 near = float4(MG_Hash(i), MG_Hash(i + float3(1, 0, 0)), MG_Hash(i + float3(0, 1, 0)), MG_Hash(i + float3(1, 1, 0)));
    float4 far = float4(MG_Hash(i + float3(0, 0, 1)), MG_Hash(i + float3(1, 0, 1)), MG_Hash(i + float3(0, 1, 1)), MG_Hash(i + float3(1, 1, 1)));
    float4 z = lerp(near, far, f.z);
    float2 y = lerp(z.xy, z.zw, f.y);
    return lerp(y.x, y.y, f.x);
}

// 細かい模様を detail 段 (1 - 8) 重ねる。重ねる位置をずらして、格子のそろいを隠す。
float MG_Noise2(float2 p, float detail)
{
    float sum = 0.0f, weight = 0.5f, total = 0.0f;
    int count = clamp((int)detail, 1, 8);
    [loop]
    for (int i = 0; i < count; ++i)
    {
        sum += MG_ValueNoise(p) * weight;
        total += weight;
        weight *= 0.5f;
        p = float2(p.x * 1.6f - p.y * 1.2f, p.x * 1.2f + p.y * 1.6f) + 17.3f;
    }
    return sum / total;
}

float MG_Noise3(float3 p, float detail)
{
    float sum = 0.0f, weight = 0.5f, total = 0.0f;
    int count = clamp((int)detail, 1, 8);
    [loop]
    for (int i = 0; i < count; ++i)
    {
        sum += MG_ValueNoise(p) * weight;
        total += weight;
        weight *= 0.5f;
        p = float3(p.x * 1.6f - p.z * 1.2f, p.y * 2.0f, p.x * 1.2f + p.z * 1.6f) + 17.3f;
    }
    return sum / total;
}

void MG_Voronoi(float2 uv, float scale, float phase, out float nearest, out float edge, out float cell)
{
    float2 p = uv * scale;
    float2 base = floor(p);
    float2 f = p - base;
    float first = 8.0f, second = 8.0f;
    cell = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 at = float2(x, y);
            float2 seed = float2(MG_Hash(base + at), MG_Hash(base + at + 57.0f));
            float2 to = at + 0.5f + 0.45f * sin(phase + seed * 6.2831853f) - f;
            float d = length(to);
            if (d < first)
            {
                second = first;
                first = d;
                cell = seed.x;
            }
            else
                second = min(second, d);
        }
    }
    nearest = first;
    edge = second - first;
}

float MG_Checker(float2 p)
{
    float2 i = floor(p);
    float sum = i.x + i.y;
    return sum - floor(sum * 0.5f) * 2.0f;
}

void MG_Bricks(float2 uv, float2 count, float gap, float shift, out float mask, out float cell)
{
    float2 p = uv * count;
    float row = floor(p.y);
    p.x += (row - floor(row * 0.5f) * 2.0f) * shift;
    float2 f = frac(p);
    float2 size = max(fwidth(uv * count), 1.0e-5f);
    float2 inside = min(f, 1.0f - f) / size - gap * 0.5f / size;
    mask = saturate(min(inside.x, inside.y) + 0.5f);
    cell = MG_Hash(floor(p));
}

float MG_Stripes(float2 uv, float count, float degrees, float width)
{
    float s, c;
    sincos(radians(degrees), s, c);
    float p = (uv.x * c + uv.y * s) * count;
    float distance = 0.5f * width - abs(frac(p) - 0.5f);
    return saturate(distance / max(fwidth(p), 1.0e-5f) + 0.5f);
}

float MG_Dots(float2 uv, float count, float radius, float softness)
{
    float d = length(frac(uv * count) - 0.5f);
    float soft = max(softness, 1.0e-4f);
    return 1.0f - smoothstep(radius - soft, radius + soft, d);
}

// ---- 表面 ----
float MG_Fresnel(GraphInput g, float3 normal, float power)
{
    return pow(saturate(1.0f - saturate(dot(MG_SafeNormalize(normal), g.viewDirection))), max(power, 0.01f));
}

float3 MG_NormalBlend(float3 a, float3 b)
{
    return MG_SafeNormalize(float3(a.xy + b.xy, a.z * b.z));
}

float3 MG_NormalStrength(float3 normal, float strength)
{
    return MG_SafeNormalize(float3(normal.xy * strength, normal.z));
}

// 画面の微分から、高さの傾きを面の上の傾きへ直す。depth は高さ 1 の時の盛り上がり (m)。
float3 MG_HeightToNormal(GraphInput g, float height, float depth)
{
    float3 dp1 = ddx(g.worldPosition);
    float3 dp2 = ddy(g.worldPosition);
    float dh1 = ddx(height) * depth;
    float dh2 = ddy(height) * depth;
    float3 r1 = cross(dp2, g.worldNormal);
    float3 r2 = cross(g.worldNormal, dp1);
    float det = dot(dp1, r1);
    float3 slope = (r1 * dh1 + r2 * dh2) * (abs(det) < 1.0e-20f ? 0.0f : 1.0f / det);
    float3 world = MG_SafeNormalize(g.worldNormal - slope);
    return MG_WorldToTangent(g, world);
}

void MG_Dissolve(float pattern, float amount, float width, out float opacity, out float edge)
{
    float keep = pattern - amount * (1.0f + width) + width;
    opacity = keep >= width || amount <= 0.0f ? 1.0f : keep > 0.0f ? 1.0f : 0.0f;
    edge = amount <= 0.0f ? 0.0f : saturate(1.0f - keep / max(width, 1.0e-4f));
}

#endif
