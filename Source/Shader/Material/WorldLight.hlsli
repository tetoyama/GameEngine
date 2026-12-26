// =======================================================================
//
// WorldLight.hlsli
//
// 場面全体の間接光を読む (Deferred Lighting / Forward 共通)。契約は worldLightDefine.h。
//
// =======================================================================
#ifndef WORLD_LIGHT_HLSLI
#define WORLD_LIGHT_HLSLI

#ifndef WORLD_LIGHT_DEFINE_H
#include "../worldLightDefine.h"
#endif

Texture3D<float4> WorldLightProbes : register(t28);
Texture3D<float4> WorldLightVoxels0 : register(t29);
Texture3D<float4> WorldLightVoxels1 : register(t30);
SamplerState WorldLightSampler : register(s5);

struct WorldLightValue
{
    float4 red, green, blue;   // 跳ね返り光
    float4 sky;                // 空の見える割合
};

static const int3 WorldLightProbeCount = int3(WORLD_LIGHT_PROBES_X, WORLD_LIGHT_PROBES_Y, WORLD_LIGHT_PROBES_Z);

float WorldLightSpacing(uint level) { return level == 0 ? WorldLightProbeSpacing.x : WorldLightProbeSpacing.y; }

// 世界で通しの番号 → テクスチャの場所 (輪のように使い回す)。
int3 WorldLightProbeTexel(int3 index, uint level)
{
    const int3 local = index & (WorldLightProbeCount - 1);     // 数は 2 のべき乗
    return int3(local.x, local.y + (int) level * WORLD_LIGHT_PROBES_Y, local.z);
}

float3 WorldLightProbePosition(int3 index, uint level) { return ((float3) index + 0.5f) * WorldLightSpacing(level); }

WorldLightValue WorldLightLoad(int3 texel)
{
    WorldLightValue value;
    value.red = WorldLightProbes.Load(int4(texel, 0));
    value.green = WorldLightProbes.Load(int4(texel + int3(WORLD_LIGHT_PROBES_X, 0, 0), 0));
    value.blue = WorldLightProbes.Load(int4(texel + int3(WORLD_LIGHT_PROBES_X * 2, 0, 0), 0));
    value.sky = WorldLightProbes.Load(int4(texel + int3(WORLD_LIGHT_PROBES_X * 3, 0, 0), 0));
    return value;
}

float WorldLightSky(WorldLightValue value, float3 n) { return saturate(value.sky.x + dot(value.sky.yzw, n)); }

float3 WorldLightBounce(WorldLightValue value, float3 n)
{
    return max(float3(
        value.red.x + dot(value.red.yzw, n),
        value.green.x + dot(value.green.yzw, n),
        value.blue.x + dot(value.blue.yzw, n)), 0.0f);
}

// 升目の詰まり具合 (0..1)。升目の間は滑らかにつなぐ。
float WorldLightSolid(float3 position, uint level)
{
    const float3 uvw = (position - WorldLightVoxelOrigin[level].xyz) / (WorldLightVoxelOrigin[level].w * WORLD_LIGHT_VOXELS);
    return level == 0
        ? WorldLightVoxels0.SampleLevel(WorldLightSampler, uvw, 0).a
        : WorldLightVoxels1.SampleLevel(WorldLightSampler, uvw, 0).a;
}

