// =======================================================================
// RenderFrameView.h
//
// View単位のBlackboard。Builtin Pass と Render Feature はここを経由して
// 既知資源（SceneColor、GBuffer、ShadowAtlas …）を受け渡す。
// FeatureがSceneColor等を差し替えると、後段のBuiltin Passは差し替え後を読む。
// =======================================================================
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <vector>

#include <DirectXMath.h>

#include "RenderFrameGraph.h"

struct RenderPassContext;

enum class FrameResource : uint8_t {
	SceneColor,       // HDR Lighting結果（RGBA16F）。Forward / PostEffectの入力
	SceneColorDepth,  // SceneColor付属のDepth（Overlay UIが使用）
	SceneDepth,       // GBuffer Depth（D32、Stencilは材質Mask）
	GBufferAlbedo,
	GBufferNormal,
	GBufferPosition,
	GBufferMaterial,
	GBufferEmissive,
	GBufferParam,     // RGBA32U（Entity ID / Picking）
	ShadowAtlas,      // D32 Shadow Atlas（Transient、View間で物理共有）
	Velocity,         // RG16F（TAAが作成）
	PostOutput,       // Camera PostEffect Chainの最終出力
	Count
};

const char* FrameResourceName(FrameResource resource) noexcept;

// Deferred Lighting / ForwardへFeatureが追加するSRV入力。
struct RenderLightingInput {
	uint32_t slot = 0;               // HLSL t-register（commonDefine.hで予約）
	FrameResourceHandle resource;
};

class RenderFrameView {
public:
	std::string name;                         // "Player" / "Editor"
	RenderPassContext* passContext = nullptr;  // Camera行列等。BeginView Stageでのみ変更してよい
	DirectX::XMMATRIX unjitteredProjection = DirectX::XMMatrixIdentity();
	uint32_t width = 0;
	uint32_t height = 0;
	uint64_t frameIndex = 0;

	FrameResourceHandle Get(FrameResource resource) const noexcept {
		return m_resources[static_cast<size_t>(resource)];
	}
	void Set(FrameResource resource, FrameResourceHandle handle) noexcept {
		m_resources[static_cast<size_t>(resource)] = handle;
	}

	void AddLightingInput(uint32_t slot, FrameResourceHandle handle){
		if(handle) m_lightingInputs.push_back({slot, handle});
	}
	const std::vector<RenderLightingInput>& LightingInputs() const noexcept {
		return m_lightingInputs;
	}

	// Feature間 / Feature→Builtinの任意データ受け渡し（例: Indirect引数情報）。
	template<typename T>
	void SetBlackboard(std::shared_ptr<T> value){
		m_blackboard[std::type_index(typeid(T))] = std::move(value);
	}
	template<typename T>
	T* GetBlackboard() const {
		auto it = m_blackboard.find(std::type_index(typeid(T)));
		return it == m_blackboard.end() ? nullptr : static_cast<T*>(it->second.get());
	}

private:
	std::array<FrameResourceHandle, static_cast<size_t>(FrameResource::Count)> m_resources{};
	std::vector<RenderLightingInput> m_lightingInputs;
	std::unordered_map<std::type_index, std::shared_ptr<void>> m_blackboard;
};
