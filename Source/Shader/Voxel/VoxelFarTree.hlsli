struct FarTreeVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    nointerpolation float3 normal : NORMAL0;
    nointerpolation float3 color : COLOR0;
    nointerpolation uint2 surface : TEXCOORD1;       // 画像の番号, 1 = 葉
    nointerpolation float bare : TEXCOORD3;          // 落ちた葉の割合
    float height : TEXCOORD2;                        // 0 = 葉の一番下, 1 = 上
};
