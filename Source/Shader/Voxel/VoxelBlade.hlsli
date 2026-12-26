struct BladeVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : NORMAL0;
    float4 light : TEXCOORD1;                        // x: 根元からの高さ 0..1, y: 空の明るさ, z: 光るブロックの明るさ, w: 先に積もった雪
    float3 tint : COLOR0;
    nointerpolation float3 root : TEXCOORD2;         // xy: 根元の画素の、地面の画像の位置, z: 葉の高さ (画素の数)
    nointerpolation uint2 ids : TEXCOORD3;           // 地面の画像の番号 (Surfaces), 光の元のブロック
};
