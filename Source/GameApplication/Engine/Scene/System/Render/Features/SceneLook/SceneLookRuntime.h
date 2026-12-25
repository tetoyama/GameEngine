// =======================================================================
//
// SceneLookRuntime.h
//
// 空・環境光・霧・画作りの GPU 資源と定数 (b7 / t25 / t27)。契約は Shader/sceneLookDefine.h。
//
//   ・Synchronize (RenderSystem::Draw 先頭、1 Frame 1 回) で Active Scene の EnvironmentMapComponent と
//     最初の Directional Light、Main Camera の Look を読み、空が変わった時だけ環境マップを作り直す。
//   ・View ごとの描画は SceneLookFeature。Light / Reflection Probe の Bake は BeginCapture / DrawSky を使う。
//   ・Legacy Frame (--legacy-frame) では使わない (Synchronize に active = false を渡す)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <memory>

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include "Scene/Component/cameraLook.h"
#include "Shader/common.hlsl"
#include "Shader/sceneLookDefine.h"

class GraphicsContext;
class PostEffectShader;
class CameraComponent;
struct RenderPassContext;
struct SceneManagerContext;
struct TextureData;

class SceneLookRuntime {
public:
	static SceneLookRuntime& Instance();

	void Synchronize(SceneManagerContext& context, const CameraComponent* mainCamera, bool active);
	void Advance(float deltaTime) noexcept { m_cloudTime += deltaTime; }
	void Release();

	bool Active() const noexcept { return m_active; }
	const CameraLook& Look() const noexcept { return m_look; }
	// 空の球など、Scene Look が背景を描くため描かない Entity。
	bool HidesEntity(std::uint32_t sceneContextID, std::uint64_t entity) const noexcept {
		return m_active && m_drawsSky && sceneContextID == m_skyScene && entity == m_skyEntity;
	}
	bool DrawsSky() const noexcept { return m_active && m_drawsSky; }
	bool HasFog() const noexcept { return m_active && (m_base.SceneLookFlags & SCENE_LOOK_FLAG_FOG) != 0u; }
	// 霧に差す光を計算する Scene か。
	bool HasFogLight() const noexcept { return HasFog() && m_base.SceneLookFogLight.w > 0.0f; }

	// View の行列と解像度を入れた定数を作る。
	CbSceneLook MakeViewConstants(const RenderPassContext& view, std::uint32_t width, std::uint32_t height,
		std::uint64_t frameIndex) const;
	// b7 を PS へ Bind する。
	void Upload(ID3D11DeviceContext* context, const CbSceneLook& constants);
	void BindDisabled(ID3D11DeviceContext* context);

	// 背景の空と霧を color へ重ねる。depth は SRV として読む (DSV は外しておくこと)。
	// fogLight は FogLightPS の結果 (無ければ nullptr)。
	void DrawSky(GraphicsContext& graphics, ID3D11RenderTargetView* color, ID3D11ShaderResourceView* depth,
		ID3D11ShaderResourceView* fogLight, std::uint32_t width, std::uint32_t height);

	// Probe の Bake 用: Lighting / Forward の前に呼ぶ (AO なし)。
	void BeginCapture(GraphicsContext& graphics, const RenderPassContext& view);
	void EndCapture(GraphicsContext& graphics);

	// 全画面 Pass の共通準備 (Blend なし / Depth なし / 線形 Clamp の s6)。
	void BeginFullscreen(GraphicsContext& graphics, std::uint32_t width, std::uint32_t height);
	// 影の Atlas を比べて読む Sampler (s1)。
	void BindShadowSampler(ID3D11DeviceContext* context) const { context->PSSetSamplers(1, 1, m_shadowCompare.GetAddressOf()); }

	// 描く結果を足す (BeginFullscreen の後に呼ぶ)。終わったら EndAdd。
	void BeginAdd(GraphicsContext& graphics);
	void EndAdd(GraphicsContext& graphics);
	// 接触影を計算する Scene か (平行光がある)。
	bool HasContactShadow() const noexcept { return m_active && m_hasSun && m_look.contactShadow > 0.001f; }

	enum class Shader { AmbientOcclusion, AmbientOcclusionBlur, FogLight, IndirectLight, IndirectLightBlur, IndirectLightApply, Count };
	PostEffectShader* Get(Shader shader) const noexcept { return m_shaders[static_cast<int>(shader)].get(); }

	ID3D11Texture2D* IrradianceTexture() const noexcept { return m_irradiance.texture.Get(); }
	ID3D11ShaderResourceView* IrradianceSrv() const noexcept { return m_irradiance.srv.Get(); }
	ID3D11Texture2D* SpecularTexture() const noexcept { return m_specular.texture.Get(); }
	ID3D11ShaderResourceView* SpecularSrv() const noexcept { return m_specular.srv.Get(); }

private:
	struct EnvironmentTexture {
		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
	};

	SceneLookRuntime();
	~SceneLookRuntime();

	bool EnsureResources(SceneManagerContext& context);
	bool CreateEnvironmentTexture(ID3D11Device* device, std::uint32_t width, std::uint32_t height,
		std::uint32_t mips, bool generateMips, EnvironmentTexture& target);
	void BuildEnvironment(SceneManagerContext& context);

	bool m_active = false;
	bool m_drawsSky = false;
	bool m_hasSun = false;
	bool m_resourcesReady = false;
	bool m_resourcesFailed = false;
	bool m_environmentReady = false;
	std::uint32_t m_skyScene = 0;
	std::uint64_t m_skyEntity = 0;
	float m_cloudTime = 0.0f;
	CameraLook m_look;
	CbSceneLook m_base{};             // View に依存しない部分
	CbSceneLook m_builtFrom{};        // 今の環境マップを作った時の値
	std::shared_ptr<TextureData> m_skyTexture;
	const void* m_builtTexture = nullptr;

	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constantBuffer;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_disabledBuffer;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearClamp;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearWrap;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_shadowCompare;
	Microsoft::WRL::ComPtr<ID3D11BlendState> m_skyBlend;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_noDepth;
	std::unique_ptr<PostEffectShader> m_shaders[static_cast<int>(Shader::Count)];
	std::unique_ptr<PostEffectShader> m_sourceShader;
	std::unique_ptr<PostEffectShader> m_prefilterShader;
	std::unique_ptr<PostEffectShader> m_skyShader;
	EnvironmentTexture m_radiance;
	EnvironmentTexture m_specular;
	EnvironmentTexture m_irradiance;
};
