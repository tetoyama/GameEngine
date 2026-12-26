#include "Voxel.hlsli"

static const float3 kAxis[3] = { float3(1, 0, 0), float3(0, 1, 0), float3(0, 0, 1) };

#ifdef VOXEL_CARDS
// 高さ height での草の揺れ。水の中では、うねりに合わせてゆっくり揺れる。
float2 PlantSway(bool soaked, float height, float wind, float phase)
{
    phase -= height * 0.55f;
    return (soaked ? float2(sin(phase), cos(phase * 0.73f + 1.3f)) * 0.075f : VoxelWind.xy * wind) * height;
}
#endif

VoxelVertex main(uint vertexId : SV_VertexID)
{
    uint quadId = vertexId >> 2, corner = vertexId & 3;
    VoxelQuad quad = Quads[quadId];
#ifdef VOXEL_CARDS
    quad = Quads[quadId >> 1];
#endif
    float3 cell = float3(quad.a & 31, (quad.a >> 5) & 1023, (quad.a >> 15) & 31);
    uint face = (quad.a >> 20) & 7, block = quad.b & 255;
    VoxelVertex result;
    float3 local;
#ifdef VOXEL_CARDS
    // 斜めに交わる 2 枚。葉は木からはみ出す大きさで、置く場所と向きを少しずつ変える。
    bool leaf = ((quad.b >> 24) & 3) == 2;
    float3 base = cell + ChunkOrigin.xyz;
    // 縦につながる草は、どの段も同じ場所・向き・揺れにして 1 本に見せる。step は根元 (垂れる物は付け根) から数えた段。
    uint step = (quad.a >> 23) & 15, links = (quad.a >> 27) & 15;
    bool stacked = !leaf && step != 0, hang = (links & 4) != 0;
    float layer = stacked ? 0.0f : base.y;
    float h0 = VoxelHash(base.xz + layer * 7.3f), h1 = VoxelHash(base.zx + layer * 3.1f + 11.7f);
    float angle = 0.785f + (quadId & 1) * 1.571f + (h0 - 0.5f) * (leaf ? 1.4f : 0.9f), s, c;
    sincos(angle, s, c);
    float2 along = float2(c, s);
    float u = (corner & 1) ? 1.0f : 0.0f, v = (corner & 2) ? 1.0f : 0.0f;
    float size = leaf ? 1.55f + h1 * 0.35f : 1.12f, tall = leaf ? size : 0.8f + h1 * 0.35f;
    if (stacked) tall = 1.0f;
    float height = stacked ? min(step - 1.0f + (hang ? 1.0f - v : v), 14.0f) : v;
    local = cell + float3(0.5f, !leaf && (quad.b & QUAD_MARK) ? -0.5f : 0.0f, 0.5f);      // スラブの上に立つ草は、その上面から
    bool still = !leaf && Surfaces[block * SURFACES].turn < 0.5f;      // たいまつのように、真ん中に立って揺れない物
    float2 shift = leaf || still ? 0.0f : (float2(h0, h1) - 0.5f) * 0.42f;
    local.xz += along * (u - 0.5f) * size + shift;
    local.y += leaf ? 0.5f + (v - 0.5f) * size : v * tall;
    float3 swayAt = local + ChunkOrigin.xyz;
    float gust = VoxelNoise((swayAt.xz - VoxelDrift.xy) * 0.11f);
    float flutter = sin(VoxelCamera.w * 2.6f + h0 * 6.28f + dot(swayAt.xz, VoxelWind.xy) * 1.3f);
    float sway = (gust * gust * 0.34f + flutter * 0.05f * (0.3f + gust)) * VoxelWind.z * (leaf ? 0.35f : stacked ? 0.42f : 1.0f);
    if (leaf) local.xz += VoxelWind.xy * sway;
    else if (!still)
    {
        // 水面を越える草は、越えた所までの揺れに、その先の揺れを足す。どの段も同じ式なので、段の境目でずれない。
        float phase = VoxelCamera.w * 0.9f + h0 * 6.28f + dot(swayAt.xz, float2(0.35f, 0.21f)), turn = (quad.b >> 8) & 15;
        bool wet = (quad.b >> 12) & 1;
        if (turn == 0.0f || height <= turn) local.xz += PlantSway(wet, height, sway, phase);
        else local.xz += PlantSway(wet, turn, sway, phase) + PlantSway(!wet, height, sway, phase) - PlantSway(!wet, turn, sway, phase);
    }
    result.uv = float2(u, 1.0f - v);
    if (h0 > 0.5f) result.uv.x = 1.0f - result.uv.x;
    float3 plane = float3(-along.y, 0.0f, along.x);
    if (dot(BodyDirection(plane), VoxelCamera.xyz - BodyPlace(swayAt)) < 0.0f) plane = -plane;
    result.normal = leaf ? normalize(plane + float3(0.0f, 1.2f, 0.0f)) : normalize(plane * 0.35f + float3(0.0f, 1.0f, 0.0f));
    result.uv.y = clamp(result.uv.y, 0.002f, 0.998f);      // 反対側の縁がにじまないように
    uint surface = block * SURFACES + (leaf ? 1 : 0);
    if (!leaf && Surfaces[surface].connect == CONNECT_COLUMN && (stacked || hang)) surface += (links & 3) == 3 ? 4 : (links & 1) ? 5 : 3;
    float ao = leaf ? 0.85f : hang ? 1.0f : lerp(0.55f, 1.0f, saturate(height));
    corner &= 2;
#else
    // 向きのある丸太 (QuadKind::Log)。印の bit は、樹皮か年輪かに使っている。
    bool log = ((quad.b >> 24) & 3) == 3;
    uint grain = (quad.b >> 26) & 3;
    if (log) quad.b &= 0x03ffffff;
    uint axis = face >> 1, uAxis = axis == 0 ? 2 : 0, vAxis = axis == 1 ? 2 : 1;
    float2 start, size;
    QuadSpan(quad, start, size);
    // 接続のある面は 1 マスずつで、w と h の所に隣の仲間が入っている。
    uint connect = Surfaces[block * SURFACES].connect, beside = (quad.a >> 23) & 255;
    bool spill = ((quad.b >> 24) & 3) == 1;          // 隣のブロックがかぶさる縁
    bool joined = spill || connect == CONNECT_COLUMN || connect == CONNECT_FRAME;
    if (spill) connect = 0;
    if (joined) size = 1.0f - float2((quad.b >> 30) & 1, (quad.b >> 31) & 1) * 0.5f;
    uint ao4 = (quad.b >> 8) & 255;
    // 暗い角どうしを結ばない向きに割る。
    uint2 diagonal = uint2(((ao4 >> 2) & 3) + ((ao4 >> 4) & 3), (ao4 & 3) + ((ao4 >> 6) & 3)) * 8 +
        uint2(((quad.c >> 4) & 15) + ((quad.c >> 8) & 15), (quad.c & 15) + ((quad.c >> 12) & 15));
    if (diagonal.x < diagonal.y) corner = corner == 0 ? 1 : corner == 1 ? 3 : corner == 2 ? 0 : 2;
    // 外側から見て時計回りにする。
    bool positive = (face & 1) == 0;
    if ((axis == 2) != positive) corner = corner == 1 ? 2 : corner == 2 ? 1 : corner;
    local = cell + kAxis[axis] * QuadPlane(quad, positive) + kAxis[uAxis] * (start.x + ((corner & 1) ? size.x : 0.0f)) + kAxis[vAxis] * (start.y + ((corner & 2) ? size.y : 0.0f));
    uint surface = block * SURFACES + (axis == 1 ? (positive ? 1 : 2) : quad.a >> 31);      // 最上位の bit: 斜面のつながり
    if (log) surface = block * SURFACES + (grain == 0 ? 1 : 0);
    if (connect == CONNECT_COLUMN && axis != 1 && (beside & 12)) surface = block * SURFACES + ((beside & 12) == 12 ? 4 : (beside & 4) ? 5 : 3);
    float ao = ((ao4 >> (corner * 2)) & 3) / 3.0f;
    result.uv = 0.0f;
    result.normal = kAxis[axis] * (positive ? 1.0f : -1.0f);
#endif
    result.world = local + ChunkOrigin.xyz;
    float3 place = BodyPlace(result.world);
    result.position = mul(float4(place, 1.0f), VoxelViewProjection);
#ifndef VOXEL_CARDS
    // 同じ視線の上で少しだけ手前へ寄せる。見える位置は変わらず、下の面とちらつかない。
    if (spill) result.position = mul(float4(lerp(place, VoxelCamera.xyz, 0.0008f), 1.0f), VoxelViewProjection);
#endif
    result.light = float4(ao, ((quad.c >> (corner * 4)) & 15) / 15.0f, ((quad.c >> (16 + corner * 4)) & 15) / 15.0f, 0.0f);
    uint tint = Surfaces[surface].tint;
#ifndef VOXEL_CARDS
    if (tint == 3 && (quad.b & QUAD_MARK)) result.light.w = 0.5f;      // 上の縁に付く草を、半分の高さの上面へ合わせる
#endif
    float2 at = saturate(local.xz / 32.0f);          // まとまりの幅 (VoxelStreamer.h の kBatchWide)
    float4 climate = CornerTint(ChunkGrass, at);
    result.tint = float4(tint == 0 ? float3(1, 1, 1) : tint == 2 ? CornerTint(ChunkFoliage, at).rgb : climate.rgb, climate.w);
    result.ids = uint4(face, surface, (quad.b >> 16) & 255, 0);
#ifndef VOXEL_CARDS
    if (connect == CONNECT_FRAME) result.ids.w = beside | 256;
    if (spill) result.ids.w = beside | 512;
    if (log && grain == 2) result.ids.w = 1024;
#endif
    return result;
}
