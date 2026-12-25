// 高さで濃くなる霧。自作ノードの見本も兼ねる (書き方は PostNode.hlsli)。
#include "../PostGraph/PostNode.hlsli"

NODE_VARIABLES
{
    float3 FogColor = float3(0.75f, 0.8f, 0.85f);
    float  Density = 0.06f;       // 1 m あたりの濃さ
    float  BaseHeight = 0.0f;     // この高さから下が一番濃い (m)
    float  Falloff = 0.5f;        // 上へ行くほど薄くなる速さ
    float  StartDistance = 5.0f;  // カメラからここまでは霧なし (m)
    float  MaxAmount = 0.9f;
    bool   CoverSky = false;
};

// Position / Depth には GBuffer ノードの同じ名前の出力をつなぐ。
float3 PixelNode(float3 Scene, float3 Position, float3 Depth, float2 uv)
{
    float distance = max(length(Position - CameraPosition.xyz) - StartDistance, 0.0f);
    float height = exp(-max(Position.y - BaseHeight, 0.0f) * max(Falloff, 0.0f));
    float fog = min(1.0f - exp(-distance * max(Density, 0.0f) * height), MaxAmount);
    if (Depth.x >= 0.99999f)
        fog = CoverSky ? MaxAmount : 0.0f;
    return lerp(Scene, FogColor, fog);
}
PIXEL_NODE_3(Scene, Position, Depth)
