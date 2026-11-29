// 全画面三角形。SDL_GPU は D3D と同じ座標規約 (NDC y 上, Texture 原点左上) に揃えている。
#include "PortableCommon.hlsli"

struct VSOutput
{
	float4 Position : SV_Position;
	GE_VK_LOCATION(0) float2 TexCoord : TEXCOORD0;
};

VSOutput main(uint vertexId : SV_VertexID)
{
	VSOutput output;
	const float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
	output.TexCoord = uv;
	output.Position = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
	return output;
}
