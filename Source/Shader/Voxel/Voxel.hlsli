// ブロックの世界。頂点バッファは使わず、面の一覧 (VoxelMesh.h の Quad) から角を作る。VoxelFeature.cpp と同じ並び。
#ifndef VOXEL_HLSLI
#define VOXEL_HLSLI

cbuffer CbVoxelView : register(b8)
{
    float4x4 VoxelViewProjection;
    float4x4 VoxelInverse;   // Clip → World
    float4 VoxelCamera;      // xyz: カメラの位置, w: 時刻 (秒)
    float4 VoxelWind;        // xy: 向き, z: 強さ, w: 草花を描く距離
    float4 VoxelScreen;      // xy: 1 / 解像度, z: 遠景を抜く範囲の中心 (チャンク) x, w: z
    uint4 VoxelObject;       // Scene, Object, Shader, MaterialFlags
    float4 VoxelWater;       // xyz: 水に吸われる光 (1/m), w: 波の高さ
    float4 VoxelWaterColor;  // rgb: 水の濁りの色, w: 1 = カメラが水の中, 2 = 光る液体の中 (rgb はその光)
    float4 VoxelLook;        // x: 画像の 1 辺の画素数 (ドット絵の時だけ。0 = なめらか), y: 光と影をドットにそろえる, z: 地面のぬれ具合, w: カメラの所の雨の強さ
    float4 VoxelDrift;       // 流れた距離 (m)。xy: 風, zw: 雲
    float4 VoxelSeason;      // x: 季節 (0 = 春, 0.25 = 夏, 0.5 = 秋, 0.75 = 冬), y: 荒れ具合, z: 草の葉を生やす距離, w: その本数の倍率
    float4 VoxelPress;       // 草を踏む物の足元と、その広さ (m)
    float4 VoxelHere;        // カメラのいる土地の x: 湿り気, y: 今の気温, z: 木の葉の舞う割合
    float4 VoxelCloud;       // x: 底の高さ, y: 厚さ, z: マスの大きさ (m), w: 量 (0 = 無し)
};

cbuffer CbVoxelChunk : register(b9)
{
    float4 ChunkOrigin;      // xyz: 角の位置, w: 遠景の格子の幅 (m)
    float4 ChunkGrass[4];    // 角ごとの、草の色の倍率 (x0z0, x1z0, x0z1, x1z1)。w: 気温
    float4 ChunkFoliage[4];  // 葉の色の倍率。w: 湿り気
};

// 切り離されて動く物の姿勢。面は切り離した時の世界の座標で作り、画像の並びもその座標で決めて、最後に動かす。
cbuffer CbVoxelBody : register(b12)
{
    float4 BodyTurn[3];      // 回転の行
    float4 BodyPivot;        // xyz: 重心の元の位置, w: 1 = 動く物
    float4 BodyAt;           // xyz: 重心の今の位置
    float4 BodyMark;         // xyz: 掘っているマス, w: 掘った割合 (負 = 無し)
};
float3 BodyDirection(float3 v) { return BodyPivot.w > 0.0f ? float3(dot(BodyTurn[0].xyz, v), dot(BodyTurn[1].xyz, v), dot(BodyTurn[2].xyz, v)) : v; }
float3 BodyPlace(float3 p) { return BodyPivot.w > 0.0f ? BodyDirection(p - BodyPivot.xyz) + BodyAt.xyz : p; }

struct VoxelQuad { uint a, b, c; };
// VoxelMesh.h の kQuad...。スラブや階段の、半分の面。
#define QUAD_MARK (1u << 26)
void QuadSpan(VoxelQuad quad, out float2 start, out float2 size)
{
    start = float2((quad.b >> 28) & 1, (quad.b >> 29) & 1) * 0.5f;
    size = float2(((quad.a >> 23) & 15) + 1, ((quad.a >> 27) & 15) + 1) - float2((quad.b >> 30) & 1, (quad.b >> 31) & 1) * 0.5f;
}
float QuadPlane(VoxelQuad quad, bool positive) { return ((quad.b >> 27) & 1) ? 0.5f : positive ? 1.0f : 0.0f; }