// 周りの 8 点を、間に壁がある点を除いて足す。戻り値は重みの合計。
float WorldLightCorners(float3 position, float3 n, uint level, float3 start, int3 first, float3 local, float scale, inout WorldLightValue value)
{
    float total = 0.0f;
    [loop]
    for (uint corner = 0; corner < 8; ++corner)
    {
        const int3 offset = int3(corner & 1, (corner >> 1) & 1, corner >> 2);
        const int3 index = first + offset;
        const int3 texel = WorldLightProbeTexel(index, level);
        const float4 sky = WorldLightProbes.Load(int4(texel + int3(WORLD_LIGHT_PROBES_X * 3, 0, 0), 0));
        if (sky.x < 0.0f)      // 壁の中の点
            continue;
        const float3 toProbe = WorldLightProbePosition(index, level) - start;
        const float3 share = lerp(1.0f - local, local, (float3) offset);
        float weight = max(share.x * share.y * share.z, 1.0e-4f);
        // 面の裏側の点は使わない。
        const float facing = dot(normalize(WorldLightProbePosition(index, level) - position), n) * 0.5f + 0.5f;
        weight *= facing * facing + 0.02f;
        float open = 1.0f;
        [unroll]
        for (int step = 1; step <= 3; ++step)
            open *= saturate(1.25f - 1.25f * WorldLightSolid(start + toProbe * (step * 0.25f), level));
        weight *= (open * open + 1.0e-5f) * scale;

        const WorldLightValue probe = WorldLightLoad(texel);
        value.red += probe.red * weight;
        value.green += probe.green * weight;
        value.blue += probe.blue * weight;
        value.sky += sky * weight;
        total += weight;
    }
    return total;
}

// position の面に届く光。戻り値は使える重み (範囲の端で 0)。
float WorldLightGather(float3 position, float3 n, uint level, out WorldLightValue value)
{
    value = (WorldLightValue) 0;
    const float spacing = WorldLightSpacing(level);
    const float cell = WorldLightVoxelOrigin[level].w;

    // 範囲の端の 2 点分で消える。
    const float3 place = position / spacing - 0.5f;
    const float3 inside = min(place - (float3) WorldLightProbeBase[level].xyz,
        (float3) (WorldLightProbeBase[level].xyz + WorldLightProbeCount - 1) - place) - 1.0f;
    const float edge = saturate(min(inside.x, min(inside.y, inside.z)) * 0.5f);
    if (edge <= 0.0f)
        return 0.0f;

    // 面の升目から出てから読む。見えている点とカメラの間は必ず空いているので、部屋の角でも視線の側へずらせば壁の外へ出ない。
    const float3 toCamera = CameraPosition.xyz - position;
    const float distance = max(length(toCamera), 1.0e-3f);
    const float3 away = n * cell * 0.7f + toCamera * (min(cell * 0.9f, distance * 0.5f) / distance);

    float total = 0.0f;
    // 使える点が周りに無い狭い所では、さらに離れた所の点を借りる。
    [loop]
    for (uint attempt = 0; attempt < 3 && total < 0.15f; ++attempt)
    {
        const float scale = saturate(1.0f - total / 0.15f);     // 足りている所から借りる所へ、境目なくつなぐ
        const float3 start = position + away * (attempt + 1.0f);
        const float3 grid = start / spacing - 0.5f;
        const int3 first = (int3) floor(grid);
        const float3 local = grid - (float3) first;
        total += WorldLightCorners(position, n, level, start, first, local, scale, value);
    }
    // 周りの点がすべて壁の中なら、光の届かない狭い所とみなす (0 のまま)。
    total = max(total, 1.0e-10f);
    value.red /= total;
    value.green /= total;
    value.blue /= total;
    value.sky /= total;
    return edge;
}

WorldLightValue WorldLightLerp(WorldLightValue a, WorldLightValue b, float t)
{
    WorldLightValue value;
    value.red = lerp(a.red, b.red, t);
    value.green = lerp(a.green, b.green, t);
    value.blue = lerp(a.blue, b.blue, t);
    value.sky = lerp(a.sky, b.sky, t);
    return value;
}

// 範囲の外は、空がすべて見える所とみなす。
WorldLightValue WorldLightAt(float3 position, float3 n)
{
    WorldLightValue value = (WorldLightValue) 0;
    value.sky.x = 1.0f;
    WorldLightValue wide, fine;
    const float fineWeight = WorldLightGather(position, n, 0, fine);
    if (fineWeight < 1.0f)
    {
        const float wideWeight = WorldLightGather(position, n, 1, wide);
        value = WorldLightLerp(value, wide, wideWeight);
    }
    return WorldLightLerp(value, fine, fineWeight);
}

#endif // WORLD_LIGHT_HLSLI
