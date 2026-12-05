// Texture をそのまま写す (Effekseer の前処理: Scene Depth → R32F、Scene Color → 背景コピー)。
// Point Sampler で Pixel 中心を読むので Texel が 1:1 に写る。Depth (D32) は .r に深度が入る。
#include "PortableCommon.hlsli"

GE_FRAGMENT_TEXTURE(Source, 0);

struct PSInput
{
	float4 Position : SV_Position;
	GE_VK_LOCATION(0) float2 TexCoord : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
	return Source.SampleLevel(SourceSampler, input.TexCoord, 0.0f);
}