struct VoxelSurface
{
    float3 color; float layer;
    float tile; float light; uint tint; float turn;   // tint: 0 = なし, 1 = 草, 2 = 葉, 3 = 画像の A が 0 の所だけ草
    uint connect; float edge;                         // 接続: 0 = なし, 1 = 縦, 2 = 枠 (edge = 太さ), 3 = 斜面。VoxelRules.h の Connection
    float spill;                                      // 隣へかぶさる幅 (m)
    float vein, veinLight;                            // 岩の上に重ねる鉱脈の画像 (-1 = なし) と、その光る強さ
    float blade;                                      // 上の面に生える草の葉の高さ (m)
};
#define SURFACES 6                                   // 1 ブロックの数: 横, 上, 下, 接続の下, 途中 (枠), 上
#define CONNECT_COLUMN 1
#define CONNECT_FRAME 2

#ifndef VOXEL_FAR
StructuredBuffer<VoxelQuad> Quads : register(t0);
#endif
Texture2DArray BlockColor : register(t1);
Texture2DArray BlockDetail : register(t2);           // xy: 法線, z: 粗さ, w: 光る所
StructuredBuffer<VoxelSurface> Surfaces : register(t3);   // ブロック x SURFACES
SamplerState BlockSampler : register(s0);

struct VoxelVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float4 light : TEXCOORD1;                        // x: AO, y: 空の明るさ, z: 光るブロックの明るさ, w: 横の面の絵を下げる量 (m)
    float4 tint : COLOR0;                            // 気候の色と、気温 (季節と雪は画素で決める)
    float2 uv : TEXCOORD2;                           // 草花だけ
    float3 normal : NORMAL0;                         // 草花だけ
    nointerpolation uint4 ids : TEXCOORD3;           // 面の向き, 画像の番号 (Surfaces), 光の元のブロック, 枠 (0 = なし、隣の仲間 | 256)。かぶさる縁は、かぶさってくる側 | 512
};

struct VoxelOutput
{
    float4 Albedo : SV_Target0;
    float4 Normal : SV_Target1;
    float4 Position : SV_Target2;
    float4 Material : SV_Target3;
    float4 Emissive : SV_Target4;
    uint4 Param : SV_Target5;
};

float VoxelHash(float2 p)
{
    float3 q = frac(float3(p.xyx) * 0.1031f);
    q += dot(q, q.yzx + 33.33f);
    return frac((q.x + q.y) * q.z);
}

float VoxelNoise(float2 p)
{
    float2 cell = floor(p), t = frac(p);
    t = t * t * (3.0f - 2.0f * t);
    return lerp(lerp(VoxelHash(cell), VoxelHash(cell + float2(1, 0)), t.x),
        lerp(VoxelHash(cell + float2(0, 1)), VoxelHash(cell + float2(1, 1)), t.x), t.y);
}

float3 VoxelToLinear(float3 c) { c = max(c, 0.0f); return c <= 0.04045f ? c / 12.92f : pow((c + 0.055f) / 1.055f, 2.4f); }
float3 VoxelToDisplay(float3 c) { c = max(c, 0.0f); return c <= 0.0031308f ? c * 12.92f : 1.055f * pow(c, 1.0f / 2.4f) - 0.055f; }

// リニアの光る色 → GBuffer (色 + 強さ)。
float4 EncodeEmissive(float3 value)
{
    float strength = max(max(value.r, value.g), max(value.b, 1.0e-5f));
    return float4(VoxelToDisplay(value / strength), strength);
}

float4 CornerTint(float4 corners[4], float2 at)
{
    return lerp(lerp(corners[0], corners[1], at.x), lerp(corners[2], corners[3], at.x), at.y);
}

#endif
