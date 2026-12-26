// 空から降る物: 雨・雪・木の葉。カメラの周りの箱の中を落ち続け、箱はカメラと一緒に動くので、粒は世界に留まって見える。
// どの粒も風に流される。風上をさかのぼって物に当たる粒は、そこで止まっているはずなので描かない (屋根の下と、壁の陰)。
#include "Voxel.hlsli"
#include "VoxelWeather.hlsli"

Texture2D<float2> RainFloor : register(t4);          // 1 m ごとの、空から見て最初に当たる高さと、葉の茂り (64 m 四方で繰り返す)
struct RainVertex { float4 position : SV_Position; float2 uv : TEXCOORD0; float4 color : COLOR0; nointerpolation uint kind : TEXCOORD1; };
#define RAIN_DROPS 9000                              // VoxelRenderer.cpp の kRainDrops

float2 FloorAt(float2 at) { return RainFloor.Load(int3((int2)floor(at) & 63, 0)); }

// 風上へさかのぼる。run: 1 m 落ちる間に横へ進む距離。
bool Blocked(float3 at, float run)
{
    if (run < 0.05f) return false;
    run = min(run, 1.0f);                            // 強い風は、地面に沿って越えてくる
    [unroll] for (int n = 0; n < 4; ++n)
    {
        float back = 0.7f * (float)(1 << n);
        if (FloorAt(at.xz - VoxelWind.xy * back).x > at.y + back / run + 0.1f) return true;
    }
    return false;
}

RainVertex main(uint vertexId : SV_VertexID)
{
    uint corner = vertexId & 3, index = vertexId >> 2;
    float id = (float)index, time = VoxelCamera.w;
    float2 along = float2(corner & 1, corner >> 1) - 0.5f;
    float3 seed = float3(VoxelHash(float2(id, 1.3f)), VoxelHash(float2(id, 7.9f)), VoxelHash(float2(id, 3.1f)));
    float chance = VoxelHash(float2(id, 23.7f));
    const float3 box = float3(36.0f, 22.0f, 36.0f);
    float wind = VoxelWind.z * 6.0f;                 // 風の速さ (m/s)。VoxelDrift.xy はこの速さで進む
    bool leaf = index >= RAIN_DROPS, snow = !leaf && VoxelHere.y + (chance - 0.5f) * 0.12f < -0.1f;

    float carried = leaf ? 0.55f : snow ? 0.5f : 0.43f, pace = VoxelHash(float2(id, 51.3f));     // 高さの乱数とは分ける (同じだと、ある時刻に粒が 1 枚に並ぶ)
    float speed = leaf ? 0.9f + pace * 0.6f : snow ? 1.5f + pace * 0.9f : 15.0f + pace * 6.0f;
    float3 at = seed * box + float3(VoxelDrift.x * carried, -speed * time, VoxelDrift.y * carried);
    float turn = time * (1.1f + seed.x) + chance * 40.0f;
    if (leaf || snow) at.xz += float2(sin(turn), cos(turn * 0.83f)) * (leaf ? 0.8f : 0.35f);
    at = VoxelCamera.xyz + (frac((at - VoxelCamera.xyz) / box) - 0.5f) * box;

    float2 ground = FloorAt(at.xz);
    float distance = length(at - VoxelCamera.xyz), below = ground.x - at.y, run = wind * carried / speed;
    bool shown = !(ground.x < -9000.0f && at.y > ground.x + 120.0f);
    RainVertex result;
    float3 right, up;
    float2 size;
    result.kind = leaf ? 2 : snow ? 1 : 0;
    float fade = saturate((distance - 0.8f) * 0.7f) * saturate((17.5f - distance) * 0.3f);
    float3 view = normalize(at - VoxelCamera.xyz), flat = normalize(cross(float3(0.0f, 1.0f, 0.0f), view) + float3(1.0e-4f, 0.0f, 0.0f));
    if (leaf)
    {
        // 近くの木の下と風下にだけ舞う。地面に着いた葉は、しばらく寝てから消える。
        bool near_ = ground.y > 0.5f;
        [unroll] for (int n = 0; n < 4 && !near_; ++n) { float back = 1.5f * (float)(n + 1); float2 over = FloorAt(at.xz - VoxelWind.xy * back); near_ = over.y > 0.5f && over.x > at.y; }
        shown = shown && near_ && chance < VoxelHere.z;
        bool landed = ground.y < 0.5f && below > 0.0f;
        if (landed) { shown = shown && below < 1.1f; at.y = ground.x + 0.02f; fade *= saturate((1.1f - below) * 3.0f); }
        float s, c, ps, pc;
        sincos(landed ? chance * 6.28f : turn * 1.7f, s, c);
        sincos(landed ? 0.0f : sin(turn * 2.3f) * 1.2f, ps, pc);
        right = float3(c, 0.0f, s);
        up = float3(-s * pc, ps, c * pc);
        size = 0.13f + 0.06f * seed.x;
    }
    else
    {
        shown = shown && chance < WeatherRain(WeatherField(at.xz), VoxelHere.x);
        if (snow)
        {
            if (below > 0.0f) shown = false;
            right = flat; up = normalize(cross(view, flat));
            size = 0.055f + 0.05f * seed.x;
        }
        else if (below > 0.0f)
        {
            // 地面に当たった粒は、はねる。
            float age = below / 1.6f;
            shown = shown && age < 1.0f && distance < 15.0f;
            at.y = ground.x + 0.05f + age * (1.0f - age) * 0.5f;
            right = flat; up = float3(0.0f, 1.0f, 0.0f);
            size = float2(0.05f + 0.22f * age, 0.03f + 0.05f * (1.0f - age));
            fade *= (1.0f - age) * 1.4f;
        }
        else
        {
            up = normalize(float3(VoxelWind.x * wind * carried, -speed, VoxelWind.y * wind * carried));
            right = normalize(cross(up, view) + float3(1.0e-4f, 0.0f, 0.0f));
            size = float2(0.012f + distance * 0.0013f, 0.55f + 0.35f * seed.x);
        }
    }
    if (shown && Blocked(at, run)) shown = false;
    float3 world = at + right * along.x * size.x + up * along.y * size.y;
    result.position = shown ? mul(float4(world, 1.0f), VoxelViewProjection) : float4(2.0f, 2.0f, 2.0f, 1.0f);
    result.uv = along + 0.5f;
    float3 brown = seed.x < 0.3f ? float3(0.36f, 0.09f, 0.03f) : seed.x < 0.7f ? float3(0.42f, 0.18f, 0.03f) : float3(0.38f, 0.27f, 0.05f);
    result.color = float4(leaf ? lerp(float3(0.09f, 0.18f, 0.04f), brown, saturate(WeatherAutumn() * 1.6f + WeatherBare())) * (0.7f + 0.6f * seed.z) : 1.0f, fade);
    return result;
}
