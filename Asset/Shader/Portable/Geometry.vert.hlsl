// GBuffer / Shadow 共通の頂点変換 (D3D11 commonVS.hlsl と同じ式)。
#include "PortableCommon.hlsli"

GE_VERTEX_UNIFORMS(ObjectVS, 0)
{
	row_major float4x4 World;
	row_major float4x4 ViewProjection;
	float4 UVTransform; // xy = UVStart, zw = UVEnd (TextureComponent::ResolveUVMatrixBuffer)
};

struct VSInput
{
	GE_VK_LOCATION(0) float3 Position : TEXCOORD0;
	GE_VK_LOCATION(1) float3 Normal : TEXCOORD1;
	GE_VK_LOCATION(2) float2 TexCoord : TEXCOORD2;
};

struct VSOutput
{
	float4 Position : SV_Position;
	GE_VK_LOCATION(0) float3 WorldPosition : TEXCOORD0;
	GE_VK_LOCATION(1) float3 Normal : TEXCOORD1;
	GE_VK_LOCATION(2) float2 TexCoord : TEXCOORD2;
};

VSOutput main(VSInput input)
{
	VSOutput output;
	const float4 world = mul(float4(input.Position, 1.0f), World);
	output.Position = mul(world, ViewProjection);
	output.WorldPosition = world.xyz;
	// D3D11 版と同じく World 行列で回転して正規化する (逆転置は使わない)。
	output.Normal = normalize(mul(float4(input.Normal, 0.0f), World).xyz);
	output.TexCoord = lerp(UVTransform.xy, UVTransform.zw, input.TexCoord);
	return output;
}
