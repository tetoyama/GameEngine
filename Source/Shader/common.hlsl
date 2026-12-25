// ==========================================
// COMMON_HLSL / CPP
// C++ と HLSL の両方から共有する定義
// ==========================================
#ifndef COMMON_HLSL
#define COMMON_HLSL

#ifndef COMMON_DEFINE_H
#include "commonDefine.h" 
#endif

#ifdef __cplusplus
#pragma once

// --------------------
// C++ 側
// --------------------
#include <DirectXMath.h>
#include <cstdint>

using float2 = DirectX::XMFLOAT2;
using float3 = DirectX::XMFLOAT3;
using float4 = DirectX::XMFLOAT4;
using float4x4 = DirectX::XMFLOAT4X4;
using matrix = DirectX::XMFLOAT4X4;

using uint = uint32_t;
using int2 = DirectX::XMINT2;
using int3 = DirectX::XMINT3;
using uint3 = DirectX::XMUINT3;
using uint4 = DirectX::XMUINT4;

// C++ 側では定数バッファ宣言を通常構造体へ置き換える。
// D3D11が要求するのはGPU BufferのByteWidthが16byte倍数であることであり、
// UpdateSubresourceへ渡すCPU側構造体自身の先頭アドレスを16byte境界へ強制する必要はない。
// alignas(16)を型へ付けると、この型をメンバーに持つGraphicsContext全体へ不要な末尾Paddingが入り、
// MSVC C4324が/WXのSmoke Testを横断して停止させるため使用しない。
#define CBUFFER(name, slot) struct name
#define REGISTER_B(id)
#define REGISTER_T(id)
#define REGISTER_S(id)
#define REGISTER_U(id)

struct VERTEX_3D {
    DirectX::XMFLOAT3 Position; // 座標 (x, y, z) 
    DirectX::XMFLOAT3 Normal; // 法線 (x, y, z) 
    DirectX::XMFLOAT3 Tangent; // 接線 (x, y, z) 
    DirectX::XMFLOAT4 Diffuse; // カラー (r, g, b, a) 
    DirectX::XMFLOAT2 TexCoord; // UV座標 (u, v) 
};

#else
// --------------------
// HLSL 側
// --------------------
#define CBUFFER(name, slot) cbuffer name : register(b##slot)
#define REGISTER_B(id) register(b##id)
#define REGISTER_T(id) register(t##id)
#define REGISTER_S(id) register(s##id)
#define REGISTER_U(id) register(u##id)

// ------------------------------------------
// ユーティリティ関数
// ------------------------------------------
float2 TransformUV(float2 In, float2 start, float2 end)
{
    return start + In * (end - start);
}

#endif // __cplusplus

// ==========================================
// 共通構造体
// ==========================================

// マテリアル構造体
struct MATERIAL
{
    float4 BaseColor; // Linear RGB, A = Opacity
    float Metallic;
    float Roughness;
    float AO;
    float Pad0;

    float3 EmissiveColor;
    float EmissiveIntensity;

    uint MaterialFlags;
    uint3 Pad1;
};

// ライト構造体
// ShadowMapPass が GPU 向けに整形したライト配列をそのまま参照する
struct LIGHT
{
    int Enable;
    int LightType;
    int CastShadow;
    // シャドウ展開マーカー:
    //   0     = 通常ライト (Point / Spot / Directional 非 CSM)
    //   1     = CSM 最精細カスケード (cascade index 0)
    //   2..N  = CSM 2 番目以降のカスケード (cascade index Dummy-1)
    //   -1    = Point Shadow の先頭 face
    //   -2..-N= Point Shadow の 2 面目以降
    // ※ GPU ライトバッファ上に LIGHT_TYPE_DIRECTIONAL_CSM は存在しない。
    //   ShadowMapPass が N 個の LIGHT_TYPE_DIRECTIONAL エントリに展開する。
    int Dummy;

    // Position.xyz : ライト位置 (Point/Spot) / CSM カスケードのライトカメラ eye 座標
    // Position.w   : Dummy==1 で CSM カスケード数 / Dummy==-1 で Point Shadow face 数
    float4 Position;
    // Direction.xyz : ライト方向 (Directional/Spot)
    // Direction.w   : 未使用 (常に 0)
    float4 Direction;

    float4 Diffuse;
    float4 Ambient;

    float4x4 LightView;
    float4x4 LightProjection;

    // x: 範囲(Point/Spot), y: 内側コーン角度(Spot), z: 外側コーン角度(Spot)
    // w: 旧Scene互換用のLegacy NDC Shadow Bias。新規処理はShadowBiasを使用する。
    float4 Param;

    // x: Depth Bias
    //      LegacyNdc mode : NDC depth
    //      WorldSpace mode: world units toward the light
    // y: Normal Bias in world units (WorldSpace mode only)
    // z: SHADOW_BIAS_MODE_*
    // w: reserved
    float4 ShadowBias;
};

#ifdef __cplusplus
static_assert(sizeof(LIGHT) % 16 == 0);
#endif

// ==========================================
// 定数バッファ (更新頻度順)
// ==========================================

