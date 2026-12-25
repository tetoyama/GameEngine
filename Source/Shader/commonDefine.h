// =======================================================================
// 
// commonDefine.h
// 
// =======================================================================
#ifdef __cplusplus
// C++ Build

#else
// HLSL Build

#endif

#ifndef COMMON_DEFINE_H
#define COMMON_DEFINE_H

#define ALPHA_CLIP_THRESHOLD        (0.01f)
#define PI                          (3.14159265359f)
#define DEPTH_BIAS_CONSTANT         (0.005f)
#define DEPTH_SLOPE_BIAS            (0.003f)

// Point / Spot ShadowのPerspective Clip契約。
// C++生成側とHLSL Sampling側で同じ値を使用する。
#define LOCAL_LIGHT_SHADOW_NEAR_PLANE            (0.1f)
#define LOCAL_LIGHT_SHADOW_MIN_DEPTH_SPAN        (0.1f)
#define LOCAL_LIGHT_SHADOW_MAX_NDC_BIAS          (0.01f)
// Param.wはこの深度におけるProjected-depth Biasとして保存する。
// Point / Spotでは一度World Equivalentへ変換し、受光点深度で再投影する。
#define LOCAL_LIGHT_SHADOW_BIAS_REFERENCE_DEPTH  (1.0f)
#define LOCAL_LIGHT_SHADOW_MAX_SLOPE_SCALE       (9.0f)

// CSM Texel比例Biasの上限(Step19A5契約)。NDC固定Bias契約とは独立に、
// 遠CascadeのTexel World Size由来の必要量を許容する。
#define CSM_TEXEL_BIAS_MAX_NDC                   (0.03f)
#define CSM_TEXEL_BIAS_MAX_SLOPE_TAN             (4.0f)
// 定数項(texel単位)。大きいほど遠方Acneに強いが、接地影が浮く(Peter Panning)。
// 2026-07-09: 1.0では足元の接地影が消えたため0.25へ調整。
#define CSM_TEXEL_BIAS_CONST_TEXELS              (0.25f)
// 法線オフセットの下限 (傾きの正弦)。法線マップで光を向いて見える所も、元の面は傾いていることがある。
#define CSM_NORMAL_OFFSET_MIN_SLOPE              (0.35f)
// CSMではWorldSpace Receiver Biasで受光点位置を動かさず、比較深度Biasへ変換する。
// 位置オフセット由来のPeter Panningを避けるため、Texel比例Biasとは別上限を持つ。
#define CSM_WORLD_SPACE_BIAS_MAX_NDC             (0.015f)

#define BONE_MAX_COUNT          (256)

#define LOW_RESOLUTION

#define TextureSlot_Albedo      (0)
#define TextureSlot_Normal      (1)
#define TextureSlot_Roughness   (2)
#define TextureSlot_Metallic    (3)
#define TextureSlot_AO          (4)
#define TextureSlot_HeightMap   (5)
#define TextureSlot_EmissiveMap (6)
#define TextureSlot_ShadowMap   (7)
#define TextureSlot_EnvironmentMap (8)

#define TextureSlot_Max         (9)

// 重ね貼り (Material/SurfaceMaps.hlsli): t9-11 色、t12-14 法線、t15-17 ORM、t18 マスク
#define SURFACE_LAYER_MAX                (3)
#define TextureSlot_SurfaceLayer         (9)
#define TextureSlot_SurfaceLayerCount    (10)
#define SURFACE_LAYER_BLEND_MIX          (0)
#define SURFACE_LAYER_BLEND_MULTIPLY     (1)
#define SURFACE_LAYER_BLEND_ADD          (2)
#define SURFACE_LAYER_BLEND_OVERLAY      (3)
#define SURFACE_LAYER_MASK_WHOLE         (0)
#define SURFACE_LAYER_MASK_TEXTURE       (1)
#define SURFACE_LAYER_MASK_UP_FACING     (2)
#define SURFACE_LAYER_HAS_NORMAL         (1u)
#define SURFACE_LAYER_HAS_ORM            (2u)

#define GBufferSlot_Albedo      (0)
#define GBufferSlot_Normal      (1)
#define GBufferSlot_Position    (2)
#define GBufferSlot_Material    (3)
#define GBufferSlot_Emissive    (4)
#define GBufferSlot_Param       (5)

#define GBufferSlot_Max         (6)

// GBuffer Param uint4 channel contract shared by ordinary and static paths.
#define GBufferParamChannel_SceneID       (0)
#define GBufferParamChannel_ObjectID      (1)
#define GBufferParamChannel_ShaderID      (2)
#define GBufferParamChannel_MaterialFlags (3)

// 非描画Pixelを示す無効ID sentinel（Review M-1）。
// GBuffer PassはParam(UINT4)のSceneID / ObjectIDチャンネルをこの値でClearし、
// Pick側はこの値を「何も描かれていない」として扱う。
// 「Entity index 0 / SceneContext ID 0が予約済みである」ことへの暗黙依存を排除する。
// 注意: ShaderID / MaterialFlagsは既存契約（0 = 無効）を維持し0でClearする。
#define GBufferParam_InvalidID (0xFFFFFFFFu)

// Static instance uint4 input contract.
#define StaticInstanceObjectChannel_EntityIndex      (0)
#define StaticInstanceObjectChannel_EntityGeneration (1)
#define StaticInstanceObjectChannel_SceneID          (2)
#define StaticInstanceObjectChannel_Reserved         (3)

