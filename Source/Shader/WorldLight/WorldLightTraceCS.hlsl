// 点ごとに光線を飛ばし、当たった面をその場で照らして集める。
// 当たった面の跳ね返り光は前回の結果から読むので、回を重ねるほど何度も跳ねた光になる。
#include "../common.hlsl"
#include "../clusteredLightingDefine.h"
#include "../sceneLookDefine.h"
#include "../Material/SceneLook.hlsli"
#include "../Material/WorldLight.hlsli"

Texture3D<snorm float4> VoxelNormal0 : register(t0);
Texture3D<snorm float4> VoxelNormal1 : register(t1);
Texture3D<float3> VoxelEmissive0 : register(t2);
Texture3D<float3> VoxelEmissive1 : register(t3);
StructuredBuffer<CLUSTER_LIGHT> LooseLights : register(t4);
Texture3D<unorm float> Blocks0 : register(t5);
Texture3D<unorm float> Blocks1 : register(t6);
SamplerState WrapSampler : register(s0);

RWTexture3D<float4> Output : register(u0);

struct Hit
{
    bool found;
    uint level;
    int3 cell;
    float3 position;     // 面の手前
    float3 face;
    float distance;
};

float4 VoxelAt(int3 cell, uint level) { return level == 0 ? WorldLightVoxels0.Load(int4(cell, 0)) : WorldLightVoxels1.Load(int4(cell, 0)); }

bool InsideVoxels(float3 position, uint level)
{
    const float3 grid = (position - WorldLightVoxelOrigin[level].xyz) / WorldLightVoxelOrigin[level].w;
    return all(grid > 0.01f) && all(grid < WORLD_LIGHT_VOXELS - 0.01f);
}

// 細かい段から始め、外へ出たら粗い段へ移る。
Hit March(float3 origin, float3 direction, float limit)
{
    Hit hit = (Hit) 0;
    const float3 d = abs(direction) < 1.0e-5f ? 1.0e-5f : direction;
    float travelled = 0.0f;
    [loop]
    for (uint level = 0; level < WORLD_LIGHT_LEVELS; ++level)
    {
        const float3 start = origin + d * travelled;
        if (!InsideVoxels(start, level))
            continue;
        const float size = WorldLightVoxelOrigin[level].w;
        const float3 grid = (start - WorldLightVoxelOrigin[level].xyz) / size;
        int3 cell = (int3) floor(grid);
        const int3 ahead = d > 0.0f ? 1 : 0;
        const float3 inverse = 1.0f / d;
        float3 face = -d;
        float walked = 0.0f;
        [loop]
        for (int step = 0; step < WORLD_LIGHT_VOXELS * 3; ++step)
        {
            // 塊が空なら塊ごと、そうでなければ 1 升ずつ進む。
            const int3 block = cell / WORLD_LIGHT_BLOCK;
            const bool filled = (level == 0 ? Blocks0.Load(int4(block, 0)) : Blocks1.Load(int4(block, 0))) > 0.5f;
            if (filled && step > 0 && VoxelAt(cell, level).a > 0.5f)
            {
                hit.found = true;
                hit.level = level;
                hit.cell = cell;
                hit.face = face;
                hit.distance = travelled + walked;
                hit.position = origin + d * hit.distance + face * size * 0.05f;
                return hit;
            }
            const int stride = filled ? 1 : WORLD_LIGHT_BLOCK;
            const int3 low = filled ? cell : block * WORLD_LIGHT_BLOCK;
            const int3 border = low + ahead * stride;
            const float3 reach = ((float3) border - grid) * inverse;
            const float nearest = min(reach.x, min(reach.y, reach.z));
            const int3 leaves = reach <= nearest ? int3(1, 1, 1) : int3(0, 0, 0);
            cell = clamp((int3) floor(grid + d * nearest), low, low + stride - 1);
            cell = leaves ? border + ahead - 1 : cell;
            face = leaves.x ? float3(-sign(d.x), 0, 0) : leaves.y ? float3(0, -sign(d.y), 0) : float3(0, 0, -sign(d.z));
            walked = nearest * size;
            if (travelled + walked >= limit)
            {
                hit.distance = limit;
                return hit;
            }
            if (any(cell < 0) || any(cell >= WORLD_LIGHT_VOXELS))
                break;
        }
        travelled += walked + size * 0.05f;
    }
    hit.distance = travelled;
    return hit;
}

