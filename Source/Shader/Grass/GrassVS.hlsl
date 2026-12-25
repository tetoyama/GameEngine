#include "Grass.hlsli"

StructuredBuffer<GrassBlade> Blades : register(t0);
Texture2D GroundTexture : register(t1);

float Hash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float Noise(float2 p)
{
    float2 cell = floor(p), t = frac(p);
    t = t * t * (3.0f - 2.0f * t);
    return lerp(lerp(Hash21(cell), Hash21(cell + float2(1, 0)), t.x),
        lerp(Hash21(cell + float2(0, 1)), Hash21(cell + float2(1, 1)), t.x), t.y);
}

GrassVertex main(uint vertexId : SV_VertexID, uint instance : SV_InstanceID)
{
    GrassBlade blade = Blades[instance];
    float3 traits = float3((blade.shape >> 16) & 0xff, blade.shape >> 24, (blade.look >> 16) & 0xff) / 255.0f;   // 向き, 大きさ, 色
    float lean = (blade.look >> 24) / 255.0f, rank = (blade.look & 0xffff) / 65535.0f;
    float2 slope = (float2(blade.shape & 0xff, (blade.shape >> 8) & 0xff) - 128.0f) / 127.0f;
    float3 ground = float3(slope.x, sqrt(saturate(1.0f - dot(slope, slope))), slope.y);

    // 遠いほど本数を減らし、残りを太くする。減る 1 本は縮みながら消える。
    float distance = length(blade.position - GrassCamera.xyz);
    float share = pow(saturate(GrassLod.x / max(distance, 0.01f)), GrassLod.w);
    float keep = saturate((share - rank) / max(share * 0.25f, 0.001f)) * saturate((GrassCamera.w - distance) / (GrassCamera.w * 0.3f));

    float patch = Noise(blade.position.xz * 0.23f) * 0.65f + Noise(blade.position.xz * 0.9f) * 0.35f;
    float height = GrassShape.x * lerp(1.0f, 0.35f + traits.y * 1.1f, GrassShape.y) * lerp(1.0f, 0.55f + patch * 0.9f, GrassShape.w) * keep;
    float width = GrassShape.z * (0.7f + traits.y * 0.6f) * min(pow(share, -0.6f), 3.5f) * saturate(keep * 3.0f);
    width = max(width, GrassLod.z * distance * 0.9f * saturate(keep * 3.0f));   // 1 画素より細いとちらつく

    float segments = GrassLod.y;
    float t = min((vertexId >> 1) / segments, 1.0f), side = (vertexId & 1) ? 1.0f : -1.0f;
    if (vertexId >= (uint)segments * 2) side = 0.0f;

    float angle = traits.x * 6.2831853f, sine, cosine;
    sincos(angle, sine, cosine);
    float2 facing = float2(sine, cosine), across = float2(cosine, -sine);

    // 先ほど大きく動く: 元の倒れ + 風 (広いうねりと細かい揺れ) + 踏んでいる物
    float2 direction = GrassWind.xy;
    float gust = Noise(blade.position.xz * 0.13f - direction * GrassWind.w * 0.9f);
    float flutter = sin(GrassWind.w * (3.1f + traits.z * 2.0f) + angle * 3.0f + dot(blade.position.xz, direction) * 1.7f);
    float2 bend = facing * (0.12f + lean * 0.45f) + direction * GrassWind.z * (gust * gust * 0.95f + flutter * 0.07f * (0.4f + gust));
    float press = 0.0f;
    [loop]
    for (uint i = 0; i < GrassCounts.x; ++i)
    {
        float2 away = blade.position.xz - GrassPushers[i].xz;
        float reach = length(away), force = saturate(1.0f - reach / GrassPushers[i].w);
        force *= saturate(1.5f - abs(blade.position.y - GrassPushers[i].y));   // 空中や別の階では倒さない
        bend += away / max(reach, 0.01f) * force * 1.6f;
        press = max(press, force);
    }
    float amount = length(bend);
    bend *= min(1.0f, 1.25f / max(amount, 0.001f));
    amount = min(amount, 1.25f);
    height *= 1.0f - press * 0.45f;

    float curve = t * t, rise = t * (1.0f - 0.32f * amount * amount * t);
    float3 world = blade.position;
    world.xz += bend * height * curve;
    world.y += height * rise;
    world.xz += across * side * width * 0.5f * (1.0f - curve * 0.85f);

    // 丸みのある葉の法線。地面の向きへ寄せて、草原全体がなめらかに光を受けるようにする。
    float3 tangent = normalize(float3(bend.x * 2.0f * t, 1.0f, bend.y * 2.0f * t));
    float3 face = normalize(cross(float3(across.x, 0.0f, across.y), tangent));
    if (dot(face, GrassCamera.xyz - world) < 0.0f) face = -face;
    face = normalize(face + float3(across.x, 0.0f, across.y) * side * 0.6f);

    GrassVertex result;
    result.position = mul(float4(world, 1.0f), GrassViewProjection);
    result.world = world;
    result.normal = normalize(lerp(ground, face, 0.35f));
    float dry = saturate(patch * 1.4f - 0.3f) * GrassShape.w;
    float3 tip = lerp(GrassTipColor.rgb, GrassTipColor.rgb * float3(1.25f, 1.02f, 0.72f), dry) * (0.8f + traits.z * 0.4f);
    // 遠くでは 1 本の根元と先を見分けられないので色を 1 つに近づけ、消える手前で地面の色へ移す。
    float far = saturate(distance / GrassCamera.w);
    result.color = lerp(GrassRootColor.rgb, tip, lerp(t, 0.55f, far * 0.6f));
    if (GrassGroundColor.w > 0.5f)
    {
        float3 groundColor = GrassGroundColor.rgb;
        if (GrassGroundColor.w > 1.5f)
        {
            uint columns, rows, levels;
            GroundTexture.GetDimensions(0, columns, rows, levels);
            groundColor *= GroundTexture.Load(int3(0, 0, levels - 1)).rgb;   // 一番小さい段 = 画像全体の平均
        }
        result.color = lerp(result.color, groundColor, smoothstep(0.35f, 0.95f, far) * 0.85f);
    }
    result.height = t;
    return result;
}