// b0: フレームごとに更新 (ライト情報)
CBUFFER(CbPerFrame, 0)
{
    int ActiveLightCount;
    int ShadowAtlasCount;
    int2 _LightPad;
    LIGHT Lights[LIGHT_MAX_COUNT];
};

#ifndef __cplusplus
// Lights[] は必ずこの番号で読む: Lights[LightSlot(i)]
// ループ変数で直接読むと、fxc が配列全体 (64 個) を読んでマスクで選ぶコードを出し、
// 1 か所で 1000 命令を超える。コンパイル時に 0 と分からない 0 を足して避ける
// (ActiveLightCount は 0..LIGHT_MAX_COUNT なので >> 30 は常に 0)。
int LightSlot(int index)
{
    return index + (ActiveLightCount >> 30);
}
#endif

// b1: カメラ/パスごとに更新 (ビュー・プロジェクション・カメラ位置)
CBUFFER(CbPerCamera, 1)
{
    float4x4 View;
    float4x4 Projection;
    float4 CameraPosition;
};

// b2: オブジェクトごとに更新 (ワールド・マテリアル・UV・パラメータ・オブジェクト情報)
CBUFFER(CbPerObject, 2)
{
    float4x4 World;
    MATERIAL Material;
    float2 UVStart;
    float2 UVEnd;
    float4 Parameter;
    uint SceneID;
    uint ObjectID;
    uint ShaderID;
    // ISSUE-064: LOD Cross-fade の Dither 符号 (0 = Fade なし。LodSelection.h の LodFadeKeep*)。
    uint LodFade;
};

// b3: Lighting診断用。値はDraw全体で均一であり、Material dispatchには使わない。
// 全フィールド0が通常描画となるため、未Bind時も軽量化設定へ誤遷移しない。
CBUFFER(CbLightingDebug, 3)
{
    uint LightingDebugFlags;
    int LightingDebugPcfMode;
    int LightingDebugMaxActiveLights;
    // CSM Biasへ乗じる一時デバッグ倍率。0は既定(1.0)を意味し、
    // 全フィールド0=通常描画の契約を維持する。Sceneへは保存しない。
    float LightingDebugCsmBiasScale;
    // Texel比例Bias下限のみへ乗じる調整倍率。0=既定x1。
    // 接地影(Peter Panning)と遠方Acneのバランス調整用。Sceneへは保存しない。
    float LightingDebugCsmTexelBiasScale;
    float3 _LightingDebugPad;
};

// b10: 表面の追加設定 (法線の強さと重ね貼り)。MATERIAL_FLAG_USE_SURFACE_LAYERS の描画だけが使う。
CBUFFER(CbSurface, 10)
{
    float4 SurfaceLayerUV[SURFACE_LAYER_MAX];     // xy = 繰り返し, zw = ずらし
    float4 SurfaceLayerTint[SURFACE_LAYER_MAX];   // rgb = 色, w = 濃さ
    uint4 SurfaceLayerMode[SURFACE_LAYER_MAX];    // x = 混ぜ方, y = 場所の決め方, z = SURFACE_LAYER_HAS_*, w = マスクの成分
    float4 SurfaceLayerShape[SURFACE_LAYER_MAX];  // x = 境目の崩し, y = 上向きのしきい値
    uint SurfaceLayerCount;
    float SurfaceNormalStrength;
    float2 _SurfacePad;
};

#ifdef __cplusplus
// CPU側の自然配置でもD3D11定数バッファ契約(16byte倍数)を維持する。
static_assert(sizeof(CbPerFrame) % 16 == 0);
static_assert(sizeof(CbPerCamera) % 16 == 0);
static_assert(sizeof(CbPerObject) % 16 == 0);
static_assert(sizeof(CbLightingDebug) % 16 == 0);

// UV スライス情報 (UVStart/UVEnd の 2フィールドをまとめる)
struct UVMatrixBuffer { float2 UVStart; float2 UVEnd; };
// オブジェクト識別情報 (SceneID / ObjectID / ShaderID をまとめる)
struct ObjectInfo     { uint SceneID; uint ObjectID; uint ShaderID; uint _pad; };
// LightBuffer は CbPerFrame と同一 (親しみのある型名を維持)
using LightBuffer = CbPerFrame;
static_assert(sizeof(CbLightingDebug) == 32);
#endif
#ifndef __cplusplus

// ------------------------------------------
// シェーダ入力構造体
// ------------------------------------------
struct VS_IN
{
    float4 Position : POSITION0;
    float4 Normal : NORMAL0;
    float4 Tangent : TANGENT0;
    float4 Diffuse : COLOR0;
    float2 TexCoord : TEXCOORD0;
};

struct PS_IN
{
    float4 Position : SV_POSITION;

    float4 Normal : NORMAL0;
    float4 Tangent : TANGENT0;
    float4 Bitangent : BINORMAL0;

    float4 Diffuse : COLOR0;
    float2 TexCoord : TEXCOORD0;
    float4 WorldPosition : TEXCOORD1;
};

struct PS_OUT
{
    float4 Color : SV_Target0;
    float4 Emissive : SV_Target1;
    float4 Normal : SV_Target2;
};

#endif // __cplusplus

#endif // COMMON_HLSL