#define LightingSlot_GAlbedo    (0)
#define LightingSlot_GNormal    (1)
#define LightingSlot_GPosition  (2)
#define LightingSlot_GMaterial  (3)
#define LightingSlot_GEmissive  (4)
#define LightingSlot_GParam     (5)
#define LightingSlot_ShadowMap  (6)
#define LightingSlot_EnvironmentMap (7)

#define LightingSlot_Max        (8)

// Lighting追加入力Slot (Rendering_Roadmap §4.5-4: Deferred LightingとForwardの両方が読む)。
// Clustered Lighting: b4 = CbClusteredLighting, t20-t22 = Light / Grid / Index Buffer。
// 詳細な契約は clusteredLightingDefine.h。
#define LightingInputSlot_ClusterLights     (20)
#define LightingInputSlot_ClusterGrid       (21)
#define LightingInputSlot_ClusterIndices    (22)
#define LightingInputCBSlot_Cluster         (4)

// Lighting diagnostic flags. These are uniform per draw and must not be
// used to dispatch material implementations.
#define LIGHTING_DEBUG_FLAG_DISABLE_SHADOWS          (1u << 0)
#define LIGHTING_DEBUG_FLAG_DISABLE_ENVIRONMENT      (1u << 1)
#define LIGHTING_DEBUG_FLAG_DISABLE_CSM_SHADOWS      (1u << 2)
#define LIGHTING_DEBUG_FLAG_DISABLE_POINT_SHADOWS    (1u << 3)
// CSM Cascade番号を色分け表示する(Step19A6切り分け用)。
#define LIGHTING_DEBUG_FLAG_SHOW_CSM_CASCADES        (1u << 4)
// CSM Texel比例Biasは2026-07-09の実機確認(Step19A6仮説A確定)により既定ON。
// このフラグはA/B比較用の無効化スイッチ。
#define LIGHTING_DEBUG_FLAG_DISABLE_CSM_TEXEL_BIAS   (1u << 5)

// PCF override modes. 0 preserves each material's default kernel.
#define LIGHTING_DEBUG_PCF_DEFAULT (0)
#define LIGHTING_DEBUG_PCF_1X1     (1)
#define LIGHTING_DEBUG_PCF_3X3     (2)
#define LIGHTING_DEBUG_PCF_5X5     (3)

// ポストエフェクト用 GBuffer スロット (フォワードパスのテクスチャスロット後に続く固定スロット)
#define PostEffectGBufferSlot_Start     (8)
#define PostEffectGBufferSlot_Albedo    (8)
#define PostEffectGBufferSlot_Normal    (9)
#define PostEffectGBufferSlot_Position  (10)
#define PostEffectGBufferSlot_Material  (11)
#define PostEffectGBufferSlot_Emissive  (12)
#define PostEffectGBufferSlot_Param     (13)
#define PostEffectGBufferSlot_Depth     (14)
#define PostEffectGBufferSlot_Count     (7)
#define PostEffectTextureSlot_Max       (PostEffectGBufferSlot_Start + PostEffectGBufferSlot_Count)

#define LIGHT_TYPE_NONE             (0)
#define LIGHT_TYPE_DIRECTIONAL      (1)
#define LIGHT_TYPE_POINT            (2)
#define LIGHT_TYPE_SPOT             (3)
// LightComponent のユーザー向けライトタイプ識別子。
// ShadowMapPassはCSMを複数GPU Entryへ展開する。
#define LIGHT_TYPE_DIRECTIONAL_CSM  (4)

// GPU/HLSLの最大容量。LightComponentが実際の生成数を1～4から選択する。
#define DIRECTIONAL_CSM_CASCADE_COUNT   (4)

// MaterialFlags 用のビットマスク
#define MATERIAL_FLAG_USE_DIFFUSE_TEXTURE       (1 << 0)
#define MATERIAL_FLAG_USE_NORMAL_TEXTURE        (1 << 1)
#define MATERIAL_FLAG_USE_ROUGHNESS_TEXTURE     (1 << 2)
#define MATERIAL_FLAG_USE_METALLIC_TEXTURE      (1 << 3)
#define MATERIAL_FLAG_USE_ENVIRONMENT_MAP       (1 << 4)
#define MATERIAL_FLAG_USE_ORM_TEXTURE           (1 << 5)    // t5: R = AO, G = Roughness, B = Metallic
#define MATERIAL_FLAG_USE_AO_TEXTURE            (1 << 6)
#define MATERIAL_FLAG_USE_EMISSIVE_TEXTURE      (1 << 7)
#define MATERIAL_FLAG_USE_BUMP_TEXTURE          (1 << 8)    // t1 は法線ではなく高さ
#define MATERIAL_FLAG_NO_SUNLIGHT               (1 << 10)   // 空の届かない所 (洞窟の中)。平行光を当てない
#define MATERIAL_FLAG_USE_SURFACE_LAYERS        (1 << 9)    // CbSurface (重ね貼り、法線の強さ) を使う

#define LIGHT_MAX_COUNT         (64)

#ifdef LOW_RESOLUTION
#define SHADOWMAP_SIZE          (4096)
#else
#define SHADOWMAP_SIZE          (16384)
#endif // LOW_RESOLUTION

#ifndef __cplusplus
uint4 MakeGBufferParameter(
    uint sceneID,
    uint objectID,
    uint shaderID,
    uint materialFlags)
{
    uint4 parameter = uint4(0, 0, 0, 0);
    parameter[GBufferParamChannel_SceneID] = sceneID;
    parameter[GBufferParamChannel_ObjectID] = objectID;
    parameter[GBufferParamChannel_ShaderID] = shaderID;
    parameter[GBufferParamChannel_MaterialFlags] = materialFlags;
    return parameter;
}
#endif

#endif // !COMMON_DEFINE_H