float3 DirectLight(float3 position, float3 n)
{
    float3 sum = 0.0f;
    const int count = clamp(ActiveLightCount, 0, LIGHT_MAX_COUNT);
    [loop]
    for (int index = 0; index < count; ++index)
    {
        const LIGHT light = Lights[LightSlot(index)];
        // 影のために分けた 2 枚目からは飛ばす。
        if (light.Enable == 0 || light.Dummy > 1 || light.Dummy < -1)
            continue;
        float3 toLight = -light.Direction.xyz;
        float strength = 1.0f, reach = 1.0e4f;
        if (light.LightType == LIGHT_TYPE_POINT || light.LightType == LIGHT_TYPE_SPOT)
        {
            toLight = light.Position.xyz - position;
            reach = length(toLight);
            strength = saturate(1.0f - reach / max(light.Param.x, 0.001f));
            strength *= strength;
            if (light.LightType == LIGHT_TYPE_SPOT)
            {
                const float inner = cos(radians(light.Param.y)), outer = cos(radians(light.Param.z));
                strength *= saturate((dot(toLight / max(reach, 0.001f), normalize(-light.Direction.xyz)) - outer) / max(inner - outer, 0.001f));
            }
        }
        const float3 l = normalize(toLight);
        const float3 color = light.Diffuse.rgb * (saturate(dot(n, l)) * strength);
        if (max(color.r, max(color.g, color.b)) < 0.002f)
            continue;
        if (light.CastShadow != 0 && March(position, l, reach - WorldLightVoxelOrigin[0].w).found)
            continue;
        sum += color;
    }
    [loop]
    for (uint loose = 0; loose < WorldLightCount; ++loose)
    {
        const CLUSTER_LIGHT light = LooseLights[loose];
        const float3 toLight = light.PositionWS - position;
        const float distance = max(length(toLight), 0.001f);
        float strength = saturate(1.0f - distance / max(light.Range, 0.001f));
        strength *= strength;
        if (light.LightType == LIGHT_TYPE_SPOT)
            strength *= saturate((dot(toLight / distance, -light.DirectionWS) - light.SpotCosOuter) / max(light.SpotCosInner - light.SpotCosOuter, 0.001f));
        sum += light.Color * (saturate(dot(n, toLight / distance)) * strength);
    }
    return sum;
}

// 当たった面に届いている間接光。一番近い点だけを読む。
float3 IndirectAt(float3 position, float3 n)
{
    [loop]
    for (uint level = 0; level < WORLD_LIGHT_LEVELS; ++level)
    {
        const float spacing = WorldLightSpacing(level);
        const int3 index = (int3) floor((position + n * spacing * 0.5f) / spacing);
        const int3 local = index - WorldLightProbeBase[level].xyz;
        if (any(local < 0) || any(local >= WorldLightProbeCount))
            continue;
        const WorldLightValue value = WorldLightLoad(WorldLightProbeTexel(index, level));
        if (value.sky.x < 0.0f)
            continue;
        return SampleSkyIrradiance(WrapSampler, n) * (SceneLookAmbient * WorldLightSky(value, n)) + WorldLightBounce(value, n);
    }
    return 0.0f;
}

