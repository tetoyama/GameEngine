// GBuffer 出力 (D3D11 GBufferPS.hlsl 相当)。
#include "PortableCommon.hlsli"

GE_FRAGMENT_TEXTURE(DiffuseTexture, 0);

GE_FRAGMENT_UNIFORMS(MaterialPS, 0)
{
	float4 BaseColor;
	float4 MaterialParams; // x = Metallic, y = Roughness, z = AO, w = ShaderID
	float4 Emissive;       // rgb = EmissiveColor, a = EmissiveIntensity
	float4 Flags;          // x = UseDiffuseTexture, y = UseEnvironmentMap
};

struct PSInput
{
	float4 Position : SV_Position;
	GE_VK_LOCATION(0) float3 WorldPosition : TEXCOORD0;
	GE_VK_LOCATION(1) float3 Normal : TEXCOORD1;
	GE_VK_LOCATION(2) float2 TexCoord : TEXCOORD2;
};

struct PSOutput
{
	float4 Albedo : SV_Target0;
	float4 Normal : SV_Target1;   // xyz = World Normal (未エンコード)
	float4 Position : SV_Target2; // xyz = World Position, w = 1 (0 = 背景)
	float4 Material : SV_Target3; // x = Metallic, y = Roughness, z = ShaderID, w = Flags
	float4 Emissive : SV_Target4;
};

PSOutput main(PSInput input)
{
	float4 baseColor = BaseColor;
	if (Flags.x > 0.5f)
	{
		baseColor *= DiffuseTexture.Sample(DiffuseTextureSampler, input.TexCoord);
	}
	if (baseColor.a < 0.01f)
	{
		discard;
	}
	PSOutput output;
	output.Albedo = baseColor;
	output.Normal = float4(normalize(input.Normal), 0.0f);
	output.Position = float4(input.WorldPosition, 1.0f);
	output.Material = float4(MaterialParams.x, MaterialParams.y, MaterialParams.w, Flags.y > 0.5f ? MATERIAL_FLAG_USE_ENVIRONMENT_MAP : 0.0f);
	output.Emissive = Emissive;
	return output;
}
