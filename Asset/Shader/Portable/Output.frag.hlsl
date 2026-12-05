// HDR → 表示 / Capture 用 RGBA8。
// D3D11 の Player View (Camera PostEffect なし) と同じく Tone Mapping せず 0..1 へ Clamp する。
#include "PortableCommon.hlsli"

GE_FRAGMENT_TEXTURE(SceneColor, 0);

struct PSInput
{
	float4 Position : SV_Position;
	GE_VK_LOCATION(0) float2 TexCoord : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
	return float4(saturate(SceneColor.SampleLevel(SceneColorSampler, input.TexCoord, 0.0f).rgb), 1.0f);
}
