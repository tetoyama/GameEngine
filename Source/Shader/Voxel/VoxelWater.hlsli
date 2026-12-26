struct WaterVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : NORMAL0;
    float sky : TEXCOORD1;
    float far : TEXCOORD2;          // 1 = 遠景の水
    nointerpolation uint block : TEXCOORD3;   // 液体のブロック
};
