// 近くの草ブロックに生える葉。頂点は持たず、草の面 1 m ごとの一覧から、1 本ずつの形をここで作る。
// 根元は地面の画像の 1 画素にそろえ、その画素の色で生える。幅も高さも画素の大きさにそろえた、先の平らな四角い葉。遠い面ほど本数を減らし、その分だけ太くする。
#include "Voxel.hlsli"
#include "VoxelWeather.hlsli"
#include "VoxelBlade.hlsli"

struct BladeTile { float3 at; uint info; uint tint; float temperature; uint segments; float density; };   // info: ブロック | 空 << 8 | 明かり << 12 | 光の元 << 16
StructuredBuffer<BladeTile> Tiles : register(t4);

BladeVertex main(uint vertexId : SV_VertexID, uint instance : SV_InstanceID)
{
    BladeTile tile = Tiles[instance];
    uint corner = vertexId & 3, quad = vertexId >> 2, blade = quad / tile.segments;
    float t = (float)(quad % tile.segments + (corner >> 1)) / (float)tile.segments, side = (corner & 1) ? 0.5f : -0.5f;
    uint block = tile.info & 255;
    VoxelSurface surface = Surfaces[block * SURFACES + 1];
    float2 key = tile.at.xz + tile.at.y * 5.3f;
    float r0 = VoxelHash(key + blade * 1.713f), r1 = VoxelHash(key.yx + blade * 2.417f + 3.1f), r2 = VoxelHash(key + blade * 0.931f + 17.7f), r3 = VoxelHash(key.yx + blade * 1.171f + 41.3f);
    float2 spot = (floor(float2(r0, r1) * 16.0f) + 0.5f) / 16.0f;
    float3 root = tile.at + float3(spot.x, 0.0f, spot.y);

    // 背の高さ: 株ごとの大きなむらと、1 本ごとの違い。消える本数の境目の葉は縮める。
    float clump = VoxelNoise(root.xz * 0.45f), now = WeatherTemperature(tile.temperature), snow = WeatherSnow(now);
    float height = surface.blade * (0.45f + 0.75f * r2) * (0.55f + 0.8f * clump) * saturate((tile.density - (float)blade / 112.0f) * 14.0f);
    height *= 1.0f - 0.55f * WeatherBare() * WeatherSeasonal(tile.temperature) - 0.35f * snow;

    // 高さは 1/16 m 刻み。伸び縮みの途中でも消えないように、1 画素より低い葉だけは刻まない。
    height = height > 0.0625f ? round(height * 16.0f) / 16.0f : height;

    float2 lean;
    sincos(r3 * 6.2831853f, lean.x, lean.y);
    float gust = VoxelNoise((root.xz - VoxelDrift.xy) * 0.11f), flutter = sin(VoxelCamera.w * (2.8f + r2) + r0 * 6.28f + dot(root.xz, VoxelWind.xy) * 1.3f);
    float2 bend = lean * (0.10f + 0.12f * r1) + VoxelWind.xy * VoxelWind.z * (gust * gust * 0.95f + flutter * 0.09f * (0.3f + gust));
    // 人が踏んだ所は、外へ倒れる。
    float2 away = root.xz - VoxelPress.xz;
    float press = VoxelPress.w > 0.0f && abs(root.y - VoxelPress.y) < 1.2f ? saturate(1.0f - length(away) / VoxelPress.w) : 0.0f;
    bend = lerp(bend, normalize(away + 1.0e-3f) * 1.5f, smoothstep(0.0f, 0.7f, press));
    float amount = length(bend);
    bend *= min(1.0f, 1.6f / max(amount, 1.0e-3f));

    float2 facing = normalize(float2(-lean.y, lean.x) + 1.2f * normalize(float2(VoxelCamera.z - root.z, root.x - VoxelCamera.x) + 1.0e-4f) * (r1 > 0.5f ? 1.0f : -1.0f) + 1.0e-4f);
    float width = 0.0625f * (r0 > 0.6f ? 1.0f : 0.75f) / sqrt(max(tile.density, 0.08f));
    float drop = 1.0f / sqrt(1.0f + dot(bend, bend) * t * t);
    float3 world = root + float3(bend.x * t * t, t * drop, bend.y * t * t) * height + float3(facing.x, 0.0f, facing.y) * side * width;

    BladeVertex result;
    result.world = world;
    result.position = height < 0.012f ? float4(2.0f, 2.0f, 2.0f, 1.0f) : mul(float4(world, 1.0f), VoxelViewProjection);
    float3 face = normalize(float3(-facing.y, 0.0f, facing.x) + float3(facing.x, 0.0f, facing.y) * side * 1.6f);
    if (dot(face, VoxelCamera.xyz - world) < 0.0f) face = -face;
    result.normal = normalize(face * 0.45f + float3(bend.x * 0.2f, 1.0f, bend.y * 0.2f));
    result.light = float4(t, ((tile.info >> 8) & 15) / 15.0f, ((tile.info >> 12) & 15) / 15.0f, saturate(snow * 1.6f - r2 * 0.5f) * smoothstep(0.35f, 0.9f, t));
    result.tint = surface.color * (surface.tint ? float3(tile.tint & 255, (tile.tint >> 8) & 255, (tile.tint >> 16) & 255) / 127.5f * SeasonTint(1, root.xz, tile.temperature) : 1.0f) * lerp(0.86f, 1.16f, r1);
    result.root = float3(spot, max(round(height * 16.0f), 1.0f));
    result.ids = uint2(block * SURFACES + 1, (tile.info >> 16) & 255);
    return result;
}
