// =======================================================================
//
// ProbeLightingRuntime.h
//
// ISSUE-064: Bake 済み Probe 資産 (.lprobe / .rprobe) を読み込み、GPU 資源 (b5 / t23 / t24 / s4) にする。
//
//   ・Synchronize (RenderSystem::Draw 先頭、1 Frame 1 回) で Active Scene の LightProbeGroupComponent /
//     ReflectionProbeComponent を走査する。ファイルはパスと更新時刻で Cache し、変わった時だけ読み直す。
//   ・Bind は ProbeLightingFeature (Frame Graph の BeforeLighting) が呼ぶ。AfterForward で BindDisabled に戻す。
//     Legacy Frame (--legacy-frame) と Bake 用 Capture は Probe を使わない (CB = 0)。
//
// =======================================================================
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "Shader/common.hlsl"
#include "Shader/probeLightingDefine.h"

class SceneManager;

struct ProbeLightingSettings {
	bool lightProbesEnabled = true;
	bool reflectionProbesEnabled = true;
	float lightProbeIntensity = 1.0f;
	float reflectionIntensity = 1.0f;
};

class ProbeLightingRuntime {
public:
	static ProbeLightingRuntime& Instance();

	ProbeLightingSettings& Settings() noexcept { return m_settings; }

	void Synchronize(SceneManager& sceneManager, ID3D11Device* device, ID3D11DeviceContext* context);
	// 次の Synchronize でファイルを読み直す (Bake 直後)。
	void Invalidate() noexcept { m_forceReload = true; }
	void Release();

	// Lighting / Forward の前。Probe が無ければ 0 の CB を Bind する。
	void Bind(ID3D11DeviceContext* context);
	void BindDisabled(ID3D11DeviceContext* context);

	ID3D11ShaderResourceView* ShSrv() const noexcept { return m_shSrv.Get(); }
	ID3D11ShaderResourceView* CubeSrv() const noexcept { return m_cubeSrv.Get(); }
	ID3D11Buffer* ShBuffer() const noexcept { return m_shBuffer.Get(); }
	ID3D11Texture2D* CubeTexture() const noexcept { return m_cubeTexture.Get(); }

	bool HasProbes() const noexcept {
		return m_constants.LightProbeGroupCount != 0 || m_constants.ReflectionProbeCount != 0;
	}
	std::uint32_t LightProbeGroupCount() const noexcept { return m_constants.LightProbeGroupCount; }
	std::uint32_t ReflectionProbeCount() const noexcept { return m_constants.ReflectionProbeCount; }
	std::uint32_t LightProbeCount() const noexcept { return m_shProbeCount; }

private:
	struct FileStamp {
		std::string path;
		std::filesystem::file_time_type time{};
		std::uintmax_t size = 0;
		bool operator==(const FileStamp&) const = default;
	};

	bool EnsureCommon(ID3D11Device* device);
	void Rebuild(SceneManager& sceneManager, ID3D11Device* device, ID3D11DeviceContext* context);

	ProbeLightingSettings m_settings;
	CbProbeLighting m_constants{};
	CbProbeLighting m_disabledConstants{};
	std::vector<FileStamp> m_stamps;
	bool m_forceReload = true;
	std::uint32_t m_shProbeCount = 0;

	// Rebuild 時に決まる Probe 配置 (Scene 上の位置は毎 Frame 反映する)。
	struct ReflectionSlot {
		std::uint32_t sceneContextID = 0;
		std::uint64_t entity = 0;
		float capturePosition[3] = {0.0f, 0.0f, 0.0f};
		std::uint32_t slice = 0;
	};
	std::vector<ReflectionSlot> m_reflectionSlots;
	struct LightGroupSlot {
		std::uint32_t sceneContextID = 0;
		std::uint64_t entity = 0;
		float boundsMin[3] = {0.0f, 0.0f, 0.0f};
		float boundsMax[3] = {0.0f, 0.0f, 0.0f};
		std::uint32_t dims[3] = {0, 0, 0};
		std::uint32_t firstProbe = 0;
	};
	std::vector<LightGroupSlot> m_lightGroupSlots;
	std::uint32_t m_cubeMipCount = 0;

	Microsoft::WRL::ComPtr<ID3D11Device> m_device;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constantBuffer;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_disabledBuffer;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_shBuffer;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_shSrv;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> m_cubeTexture;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_cubeSrv;
};
