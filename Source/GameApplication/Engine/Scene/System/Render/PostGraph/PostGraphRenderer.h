// =======================================================================
//
// PostGraphRenderer.h
//
// カメラのポストエフェクトグラフを RenderFrameGraph の Pass に変える。
//
//   ・Synchronize (RenderSystem::Draw 先頭、1 Frame 1 回) で Main Camera のグラフを写し取る。
//     Player View と Editor View は同じグラフを使い、Editor View は色と明るさのノードだけを掛ける。
//   ・手順は PostGraphCompiler が決める。途中のテクスチャは Transient なので、寿命が重ならない物同士で使い回される。
//   ・まとめた手順は、その並び専用に作った Shader で描く (PostGraphShaderLibrary)。できるまでは PostStackPS で描く。
//   ・契約 (b9 / 命令) は Shader/postGraphDefine.h。
//
// =======================================================================
#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "PostGraphShaderLibrary.h"
#include "Scene/PostGraph/PostGraphCompiler.h"
#include "Service/Graphics/GpuFrameTiming.h"
#include "Shader/sceneLookDefine.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"

class CameraComponent;
class PostEffectShader;
struct SceneManagerContext;
struct TextureData;

class PostGraphRenderer {
public:
	static PostGraphRenderer& Instance();

	void Synchronize(SceneManagerContext& context, CameraComponent* mainCamera, bool active);
	void Advance(float deltaTime) noexcept { m_time += deltaTime; m_deltaTime = deltaTime; }
	float Time() const noexcept { return m_time; }
	void Release();
	void SourceChanged(){ m_library.SourceChanged(); }

	bool Active() const noexcept { return m_active; }
	// 動きのぼかしがあるか。TAA が止まっていても、速度を作ってもらう。
	bool WantsVelocity() const noexcept;

	// SceneColor から最終画像までの Pass を足し、結果の資源を返す。何もしないグラフなら SceneColor をそのまま返す。
	FrameResourceHandle AddPasses(RenderFrameGraph& graph, RenderFrameView& view, bool linear, GpuPassTimingScope timing);

private:
	struct NodeAssets {
		std::shared_ptr<PostEffectShader> shader;
		std::shared_ptr<TextureData> image;
		DirectX::XMFLOAT4 param{};
		uint16_t mips = 1;
		std::vector<std::byte> variables;   // b10 の中身
	};
	// 1 回分のコンパイルと Pass の追加。sceneView なら Lens などを省き、previews ならノードごとの小さい絵も作る。
	FrameResourceHandle AddPlan(RenderFrameGraph& graph, RenderFrameView& view, bool linear, GpuPassTimingScope timing,
		bool sceneView, bool previews, const std::string& prefix);

	// 手順ごとの専用 Shader。自作ノードを含む手順の分が足りなければ false。
	bool FindShaders(const postgraph::Plan& plan, bool request, std::vector<std::shared_ptr<PostEffectShader>>& shaders, bool& failed);
	std::shared_ptr<PostEffectShader> FindShader(const postgraph::Step& step, bool request);

	struct Frame;   // 1 View 分の手順と資源
	enum class Builtin { Stack, Filter, BloomDown, BloomUp, AntiAlias, Count };

	bool EnsureResources(SceneManagerContext& context);
	void Begin(RenderFramePassContext& pass, FrameResourceHandle target, uint32_t width, uint32_t height) const;
	void Upload(ID3D11DeviceContext* context, const CbPostGraph& constants) const;
	void Upload(ID3D11DeviceContext* context, const CbSceneLook& constants) const;
	CbPostGraph Constants(const Frame& frame, uint32_t width, uint32_t height, uint32_t sourceWidth, uint32_t sourceHeight) const;

	void AddStack(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step,
		std::string name, FrameResourceHandle target, uint32_t width, uint32_t height, bool preview, std::shared_ptr<PostEffectShader> shader);
	void AddFilter(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, std::string name, int filter, const PostOp& values,
		std::vector<FrameResourceHandle> inputs, uint32_t sourceWidth, uint32_t sourceHeight,
		FrameResourceHandle target, uint32_t width, uint32_t height, unsigned needs);
	void AddLook(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, std::string name, Builtin shader, const CbSceneLook& constants,
		std::vector<FrameResourceHandle> inputs, FrameResourceHandle target, uint32_t width, uint32_t height);
	void AddShader(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step,
		std::string name, FrameResourceHandle target, uint32_t width, uint32_t height);
	FrameResourceHandle AddBloom(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step, const std::string& name);
	void AddMotionBlur(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step, const std::string& name,
		FrameResourceHandle target, uint32_t width, uint32_t height);
	FrameResourceHandle AddAutoExposure(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step, const std::string& name);

	bool m_active = false;
	bool m_ready = false;
	bool m_failed = false;
	float m_time = 0.0f;
	float m_deltaTime = 0.0f;
	std::vector<postgraph::Node> m_nodes;
	std::vector<NodeAssets> m_assets;
	std::vector<std::string> m_names;
	int m_output = postgraph::kScreen;
	int m_outputPin = 0;
	std::chrono::steady_clock::time_point m_lastPlayerView{};
	std::chrono::steady_clock::time_point m_lastSidePreview{};
	CameraComponent* m_camera = nullptr;   // 今の Frame の間だけ有効

	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constants;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_lookConstants;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_variables[postgraph::kMaxFusedShaders];
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_clamp;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_wrap;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_noDepth;
	PostGraphShaderLibrary m_library;
	std::shared_ptr<PostEffectShader> m_shaders[static_cast<int>(Builtin::Count)];
	// Inspector が渡した Preview は、その Frame の UI を描き終えるまで残す。
	std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> m_shownPreviews;
};
