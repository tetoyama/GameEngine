// R: 半解像度 AO を深度を見ながら 4x4 平均し、全解像度へ拡大する (4x4 の回転パターンを消す)。
// G: 太陽の接触影。影の Atlas では粗くて出ない、物と物が触れる所の短い影を、深度をたどって足す。
#include "ScreenSpace.hlsli"

Texture2D<float2> HalfOcclusion : register(t0);
Texture2D<float> SceneDepth : register(t1);
Texture2D SceneNormal : register(t2);

float ContactShadow(int2 pixel, float z, float slope)
{
    if ((SceneLookFlags & SCENE_LOOK_FLAG_CONTACT) == 0u || z > 60.0f)
        return 1.0f;
    float3 L = normalize(mul(float4(SceneLookSunDirection.xyz, 0.0f), View).xyz);
    float3 N = ViewNormal(SceneNormal.Load(int3(pixel, 0)).xyz);
    float facing = dot(N, L);
    if (facing <= 0.0f)
        return 1.0f;
    const int STEPS = 14;
    // 遠くでは同じ長さが 1 画素より短くなるので、少しだけ伸ばす。
    float reach = SceneLookIndirect.z * clamp(z / 8.0f, 1.0f, 4.0f);
    float3 start = ViewPosition(float2(pixel) + 0.5f, z) + N * (0.0015f * z + 0.004f);
    float3 stride = L * (reach / (float) STEPS);
    float jitter = frac(52.9829189f * frac(dot(float2(pixel), float2(0.06711056f, 0.00583715f))));
    float bias = 0.001f * z + 0.002f + slope * 1.5f;    // 斜めに見える面が、自分自身を影にしないように
    float thickness = bias + reach * 0.35f + 0.02f;
    [loop]
    for (int index = 0; index < STEPS; ++index)
    {
        float t = (float) index + 0.3f + jitter * 0.7f;
        float3 at = start + stride * t;
        if (at.z <= 0.01f)
            break;
        int2 p = int2(ViewToPixel(at));
        if (any(p < 0) || any(p >= int2(SceneLookScreen.xy)))
            break;
        if (all(p == pixel))
            continue;
        float behind = at.z - ViewZ(SceneDepth.Load(int3(p, 0)));
        if (behind > bias && behind < thickness)
        {
            float along = t / (float) STEPS;
            float amount = SceneLookIndirect.w * (1.0f - along * along) * (1.0f - saturate(z / 20.0f - 2.0f)) * saturate(facing * 5.0f);
            return 1.0f - saturate(amount);
        }
    }
    return 1.0f;
}

float2 main(PS_IN In) : SV_Target
{
    int2 pixel = int2(In.Position.xy);
    float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth >= 1.0f)
        return 1.0f;
    float z = ViewZ(depth);
    // 面の傾きの分は同じ面とみなす。
    float zx = ViewZ(SceneDepth.Load(int3(min(pixel.x + 1, (int) SceneLookScreen.x - 1), pixel.y, 0)));
    float zy = ViewZ(SceneDepth.Load(int3(pixel.x, min(pixel.y + 1, (int) SceneLookScreen.y - 1), 0)));
    float slope = min(max(abs(zx - z), abs(zy - z)), z * 0.02f);
    float tolerance = z * 0.004f + slope * 5.0f + 0.002f;

    uint w, h;
    HalfOcclusion.GetDimensions(w, h);
    float2 center = (float2(pixel) + 0.5f) * 0.5f;
    int2 base = int2(floor(center - 0.5f)) - 1;
    float sum = 0.0f;
    float weightSum = 0.0f;
    [unroll]
    for (int y = 0; y < 4; ++y)
    {
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            int2 p = clamp(base + int2(x, y), int2(0, 0), int2(w, h) - 1);
            float2 value = HalfOcclusion.Load(int3(p, 0));
            float weight = exp(-abs(value.y - z) / tolerance) + 1.0e-4f;
            sum += value.x * weight;
            weightSum += weight;
        }
    }
    return float2(sum / weightSum, ContactShadow(pixel, z, slope));
}