float3 ShadeHit(Hit hit, float3 direction)
{
    const float3 root = VoxelAt(hit.cell, hit.level).rgb;
    float3 n = hit.level == 0 ? VoxelNormal0.Load(int4(hit.cell, 0)).xyz : VoxelNormal1.Load(int4(hit.cell, 0)).xyz;
    const float3 emissive = hit.level == 0 ? VoxelEmissive0.Load(int4(hit.cell, 0)) : VoxelEmissive1.Load(int4(hit.cell, 0));
    // 薄い壁は表と裏が同じ升目に入る。当たった側を向く面として扱う。
    n = dot(n, direction) > 0.0f ? -n : n;
    n = dot(n, hit.face) < 0.2f ? hit.face : normalize(n);
    return root * root * (DirectLight(hit.position, n) + IndirectAt(hit.position, n)) + emissive;
}

float3 RayDirection(uint index)
{
    // 黄金角の螺旋を、回ごとに回す。すべての点が同じ向きを使うので、点ごとの粒は出ない。
    const float y = 1.0f - (index + 0.5f) * (2.0f / WORLD_LIGHT_RAYS);
    const float angle = index * 2.39996323f;
    const float radius = sqrt(saturate(1.0f - y * y));
    const float3 v = float3(cos(angle) * radius, y, sin(angle) * radius);
    return v + 2.0f * cross(WorldLightRotation.xyz, cross(WorldLightRotation.xyz, v) + WorldLightRotation.w * v);
}

[numthreads(WORLD_LIGHT_GROUP, 1, WORLD_LIGHT_GROUP)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any((int3) id >= WorldLightTraceSize.xyz))
        return;
    const int3 index = WorldLightTraceMin.xyz + (int3) id;
    const int3 texel = WorldLightProbeTexel(index, WorldLightLevel);
    const float3 origin = WorldLightProbePosition(index, WorldLightLevel);
    const int3 step = int3(WORLD_LIGHT_PROBES_X, 0, 0);

    [loop]
    for (uint level = 0; level < WORLD_LIGHT_LEVELS; ++level)
    {
        if (!InsideVoxels(origin, level))
            continue;
        const int3 cell = (int3) floor((origin - WorldLightVoxelOrigin[level].xyz) / WorldLightVoxelOrigin[level].w);
        if (VoxelAt(cell, level).a > 0.5f)
        {
            Output[texel + step * 3] = float4(-1.0f, 0.0f, 0.0f, 0.0f);
            return;
        }
        break;
    }

    WorldLightValue sum = (WorldLightValue) 0;
    [loop]
    for (uint ray = 0; ray < WORLD_LIGHT_RAYS; ++ray)
    {
        const float3 direction = RayDirection(ray);
        const float4 basis = float4(1.0f, direction * 2.0f);
        const Hit hit = March(origin, direction, 1.0e4f);
        if (!hit.found)
        {
            sum.sky += basis;
            continue;
        }
        const float3 light = min(ShadeHit(hit, direction), 32.0f);
        sum.red += basis * light.r;
        sum.green += basis * light.g;
        sum.blue += basis * light.b;
    }
    const float scale = 1.0f / WORLD_LIGHT_RAYS;
    const WorldLightValue old = WorldLightLoad(texel);
    float blend = old.sky.x < 0.0f ? 1.0f : WorldLightBlend;
    if (blend < 1.0f)
    {
        // 灯りが点いた、扉が開いた、など大きく変わった時は早く追いつく。
        const float3 weights = float3(0.3f, 0.6f, 0.1f);
        const float before = dot(float3(old.red.x, old.green.x, old.blue.x), weights) + old.sky.x;
        const float now = (dot(float3(sum.red.x, sum.green.x, sum.blue.x), weights) + sum.sky.x) * scale;
        blend = max(blend, 0.6f * saturate((abs(now - before) / max(max(now, before), 0.05f) - 0.5f) * 4.0f));
    }
    Output[texel] = lerp(old.red, sum.red * scale, blend);
    Output[texel + step] = lerp(old.green, sum.green * scale, blend);
    Output[texel + step * 2] = lerp(old.blue, sum.blue * scale, blend);
    Output[texel + step * 3] = lerp(old.sky, sum.sky * scale, blend);
}
