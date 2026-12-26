#include "../commonDefine.h"
#include "Voxel.hlsli"
#include "VoxelWeather.hlsli"

// 拡大しても画素の境目がくっきり残り、斜めから見てもちらつかない位置。
float2 PixelUv(float2 uv, float size, float2 dx, float2 dy)
{
    float2 texel = uv * size, seam = floor(texel + 0.5f), width = max((abs(dx) + abs(dy)) * size, 1.0e-5f);
    return (seam + clamp((texel - seam) / width, -0.5f, 0.5f)) / size;
}

float4 VoxelSample(Texture2DArray image, float2 uv, float layer, float2 dx, float2 dy)
{
    return image.SampleGrad(BlockSampler, float3(VoxelLook.x > 0.0f ? PixelUv(uv, VoxelLook.x, dx, dy) : uv, layer), dx, dy);
}

VoxelOutput main(VoxelVertex input, bool front : SV_IsFrontFace)
{
    VoxelSurface surface = Surfaces[input.ids.y];
    float3 normal = input.normal, tangent, up;
    float2 uv;
#ifdef VOXEL_CARDS
    uv = input.uv;
    tangent = normalize(cross(float3(0, 1, 0), normal) + float3(1.0e-4f, 0, 0));
    up = cross(normal, tangent);
#else
    uint axis = input.ids.x >> 1;
    if (axis == 0) { uv = float2(input.world.z, -input.world.y - input.light.w); tangent = float3(0, 0, 1); up = float3(0, 1, 0); }
    else if (axis == 1) { uv = input.world.xz; tangent = float3(1, 0, 0); up = float3(0, 0, -1); }
    else { uv = float2(input.world.x, -input.world.y - input.light.w); tangent = float3(1, 0, 0); up = float3(0, 1, 0); }
    float2 plane = uv;
    bool lying = (input.ids.w & 1024) != 0;          // 横に寝た丸太の樹皮
    if (lying) uv = uv.yx;
    uv /= surface.tile;
    float groove = 1.0f;
    if (VoxelLook.y > 0.0f)
    {
        // 影も明かりも、画像の 1 画素ごとに同じ値にする。画素より小さく見える遠くでは、もとの位置へ戻す。
        float2 dx = ddx(plane), dy = ddy(plane), shift = (floor(plane * VoxelLook.y) + 0.5f) / VoxelLook.y - plane;
        shift *= saturate(2.0f - 1.5f * VoxelLook.y * max(length(dx), length(dy)));
        float area = dx.x * dy.y - dx.y * dy.x;
        float2 move = abs(area) > 1.0e-12f ? float2(shift.x * dy.y - shift.y * dy.x, dx.x * shift.y - dx.y * shift.x) / area : 0.0f;
        move = clamp(move, -64.0f, 64.0f);
        input.light.xyz = saturate(input.light.xyz + ddx(input.light.xyz) * move.x + ddy(input.light.xyz) * move.y);
        input.world += axis == 0 ? float3(0.0f, -shift.y, shift.x) : axis == 1 ? float3(shift.x, 0.0f, shift.y) : float3(shift.x, -shift.y, 0.0f);
    }
    float relief = 0.0f;                             // かぶさる縁の厚み
    if (input.ids.w & 512)
    {
        // いくつもの縁のうち、一番奥まで届いている物を残す。縁の出入りは画素ごとに決める。
        float grid = VoxelLook.x > 0.0f ? VoxelLook.x : 32.0f, reach = -1.0f;
        float2 at = frac(axis == 0 ? input.world.zy : axis == 1 ? input.world.xz : input.world.xy);
        at = (floor(at * grid) + 0.5f) / grid;
        float2 cell = floor(axis == 0 ? input.world.zy : axis == 1 ? input.world.xz : input.world.xy) + dot(floor(input.world + input.normal * 0.5f), abs(input.normal)) * 17.0f;
        float2 along = floor((cell + at) * grid);
        [unroll] for (uint side = 0; side < 4; ++side)
        {
            if (!(input.ids.w & (1u << side))) continue;
            bool across = side < 2;
            float inside = across ? (side & 1 ? 1.0f - at.x : at.x) : (side & 1 ? 1.0f - at.y : at.y), run = across ? along.y : along.x;
            float jag = VoxelHash(float2(run, side + cell.x * 3.0f + cell.y * 7.0f)) * 0.45f + VoxelNoise(float2(run * 0.37f, side * 9.0f + dot(cell, 1.7f))) * 0.75f;
            reach = max(reach, surface.spill * (0.35f + jag) - inside);
        }
        [unroll] for (uint corner = 0; corner < 4; ++corner)
        {
            if (!(input.ids.w & (16u << corner))) continue;
            float2 inside = float2(corner & 1 ? 1.0f - at.x : at.x, corner & 2 ? 1.0f - at.y : at.y);
            reach = max(reach, surface.spill * (0.45f + 0.5f * VoxelHash(along)) - length(inside));
        }
        if (reach <= 0.0f) discard;
        relief = saturate(1.0f - reach * grid);
    }
    else if (input.ids.w & 256)
    {
        // 仲間のいない側の縁だけを、枠の絵にする。両隣はいて斜めだけいない角にも、四角く付ける。
        float2 at = frac(axis == 0 ? input.world.zy : axis == 1 ? input.world.xz : input.world.xy);
        if (VoxelLook.x > 0.0f) at = (floor(at * VoxelLook.x) + 0.5f) / VoxelLook.x;
        uint2 upper = at >= 0.5f ? 1u : 0u;
        float2 inside = min(at, 1.0f - at);
        bool2 open = bool2(!(input.ids.w & (1u << upper.x)), !(input.ids.w & (4u << upper.y)));
        float distance = min(open.x ? inside.x : 1.0f, open.y ? inside.y : 1.0f);
        if (!open.x && !open.y && !(input.ids.w & (16u << (upper.x + upper.y * 2)))) distance = max(inside.x, inside.y);
        if (distance < surface.edge) surface.layer = Surfaces[input.ids.y / SURFACES * SURFACES + 4].layer;
        groove = 1.0f - 0.45f * saturate(1.0f - abs(distance - surface.edge) * 28.0f);
    }
#endif
    float2 dx = ddx(uv), dy = ddy(uv);
    int turned = 0;
#ifndef VOXEL_CARDS
    if (VoxelLook.x > 0.0f && surface.turn > 0.5f && surface.tint != 3)
    {
        // ドット絵は混ぜずに、ブロックごとに 90 度ずつ向きを変える。
        float3 block = floor(input.world - normal * 0.25f);
        turned = (int)(VoxelHash(block.xz + block.y * 13.7f) * 4.0f) & 3;
        uv = frac(uv);
        if (turned & 1) { uv = float2(1.0f - uv.y, uv.x); dx = float2(-dx.y, dx.x); dy = float2(-dy.y, dy.x); }
        if (turned & 2) { uv = 1.0f - uv; dx = -dx; dy = -dy; }
    }
#endif
    float4 color = VoxelSample(BlockColor, uv, surface.layer, dx, dy);
    float4 detail = VoxelSample(BlockDetail, uv, surface.layer, dx, dy);
    float vein = 0.0f;
#if !defined(VOXEL_CARDS) && !defined(VOXEL_CUTOUT)
    if (surface.vein >= 0.0f)
    {
        float4 ore = VoxelSample(BlockColor, uv, surface.vein, dx, dy);
        vein = ore.a;
        color.rgb = lerp(color.rgb, ore.rgb, vein);
        detail = lerp(detail, VoxelSample(BlockDetail, uv, surface.vein, dx, dy), vein);
    }
#endif
#ifndef VOXEL_CARDS
    if (lying) detail.xy = 1.0f - detail.yx;
#endif
    if (turned & 2) detail.xy = 1.0f - detail.xy;
    if (turned & 1) detail.xy = float2(1.0f - detail.y, detail.x);
#ifdef VOXEL_CUTOUT
    if (!(input.ids.w & 512))
    {
    // 遠くで葉が消えないように、ぼけた分だけ しきい値を下げる。
    float2 step = max(abs(ddx(uv)), abs(ddy(uv))) * (VoxelLook.x > 0.0f ? VoxelLook.x : 512.0f);
    float mip = max(0.0f, log2(max(step.x, step.y)));
    if (color.a < 0.5f / (1.0f + mip * 0.22f)) discard;
    if (surface.tint == 2 && LeafGone(input.world, 0.0f, input.tint.w)) discard;
    }
#else
    // 広げて使う画像は、向きと大きさを変えたもう 1 枚と混ぜて、繰り返しを目立たなくする。
    if (surface.tile > 1.5f && surface.turn > 0.5f)
    {
        float2 other = float2(uv.y, -uv.x) * 0.71f + 0.37f;
        float mixAmount = smoothstep(0.38f, 0.62f, VoxelNoise(uv * 0.83f + input.world.y * 0.11f) + (color.g - 0.4f) * 0.25f);
        float4 second = BlockDetail.Sample(BlockSampler, float3(other, surface.layer));
        color = lerp(color, BlockColor.Sample(BlockSampler, float3(other, surface.layer)), mixAmount);
        second.xy = 0.5f + float2(-(second.y - 0.5f), second.x - 0.5f);
        detail = lerp(detail, second, mixAmount);
    }
#endif
    float3 albedo = VoxelToLinear(color.rgb) * lerp(surface.color, 1.0f, vein);
#ifndef VOXEL_CARDS
    albedo *= groove;
    // 縁の 1 画素は、外へ傾いて少し暗い。
    if (relief > 0.0f) { albedo *= 1.0f - 0.28f * relief; detail.z = lerp(detail.z, 1.0f, 0.3f * relief); }
#endif
    float3 season = input.tint.rgb * SeasonTint(surface.tint == 3 ? 1 : surface.tint, input.world.xz, input.tint.w);
    if (surface.tint == 3) albedo *= lerp(season, 1.0f, color.a);
    else albedo *= season;
    // 広い所での色のむら。
    float macro = VoxelNoise(input.world.xz * 0.045f) * 0.6f + VoxelNoise(input.world.xz * 0.21f + input.world.y * 0.13f) * 0.4f;
    albedo *= lerp(0.80f, 1.18f, macro);

    // 雪: 空の見える上の面に、画素ごとに積もる。草花と葉は先だけ白くなり、温かい物には積もらない。
    float snow = WeatherSnow(WeatherTemperature(input.tint.w)) * smoothstep(0.75f, 0.95f, input.light.y);
    if (snow > 0.0f && max(surface.light, surface.veinLight) <= 0.0f)
    {
        float grid = VoxelLook.x > 0.0f ? VoxelLook.x : 32.0f, patch = VoxelNoise(input.world.xz * 0.35f) * 0.6f + VoxelHash(floor(input.world.xz * grid)) * 0.4f;
#ifdef VOXEL_CARDS
        snow = saturate(snow * 1.5f - 0.5f) * smoothstep(0.75f, 0.35f, input.uv.y) * 0.8f;
#else
        // 横の面は、上の縁の数画素だけ。
        float down = 1.0f - frac(input.world.y - 0.001f), hang = (1.0f + 3.0f * VoxelHash(floor(plane.xx * grid))) / grid;
        snow = normal.y > 0.5f ? smoothstep(patch - 0.12f, patch + 0.12f, snow * 1.25f - 0.12f) : normal.y < -0.5f ? 0.0f : snow > 0.35f && down < hang && input.light.x > 0.4f && surface.tint == 3 ? 1.0f : 0.0f;
#endif
        albedo = lerp(albedo, float3(0.64f, 0.68f, 0.74f) * (0.94f + 0.06f * color.g), snow);
        detail.z = lerp(detail.z, 0.75f, snow);
        detail.xy = lerp(detail.xy, 0.5f, snow * 0.7f);
    }

    if (VoxelLook.z > 0.0f)
    {
        // 空の見える所ほどぬれる。上を向いた面のくぼみには水がたまる。
        float wet = VoxelLook.z * smoothstep(0.72f, 0.95f, input.light.y) * saturate(0.45f + 0.55f * normal.y);
        float2 pool = VoxelLook.y > 0.0f ? (floor(input.world.xz * VoxelLook.y) + 0.5f) / VoxelLook.y : input.world.xz;
        float puddle = normal.y > 0.9f ? smoothstep(0.56f, 0.64f, VoxelNoise(pool * 0.31f) * 0.7f + VoxelNoise(pool * 1.3f + 5.0f) * 0.3f) * saturate(VoxelLook.z * 1.6f - 0.5f) * smoothstep(0.85f, 0.97f, input.light.y) : 0.0f;
#ifdef VOXEL_CUTOUT
        puddle = 0.0f;
#endif
        albedo *= lerp(1.0f, 0.62f, wet * detail.z);
        detail.z = lerp(detail.z, detail.z * 0.55f, wet);
        detail.z = lerp(detail.z, 0.05f, puddle);
        detail.xy = lerp(detail.xy, 0.5f, puddle);
        // 雨粒の波紋。1 マスを 4 つに分けて、場所ごとに時刻をずらす。
        if (puddle > 0.3f && VoxelLook.w > 0.0f)
        {
            float2 cell = floor(pool * 2.0f), inside = frac(pool * 2.0f) - 0.5f;
            float age = frac(VoxelCamera.w * 1.1f + VoxelHash(cell) * 7.0f), ring = length(inside) - age * 0.5f;
            detail.xy += normalize(inside + 1.0e-4f) * exp(-ring * ring * 220.0f) * (1.0f - age) * 0.22f * VoxelLook.w;
        }
    }
    float3 bump = float3(detail.xy * 2.0f - 1.0f, 0.0f);
    bump.z = sqrt(saturate(1.0f - dot(bump.xy, bump.xy)));
#ifdef VOXEL_CARDS
    bump.xy *= 0.4f;
#endif
    float3 place = BodyPlace(input.world);
    // 影の画像が届かない遠くでは、日の届かない所を色で暗くする。
    albedo *= lerp(1.0f, lerp(0.12f, 1.0f, saturate(input.light.y * 1.5f)), saturate((length(place - VoxelCamera.xyz) - 60.0f) / 40.0f));

    normal = normalize(tangent * bump.x + up * bump.y + normal * bump.z);
#ifndef VOXEL_CARDS
    normal = BodyDirection(normal);                  // 草花と葉の房は、倒れても上を向いた明るさのまま
    if (BodyMark.w >= 0.0f && BodyPivot.w > 0.0f && all(floor(input.world - input.normal * 0.25f) == BodyMark.xyz))
    {
        // 掘っているマスの枠と、進むほど増えるひび。
        float grid = VoxelLook.x > 0.0f ? VoxelLook.x : 32.0f;
        float2 at = floor(frac(axis == 0 ? input.world.zy : axis == 1 ? input.world.xz : input.world.xy) * grid);
        if (any(at < 0.5f) || any(at > grid - 1.5f)) albedo *= 0.25f;
        else if (VoxelNoise(at * 0.45f + 7.0f) < BodyMark.w * 0.6f && VoxelNoise(at * 0.8f) > 0.45f) albedo *= 0.35f;
    }
#endif

    // 空の届かない所は暗い。目が慣れた分の、わずかな明るさは残す。
    float sky = input.light.y * input.light.y * (0.35f + 0.65f * input.light.y);
    float ao = lerp(0.34f, 1.0f, input.light.x) * max(sky, 0.012f);
    float3 glow = 0.0f;
    if (input.light.z > 0.0f)
    {
        float3 source = Surfaces[input.ids.z * SURFACES].color * VoxelToLinear(BlockColor.SampleLevel(BlockSampler, float3(0.5f, 0.5f, Surfaces[input.ids.z * SURFACES].layer), 9.0f).rgb);
        source /= max(max(source.r, source.g), max(source.b, 1.0e-3f));
        glow = albedo * lerp(source, 1.0f, 0.25f) * pow(saturate(input.light.z), 2.2f) * 1.6f * lerp(0.5f, 1.0f, input.light.x);
    }
    glow += albedo * detail.w * lerp(surface.light, surface.veinLight, vein);

    VoxelOutput output;
    output.Albedo = float4(VoxelToDisplay(saturate(albedo)), 1.0f);
    output.Normal = float4(normal * 0.5f + 0.5f, 1.0f);
    output.Position = float4(place, 1.0f);
    output.Material = float4(0.0f, detail.z, max(ao, 0.004f), 0.0f);
    output.Emissive = EncodeEmissive(glow);
    output.Param = MakeGBufferParameter(VoxelObject.x, VoxelObject.y, VoxelObject.z, VoxelObject.w | (input.light.y < 0.02f ? MATERIAL_FLAG_NO_SUNLIGHT : 0u));
    return output;
}
