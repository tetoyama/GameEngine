#include "../commonDefine.h"
#include "Grass.hlsli"

struct GrassOutput
{
    float4 Albedo : SV_Target0;
    float4 Normal : SV_Target1;
    float4 Position : SV_Target2;
    float4 Material : SV_Target3;
    float4 Emissive : SV_Target4;
    uint4 Param : SV_Target5;
};

GrassOutput main(GrassVertex input)
{
    GrassOutput output;
    output.Albedo = float4(input.color, 1.0f);
    output.Normal = float4(normalize(input.normal) * 0.5f + 0.5f, 1.0f);
    output.Position = float4(input.world, 1.0f);
    output.Material = float4(0.0f, 0.85f, lerp(0.45f, 1.0f, saturate(input.height * 1.6f)), 0.0f);   // 根元は葉に囲まれて暗い
    output.Emissive = float4(0.0f, 0.0f, 0.0f, 0.0f);
    output.Param = MakeGBufferParameter(GrassObject.x, GrassObject.y, GrassObject.z, GrassObject.w);
    return output;
}
