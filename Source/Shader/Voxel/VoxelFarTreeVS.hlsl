// 遠景の木: 葉を 3 段の箱、幹を 1 本の箱で立てる。カメラから見える面だけを作る (箱 1 つに 3 面、幹は 2 面)。
#define VOXEL_FAR_TREES
#include "VoxelFar.hlsli"
#include "VoxelFarTree.hlsli"
#include "VoxelWeather.hlsli"

struct FarTree { float3 at; uint foliage; uint climate; };
struct FarTreeShape { float base, top; float width0, width1, width2; float trunk; uint leaf, wood; };
StructuredBuffer<FarTree> Trees : register(t0);
StructuredBuffer<FarTreeShape> Shapes : register(t5);

FarTreeVertex main(uint vertexId : SV_VertexID, uint instance : SV_InstanceID)
{
    FarTree tree = Trees[instance];
    FarTreeShape shape = Shapes[tree.foliage >> 24];
    float3 root = float3(ChunkOrigin.x + tree.at.x, tree.at.y, ChunkOrigin.z + tree.at.z);
    uint quad = vertexId >> 2, part = quad / 3, side = quad % 3;
    float2 corner = float2(vertexId & 1, (vertexId >> 1) & 1);
    bool trunk = part == 3;

    float random = VoxelHash(root.xz * 0.37f), scale = 0.88f + 0.26f * random;
    float span = (shape.top - shape.base) / 3.0f;
    float low = trunk ? -1.0f : shape.base + span * part, high = trunk ? shape.base + 0.5f : low + span;
    float width = (trunk ? shape.trunk : part == 0 ? shape.width0 : part == 1 ? shape.width1 : shape.width2) * scale;
    low *= scale;
    high *= scale;

    float2 toCamera = float2(VoxelCamera.x >= root.x ? 1.0f : -1.0f, VoxelCamera.z >= root.z ? 1.0f : -1.0f);
    float3 at, normal;
    if (side == 0) { normal = float3(toCamera.x, 0, 0); at = float3(toCamera.x * 0.5f * width, lerp(low, high, corner.y), (corner.x - 0.5f) * width); }
    else if (side == 1) { normal = float3(0, 0, toCamera.y); at = float3((corner.x - 0.5f) * width, lerp(low, high, corner.y), toCamera.y * 0.5f * width); }
    else { normal = float3(0, 1, 0); at = float3((corner.x - 0.5f) * width, high, (corner.y - 0.5f) * width); }

    FarTreeVertex result;
    result.world = root + at;
    result.position = FarCovered(root.xz) || (shape.width0 <= 0.0f && !trunk) ? float4(0, 0, -1, 1) : mul(float4(result.world, 1.0f), VoxelViewProjection);
    result.normal = normal;
    result.surface = uint2((trunk ? shape.wood : shape.leaf) * SURFACES + (side == 2 ? 1 : 0), trunk ? 0 : 1);
    float temperature = tree.climate / 127.5f - 1.0f;
    float3 tint = FarTint(tree.foliage) * SeasonTint(2, root.xz, temperature);
    result.color = FarBlockColor(result.surface.x, tint, tint) * (0.85f + 0.3f * random);
    bool sheds = !trunk && Surfaces[result.surface.x].tint == 2;
    result.bare = sheds ? WeatherBare() * WeatherSeasonal(temperature) * 0.72f : 0.0f;
    result.color = lerp(result.color, float3(0.64f, 0.68f, 0.74f), WeatherSnow(WeatherTemperature(temperature)) * (side == 2 ? 0.85f : trunk ? 0.0f : 0.3f));
    result.height = saturate((at.y / scale - shape.base) / max(shape.top - shape.base, 1.0f));
    return result;
}
